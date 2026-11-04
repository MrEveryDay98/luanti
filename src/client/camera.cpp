// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (C) 2010-2013 celeron55, Perttu Ahola <celeron55@gmail.com>

#include "camera.h"
#include "client.h"
#include "clientmap.h"     // MapDrawControl
#include "localplayer.h"
#include "player.h"
#include <cmath>
#include "client/renderingengine.h"
#include "client/content_cao.h"
#include "settings.h"
#include "wieldmesh.h"
#include "hud_element.h"
#include "noise.h"         // easeCurve
#include "mtevent.h"
#include "nodedef.h"
#include "util/numeric.h"
#include "constants.h"
#include "fontengine.h"
#include "script/scripting_client.h"
#include "gettext.h"
#include "nhv_camera.h"     // (VoxHack: the game's tilt, a cutscene's orbit)
#include "porting.h"

#include <ICameraSceneNode.h>
#include <IGUIFont.h>
#include <ISceneNode.h>
#include <IVideoDriver.h>
#include <SViewFrustum.h>

static constexpr f32 CAMERA_OFFSET_STEP = 200;

#define WIELDMESH_OFFSET_X 55.0f
#define WIELDMESH_OFFSET_Y -35.0f
#define WIELDMESH_AMPLITUDE_X 7.0f
#define WIELDMESH_AMPLITUDE_Y 10.0f
#define NHV_HAND_SCALE 1.4f

// NetHack Voxel: a held item turned on its own long axis - the diagonal its
// picture is drawn along, as NetHack's weapons are - by turn degrees, after
// its swing or stab has posed it: it faces you more, the swing's path and
// angle as they were (nhv_hand_turn; the left hand turns the other way, as
// it's mirrored)
static v3f nhv_turned(v3f rot_deg, f32 turn)
{
	if (std::fabs(turn) < 0.01f)
		return rot_deg;
	core::quaternion pose(rot_deg * core::DEGTORAD);
	core::quaternion twist;
	twist.fromAngleAxis(turn * core::DEGTORAD, v3f(1.0f, 1.0f, 0.0f).normalize());
	core::quaternion q = twist * pose; // (the twist first, in the item's own frame)
	v3f out;
	q.toEuler(out);
	return out * core::RADTODEG;
}

// VoxHack: how much of the screen's width each side bar covers (0 - none;
// sidebars.lua - core.nhv_view_sides): the hands are drawn that much in
// from the sides, where the view still shows them
static f32 s_nhv_view_side = 0.0f;
void nhv_set_view_sides(float side)
{
	s_nhv_view_side = rangelim(side, 0.0f, 0.4f);
}

static const char *setting_names[] = {
	"view_bobbing_amount", "fov", "arm_inertia",
	"show_nametag_backgrounds",
};

Camera::Camera(MapDrawControl &draw_control, Client *client, RenderingEngine *rendering_engine):
	m_draw_control(draw_control),
	m_client(client),
	m_camera_mode(CAMERA_MODE_FIRST),
	m_player_light_color(0xFFFFFFFF)
{
	auto smgr = rendering_engine->get_scene_manager();
	// note: making the camera node a child of the player node
	// would lead to unexpected behavior, so we don't do that.
	m_playernode = smgr->addEmptySceneNode(smgr->getRootSceneNode());
	m_headnode = smgr->addEmptySceneNode(m_playernode);
	m_cameranode = smgr->addCameraSceneNode(smgr->getRootSceneNode());
	m_cameranode->bindTargetAndRotation(true);

	// This needs to be in its own scene manager. It is drawn after
	// all other 3D scene nodes and before the GUI.
	m_wieldmgr = smgr->createNewSceneManager();
	m_wieldmgr->addCameraSceneNode();
	m_wieldnode = new WieldMeshSceneNode(m_wieldmgr, -1);
	m_wieldnode->setItem(ItemStack(), m_client);
	m_wieldnode->drop(); // m_wieldmgr grabbed it
	m_nhv_offnode = new WieldMeshSceneNode(m_wieldmgr, -1);
	m_nhv_offnode->setItem(ItemStack(), m_client);
	m_nhv_offnode->setVisible(false);
	m_nhv_offnode->drop();
	// NetHack Voxel: the hands' items drawn 40% bigger than Luanti's
	m_wieldnode->setScale(v3f(NHV_HAND_SCALE));
	m_nhv_offnode->setScale(v3f(NHV_HAND_SCALE));

	m_nametags.clear();

	readSettings();
	for (auto name : setting_names)
		g_settings->registerChangedCallback(name, settingChangedCallback, this);
}

void Camera::settingChangedCallback(const std::string &name, void *data)
{
	static_cast<Camera *>(data)->readSettings();
}

void Camera::readSettings()
{
	/* TODO: Local caching of settings is not optimal and should at some stage
	 *       be updated to use a global settings object for getting thse values
	 *       (as opposed to the this local caching). This can be addressed in
	 *       a later release.
	 */
	m_cache_view_bobbing_amount = g_settings->getFloat("view_bobbing_amount", 0.0f, 7.9f);
	// 45 degrees is the lowest FOV that doesn't cause the server to treat this
	// as a zoom FOV and load world beyond the set server limits.
	m_cache_fov                 = g_settings->getFloat("fov", 45.0f, 160.0f);
	m_arm_inertia               = g_settings->getBool("arm_inertia");
	m_show_nametag_backgrounds  = g_settings->getBool("show_nametag_backgrounds");
}

Camera::~Camera()
{
	g_settings->deregisterAllChangedCallbacks(this);
	m_wieldmgr->drop();
}

v3f Camera::getHeadPosition() const
{
	return m_headnode->getAbsolutePosition();
}

void Camera::notifyFovChange()
{
	LocalPlayer *player = m_client->getEnv().getLocalPlayer();
	assert(player);

	PlayerFovSpec spec = player->getFov();

	// Remember old FOV in case a transition is wanted
	f32 m_old_fov_degrees = m_fov_transition_active
		? m_curr_fov_degrees // FOV is overridden with transition
		: m_server_sent_fov
			? m_target_fov_degrees // FOV is overridden without transition
			: m_cache_fov; // FOV is not overridden

	m_server_sent_fov = spec.fov > 0.0f;
	m_target_fov_degrees = m_server_sent_fov
		? spec.is_multiplier
			? m_cache_fov * spec.fov // apply multiplier to client-set FOV
			: spec.fov // absolute override
		: m_cache_fov; // reset to client-set FOV

	m_fov_transition_active = spec.transition_time > 0.0f;
	if (m_fov_transition_active) {
		m_transition_time = spec.transition_time;
		m_fov_diff = m_target_fov_degrees - m_old_fov_degrees;
	}
}

// Returns the fractional part of x
inline f32 my_modf(f32 x)
{
	float dummy;
	return std::modf(x, &dummy);
}

// NetHack Voxel: how long a held item's picture takes to fade over (seconds)
static constexpr f32 NHV_FADE = 0.3f;

void Camera::step(f32 dtime)
{
	// NetHack Voxel: flat sprites (Graphics) apply to the held item too;
	// switching it redraws the item at once
	const bool flat = g_settings->getBool("nhv_flat_sprites");
	if (flat != m_nhv_flat) {
		m_nhv_flat = flat;
		m_wieldnode->setFlat(flat);
		m_wieldnode->setItem(m_wield_item_next, m_client);
		m_wieldnode->setLightColorAndAnimation(m_player_light_color, m_client->getAnimationTime());
		m_nhv_offnode->setFlat(flat);
		m_nhv_off_item.clear(); // (redrawn below)
	}
	// NetHack Voxel: hands down (a kick) and the view shaking
	if (m_nhv_down_anim >= 0.0f) {
		m_nhv_down_anim += dtime * 2.2f;
		if (m_nhv_down_anim >= 1.0f)
			m_nhv_down_anim = -1.0f;
	}
	if (m_nhv_shake > 0.0f)
		m_nhv_shake = std::max(0.0f, m_nhv_shake - dtime * 4.0f);
	// NetHack Voxel: a stab
	if (m_nhv_stab_anim >= 0.0f) {
		m_nhv_stab_anim += dtime * 2.8f;
		if (m_nhv_stab_anim >= 1.0f)
			m_nhv_stab_anim = -1.0f;
	}
	// NetHack Voxel: the left hand's swing
	if (m_nhv_off_anim >= 0.0f) {
		m_nhv_off_anim += dtime * 3.5f;
		if (m_nhv_off_anim >= 1.0f)
			m_nhv_off_anim = -1.0f;
	}

	bool was_under_zero = m_wield_change_timer < 0;
	m_wield_change_timer = MYMIN(m_wield_change_timer + dtime, 0.125);

	// NetHack Voxel: halfway through a fade, the new picture goes in
	if (m_nhv_fade > 0.0f) {
		m_nhv_fade = std::max(0.0f, m_nhv_fade - dtime);
		if (!m_nhv_fade_swapped && m_nhv_fade <= NHV_FADE / 2) {
			m_nhv_fade_swapped = true;
			updateWieldedTool();
		}
	}

	if (m_wield_change_timer >= 0 && was_under_zero) {
		updateWieldedTool();
	}

	if (m_view_bobbing_state != 0)
	{
		//f32 offset = dtime * m_view_bobbing_speed * 0.035;
		f32 offset = dtime * m_view_bobbing_speed * 0.030;
		if (m_view_bobbing_state == 2) {
			// Animation is getting turned off
			if (m_view_bobbing_anim < 0.25) {
				m_view_bobbing_anim -= offset;
			} else if (m_view_bobbing_anim > 0.75) {
				m_view_bobbing_anim += offset;
			} else if (m_view_bobbing_anim < 0.5) {
				m_view_bobbing_anim += offset;
				if (m_view_bobbing_anim > 0.5)
					m_view_bobbing_anim = 0.5;
			} else {
				m_view_bobbing_anim -= offset;
				if (m_view_bobbing_anim < 0.5)
					m_view_bobbing_anim = 0.5;
			}

			if (m_view_bobbing_anim <= 0 || m_view_bobbing_anim >= 1 ||
					fabs(m_view_bobbing_anim - 0.5) < 0.01) {
				m_view_bobbing_anim = 0;
				m_view_bobbing_state = 0;
			}
		}
		else {
			float was = m_view_bobbing_anim;
			m_view_bobbing_anim = my_modf(m_view_bobbing_anim + offset);
			bool step = (was == 0 ||
					(was < 0.5f && m_view_bobbing_anim >= 0.5f) ||
					(was > 0.5f && m_view_bobbing_anim <= 0.5f));
			if(step) {
				m_client->getEventManager()->put(new SimpleTriggerEvent(MtEvent::VIEW_BOBBING_STEP));
			}
		}
	}

	if (m_digging_button != -1) {
		f32 offset = dtime * 3.5f;
		float m_digging_anim_was = m_digging_anim;
		m_digging_anim += offset;
		if (m_digging_anim >= 1)
		{
			m_digging_anim = 0;
			m_digging_button = -1;
		}
		float lim = 0.15;
		if(m_digging_anim_was < lim && m_digging_anim >= lim)
		{
			if (m_digging_button == 0) {
				m_client->getEventManager()->put(new SimpleTriggerEvent(MtEvent::CAMERA_PUNCH_LEFT));
			} else if(m_digging_button == 1) {
				m_client->getEventManager()->put(new SimpleTriggerEvent(MtEvent::CAMERA_PUNCH_RIGHT));
			}
		}
	}
}

static inline v2f dir(const v2f &pos_dist)
{
	f32 x = pos_dist.X - WIELDMESH_OFFSET_X;
	f32 y = pos_dist.Y - WIELDMESH_OFFSET_Y;

	f32 x_abs = std::fabs(x);
	f32 y_abs = std::fabs(y);

	if (x_abs >= y_abs) {
		y *= (1.0f / x_abs);
		x /= x_abs;
	}

	if (y_abs >= x_abs) {
		x *= (1.0f / y_abs);
		y /= y_abs;
	}

	return v2f(std::fabs(x), std::fabs(y));
}

void Camera::addArmInertia(f32 player_yaw)
{
	m_cam_vel.X = std::fabs(rangelim(m_last_cam_pos.X - player_yaw,
		-100.0f, 100.0f) / 0.016f) * 0.01f;
	m_cam_vel.Y = std::fabs((m_last_cam_pos.Y - m_camera_direction.Y) / 0.016f);
	f32 gap_X = std::fabs(WIELDMESH_OFFSET_X - m_wieldmesh_offset.X);
	f32 gap_Y = std::fabs(WIELDMESH_OFFSET_Y - m_wieldmesh_offset.Y);

	if (m_cam_vel.X > 1.0f || m_cam_vel.Y > 1.0f) {
		/*
		    The arm moves relative to the camera speed,
		    with an acceleration factor.
		*/

		if (m_cam_vel.X > 1.0f) {
			if (m_cam_vel.X > m_cam_vel_old.X)
				m_cam_vel_old.X = m_cam_vel.X;

			f32 acc_X = 0.12f * (m_cam_vel.X - (gap_X * 0.1f));
			m_wieldmesh_offset.X += m_last_cam_pos.X < player_yaw ? acc_X : -acc_X;

			if (m_last_cam_pos.X != player_yaw)
				m_last_cam_pos.X = player_yaw;

			m_wieldmesh_offset.X = rangelim(m_wieldmesh_offset.X,
				WIELDMESH_OFFSET_X - (WIELDMESH_AMPLITUDE_X * 0.5f),
				WIELDMESH_OFFSET_X + (WIELDMESH_AMPLITUDE_X * 0.5f));
		}

		if (m_cam_vel.Y > 1.0f) {
			if (m_cam_vel.Y > m_cam_vel_old.Y)
				m_cam_vel_old.Y = m_cam_vel.Y;

			f32 acc_Y = 0.12f * (m_cam_vel.Y - (gap_Y * 0.1f));
			m_wieldmesh_offset.Y +=
				m_last_cam_pos.Y > m_camera_direction.Y ? acc_Y : -acc_Y;

			if (m_last_cam_pos.Y != m_camera_direction.Y)
				m_last_cam_pos.Y = m_camera_direction.Y;

			m_wieldmesh_offset.Y = rangelim(m_wieldmesh_offset.Y,
				WIELDMESH_OFFSET_Y - (WIELDMESH_AMPLITUDE_Y * 0.5f),
				WIELDMESH_OFFSET_Y + (WIELDMESH_AMPLITUDE_Y * 0.5f));
		}

		m_arm_dir = dir(m_wieldmesh_offset);
	} else {
		/*
		    Now the arm gets back to its default position when the camera stops,
		    following a vector, with a smooth deceleration factor.
		*/

		f32 dec_X = 0.35f * (std::min(15.0f, m_cam_vel_old.X) * (1.0f +
			(1.0f - m_arm_dir.X))) * (gap_X / 20.0f);

		f32 dec_Y = 0.25f * (std::min(15.0f, m_cam_vel_old.Y) * (1.0f +
			(1.0f - m_arm_dir.Y))) * (gap_Y / 15.0f);

		if (gap_X < 0.1f)
			m_cam_vel_old.X = 0.0f;

		m_wieldmesh_offset.X -=
			m_wieldmesh_offset.X > WIELDMESH_OFFSET_X ? dec_X : -dec_X;

		if (gap_Y < 0.1f)
			m_cam_vel_old.Y = 0.0f;

		m_wieldmesh_offset.Y -=
			m_wieldmesh_offset.Y > WIELDMESH_OFFSET_Y ? dec_Y : -dec_Y;
	}
}

void Camera::updateOffset()
{
	v3f cp = m_camera_position / BS;

	// Update offset if too far away from the center of the map
	m_camera_offset = v3s16(
		floorf(cp.X / CAMERA_OFFSET_STEP) * CAMERA_OFFSET_STEP,
		floorf(cp.Y / CAMERA_OFFSET_STEP) * CAMERA_OFFSET_STEP,
		floorf(cp.Z / CAMERA_OFFSET_STEP) * CAMERA_OFFSET_STEP
	);

	// No need to update m_cameranode as that will be done before the next render.
}

void Camera::update(LocalPlayer* player, f32 frametime, f32 tool_reload_ratio)
{
	// Get player position
	// Smooth the movement when walking up stairs
	v3f old_player_position = m_playernode->getPosition();
	v3f player_position = player->getPosition();

	f32 yaw = player->getYaw();
	f32 pitch = player->getPitch();

	// NetHack Voxel: while locked the view keeps the angles it had, though
	// the mouse goes on turning the player (the server reads that)
	if (player->hud_flags & HUD_FLAG_NHV_CAMERA_LOCK) {
		if (!m_nhv_locked) {
			m_nhv_locked = true;
			m_nhv_locked_yaw = yaw;
			m_nhv_locked_pitch = pitch;
		}
		yaw = m_nhv_locked_yaw;
		pitch = m_nhv_locked_pitch;
	} else {
		m_nhv_locked = false;
	}

	// This is worse than `LocalPlayer::getPosition()` but
	// mods expect the player head to be at the parent's position
	// plus eye height.
	if (player->getParent())
		player_position = player->getParent()->getPosition();

	// Smooth the camera movement after the player instantly moves upward due to stepheight.
	// The smoothing usually continues until the camera position reaches the player position.
	float player_stepheight = player->getCAO() ? player->getCAO()->getStepHeight() : HUGE_VALF;
	float upward_movement = player_position.Y - old_player_position.Y;
	if (upward_movement < 0.01f || upward_movement > player_stepheight) {
		m_stepheight_smooth_active = false;
	} else if (player->touching_ground) {
		m_stepheight_smooth_active = true;
	}
	if (m_stepheight_smooth_active) {
		f32 oldy = old_player_position.Y;
		f32 newy = player_position.Y;
		f32 t = std::exp(-23 * frametime);
		player_position.Y = oldy * t + newy * (1-t);
	}

	// Set player node transformation
	m_playernode->setPosition(player_position);
	m_playernode->setRotation(v3f(0, -1 * yaw, 0));
	m_playernode->updateAbsolutePosition();

	// Get camera tilt timer (hurt animation)
	float cameratilt = fabs(fabs(player->hurt_tilt_timer-0.75)-0.75);

	// Calculate and translate the head SceneNode offsets
	{
		v3f eye_offset = player->getEyeOffset();
		switch(m_camera_mode) {
		case CAMERA_MODE_ANY:
		case CameraMode_END:
			assert(false);
			break;
		case CAMERA_MODE_FIRST:
			eye_offset += player->eye_offset_first;
			break;
		case CAMERA_MODE_THIRD:
			eye_offset += player->eye_offset_third;
			break;
		case CAMERA_MODE_THIRD_FRONT:
			eye_offset.X += player->eye_offset_third_front.X;
			eye_offset.Y += player->eye_offset_third_front.Y;
			eye_offset.Z -= player->eye_offset_third_front.Z;
			break;
		}

		// Set head node transformation
		eye_offset.Y += cameratilt * -player->hurt_tilt_strength;
		m_headnode->setPosition(eye_offset);
		// (VoxHack: the game's tilt to the side - nhv_camera::get_roll -
		// eased toward, so it sways smoothly between the game's steps)
		static f32 nhv_roll = 0.0f;
		{
			f32 want = nhv_camera::get_roll();
			f32 k = MYMIN(1.0f, frametime * 6.0f);
			nhv_roll += (want - nhv_roll) * k;
		}
		m_headnode->setRotation(v3f(pitch, 0,
			cameratilt * player->hurt_tilt_strength + nhv_roll));
		m_headnode->updateAbsolutePosition();
	}


	// Compute relative camera position and target
	v3f rel_cam_pos = v3f(0,0,0);
	v3f rel_cam_target = v3f(0,0,1);
	v3f rel_cam_up = v3f(0,1,0);

	if (m_cache_view_bobbing_amount != 0.0f && m_view_bobbing_anim != 0.0f &&
		m_camera_mode < CAMERA_MODE_THIRD) {
		f32 bobfrac = my_modf(m_view_bobbing_anim * 2);
		f32 bobdir = (m_view_bobbing_anim < 0.5) ? 1.0 : -1.0;

		f32 bobknob = 1.2;
		f32 bobtmp = std::sin(std::pow(bobfrac, bobknob) * M_PI);

		v3f bobvec = v3f(
			0.3 * bobdir * std::sin(bobfrac * M_PI),
			-0.28 * bobtmp * bobtmp,
			0.);

		rel_cam_pos += bobvec * m_cache_view_bobbing_amount;
		rel_cam_target += bobvec * m_cache_view_bobbing_amount;
		rel_cam_up.rotateXYBy(-0.03 * bobdir * bobtmp * M_PI * m_cache_view_bobbing_amount);
	}

	// Compute absolute camera position and target
	m_headnode->getAbsoluteTransformation().transformVect(m_camera_position, rel_cam_pos);
	m_camera_direction = m_headnode->getAbsoluteTransformation()
			.rotateAndScaleVect(rel_cam_target - rel_cam_pos);

	v3f abs_cam_up = m_headnode->getAbsoluteTransformation()
			.rotateAndScaleVect(rel_cam_up);

	// Reposition the camera for third person view
	if (m_camera_mode > CAMERA_MODE_FIRST)
	{
		v3f my_cp = m_camera_position;

		if (m_camera_mode == CAMERA_MODE_THIRD_FRONT)
			m_camera_direction *= -1;

		my_cp.Y += 2;

		// Calculate new position
		bool abort = false;
		for (int i = BS; i <= BS * 2.75; i++) {
			my_cp.X = m_camera_position.X + m_camera_direction.X * -i;
			my_cp.Z = m_camera_position.Z + m_camera_direction.Z * -i;
			if (i > 12)
				my_cp.Y = m_camera_position.Y + (m_camera_direction.Y * -i);

			// Prevent camera positioned inside nodes
			const NodeDefManager *nodemgr = m_client->ndef();
			MapNode n = m_client->getEnv().getClientMap()
				.getNode(floatToInt(my_cp, BS));

			const ContentFeatures& features = nodemgr->get(n);
			if (features.walkable) {
				my_cp.X += m_camera_direction.X*-1*-BS/2;
				my_cp.Z += m_camera_direction.Z*-1*-BS/2;
				my_cp.Y += m_camera_direction.Y*-1*-BS/2;
				abort = true;
				break;
			}
		}

		// If node blocks camera position don't move y to height
		if (abort && my_cp.Y > player_position.Y+BS*2)
			my_cp.Y = player_position.Y+BS*2;

		// update the camera position in third-person mode to render blocks behind player
		// and correctly apply liquid post FX.
		m_camera_position = my_cp;
	}

	// (VoxHack: a cutscene's camera circling a point, looking at it -
	// nhv_camera::get_orbit - placed here every frame, so it goes round
	// smoothly; what it looks at eased toward where the game says)
	{
		static f32 nhv_look_y = 0.0f;
		static bool nhv_orbiting = false;
		nhv_camera::Orbit o = nhv_camera::get_orbit();
		if (o.on) {
			if (!nhv_orbiting)
				nhv_look_y = o.look_y;
			nhv_orbiting = true;
			nhv_look_y += (o.look_y - nhv_look_y) * MYMIN(1.0f, frametime * 3.0f);
			f32 ang = o.angle + o.speed * (porting::getTimeMs() - o.at_ms) / 1000.0f;
			v3f eye(o.center.X - std::sin(ang) * o.radius, o.center.Y + o.height,
					o.center.Z + std::cos(ang) * o.radius);
			v3f target(o.center.X, o.center.Y + nhv_look_y, o.center.Z);
			m_camera_position = eye * BS;
			m_camera_direction = (target - eye).normalize();
			abs_cam_up = v3f(0, 1, 0);
		} else {
			nhv_orbiting = false;
		}
	}

	// (VoxHack: a cutscene's camera flown along a path - nhv_camera::get_path
	// - placed here every frame: a smooth curve through its points, jumping
	// to a point that's a cut)
	{
		std::vector<nhv_camera::PathPoint> pts;
		u64 at_ms;
		if (nhv_camera::get_path(&pts, &at_ms)) {
			f32 t = (porting::getTimeMs() - at_ms) / 1000.0f;
			size_t i = 0;
			while (i + 1 < pts.size() && pts[i + 1].t <= t)
				i++;
			v3f pos = pts[i].pos;
			f32 yaw = pts[i].yaw, pitch = pts[i].pitch;
			if (i + 1 < pts.size() && !pts[i + 1].cut && pts[i + 1].t > pts[i].t) {
				// (Catmull-Rom: the points either side, where there's no cut
				// between - otherwise this one, again)
				const auto &p1 = pts[i], &p2 = pts[i + 1];
				const auto &p0 = (i > 0 && !p1.cut) ? pts[i - 1] : p1;
				const auto &p3 = (i + 2 < pts.size() && !pts[i + 2].cut) ? pts[i + 2] : p2;
				f32 u = (t - p1.t) / (p2.t - p1.t);
				auto cr = [u](f32 a, f32 b, f32 c, f32 d) {
					return 0.5f * ((2.0f * b) + (c - a) * u + (2.0f * a - 5.0f * b + 4.0f * c - d) * u * u
							+ (3.0f * b - a - 3.0f * c + d) * u * u * u);
				};
				// (angles the short way round from this point's)
				auto near_to = [](f32 a, f32 to) {
					while (a - to > core::PI)
						a -= 2.0f * core::PI;
					while (a - to < -core::PI)
						a += 2.0f * core::PI;
					return a;
				};
				f32 y1 = p1.yaw, y2 = near_to(p2.yaw, y1);
				f32 y0 = near_to(p0.yaw, y1), y3 = near_to(p3.yaw, y2);
				pos = v3f(cr(p0.pos.X, p1.pos.X, p2.pos.X, p3.pos.X),
						cr(p0.pos.Y, p1.pos.Y, p2.pos.Y, p3.pos.Y),
						cr(p0.pos.Z, p1.pos.Z, p2.pos.Z, p3.pos.Z));
				yaw = cr(y0, y1, y2, y3);
				pitch = cr(p0.pitch, p1.pitch, p2.pitch, p3.pitch);
			}
			m_camera_position = pos * BS;
			m_camera_direction = v3f(-std::sin(yaw) * std::cos(pitch), -std::sin(pitch),
					std::cos(yaw) * std::cos(pitch));
			abs_cam_up = v3f(0, 1, 0);
		}
	}

	// NetHack Voxel: shaking (a kick landing): a quick jitter, dying away
	v3f nhv_shake;
	if (m_nhv_shake > 0.0f) {
		f32 a = m_nhv_shake * m_nhv_shake * 0.06f * BS;
		nhv_shake = v3f((myrand_range(-100, 100) / 100.0f) * a,
				(myrand_range(-100, 100) / 100.0f) * a,
				(myrand_range(-100, 100) / 100.0f) * a);
	}
	// Set camera node transformation
	m_cameranode->setPosition(m_camera_position + nhv_shake - intToFloat(m_camera_offset, BS));
	m_cameranode->setUpVector(abs_cam_up);
	m_cameranode->updateAbsolutePosition();
	// *100 helps in large map coordinates
	m_cameranode->setTarget(m_camera_position + nhv_shake - intToFloat(m_camera_offset, BS)
		+ 100 * m_camera_direction);

	/*
	 * Apply server-sent FOV, instantaneous or smooth transition.
	 * If not, check for zoom and set to zoom FOV.
	 * Otherwise, default to m_cache_fov.
	 */
	if (m_fov_transition_active) {
		// Smooth FOV transition
		// Dynamically calculate FOV delta based on frametimes
		f32 delta = (frametime / m_transition_time) * m_fov_diff;
		m_curr_fov_degrees += delta;

		// Mark transition as complete if target FOV has been reached
		if ((m_fov_diff > 0.0f && m_curr_fov_degrees >= m_target_fov_degrees) ||
				(m_fov_diff < 0.0f && m_curr_fov_degrees <= m_target_fov_degrees)) {
			m_fov_transition_active = false;
			m_curr_fov_degrees = m_target_fov_degrees;
		}
	} else if (m_server_sent_fov) {
		// Instantaneous FOV change
		m_curr_fov_degrees = m_target_fov_degrees;
	} else if (player->getPlayerControl().zoom && player->getZoomFOV() > 0.001f) {
		// Player requests zoom, apply zoom FOV
		m_curr_fov_degrees = player->getZoomFOV();
	} else {
		// Set to client's selected FOV
		m_curr_fov_degrees = m_cache_fov;
	}
	m_curr_fov_degrees = rangelim(m_curr_fov_degrees, 1.0f, 160.0f);

	// FOV and aspect ratio
	const v2u32 &window_size = RenderingEngine::getWindowSize();
	m_aspect = (f32) window_size.X / (f32) window_size.Y;
	m_fov_y = m_curr_fov_degrees * M_PI / 180.0;
	// Increase vertical FOV on lower aspect ratios (<16:10)
	m_fov_y *= core::clamp(sqrt(16./10. / m_aspect), 1.0, 1.4);
	m_fov_x = 2 * atan(m_aspect * tan(0.5 * m_fov_y));
	m_cameranode->setAspectRatio(m_aspect);
	m_cameranode->setFOV(m_fov_y);

	// Make new matrices and frustum
	m_cameranode->updateMatrices();

	if (m_arm_inertia)
		addArmInertia(yaw);

	// Position the wielded item
	v3f wield_position = v3f(m_wieldmesh_offset.X, m_wieldmesh_offset.Y, 65);
	v3f wield_rotation = v3f(-100, 120, -100);
	wield_position.Y += std::abs(m_wield_change_timer)*320 - 40;
	if(m_digging_anim < 0.05 || m_digging_anim > 0.5)
	{
		f32 frac = 1.0;
		if(m_digging_anim > 0.5)
			frac = 2.0 * (m_digging_anim - 0.5);
		// This value starts from 1 and settles to 0
		f32 ratiothing = std::pow((1.0f - tool_reload_ratio), 0.5f);
		f32 ratiothing2 = (easeCurve(ratiothing*0.5))*2.0;
		wield_position.Y -= frac * 25.0f * std::pow(ratiothing2, 1.7f);
		wield_position.X -= frac * 35.0f * std::pow(ratiothing2, 1.1f);
		wield_rotation.Y += frac * 70.0f * std::pow(ratiothing2, 1.4f);
	}
	if (m_digging_button != -1)
	{
		f32 digfrac = m_digging_anim;
		wield_position.X -= 50 * std::sin(std::pow(digfrac, 0.8f) * M_PI);
		wield_position.Y += 24 * std::sin(digfrac * 1.8 * M_PI);
		wield_position.Z += 25 * 0.5;

		// Euler angles are PURE EVIL, so why not use quaternions?
		core::quaternion quat_begin(wield_rotation * core::DEGTORAD);
		core::quaternion quat_end(v3f(80, 30, 100) * core::DEGTORAD);
		core::quaternion quat_slerp;
		quat_slerp.slerp(quat_begin, quat_end, std::sin(digfrac * M_PI));
		quat_slerp.toEuler(wield_rotation);
		wield_rotation *= core::RADTODEG;
	} else {
		f32 bobfrac = my_modf(m_view_bobbing_anim);
		wield_position.X -= std::sin(bobfrac*M_PI*2.0) * 3.0;
		wield_position.Y += std::sin(my_modf(bobfrac*2.0)*M_PI) * 3.0;
	}
	// NetHack Voxel: a stab - the item drawn back a little, driven straight
	// out towards the middle of the view, pointing ahead, and pulled back
	if (m_nhv_stab_anim >= 0.0f) {
		f32 t = m_nhv_stab_anim;
		f32 out = t < 0.12f ? -0.25f * std::sin(t / 0.12f * M_PI * 0.5f)
			: t < 0.35f ? -0.25f + 1.25f * std::sin((t - 0.12f) / 0.23f * M_PI * 0.5f)
			: 1.0f - easeCurve((t - 0.35f) / 0.65f);
		f32 aim = std::sin(std::min(t / 0.35f, 1.0f) * M_PI * 0.5f)
			* (t < 0.35f ? 1.0f : 1.0f - easeCurve((t - 0.35f) / 0.65f));
		wield_position.Z += 55.0f * out;
		wield_position.X -= m_wieldmesh_offset.X * 0.55f * aim;
		wield_position.Y += 12.0f * aim;
		core::quaternion q_begin(wield_rotation * core::DEGTORAD);
		core::quaternion q_end(v3f(-90, 90, -45) * core::DEGTORAD);
		core::quaternion q;
		q.slerp(q_begin, q_end, aim * 0.8f);
		q.toEuler(wield_rotation);
		wield_rotation *= core::RADTODEG;
	}
	// NetHack Voxel: kicking, both hands drop out of view and come back
	f32 nhv_down = m_nhv_down_anim >= 0.0f ? std::sin(m_nhv_down_anim * M_PI) * 90.0f : 0.0f;
	wield_position.Y -= nhv_down;
	// (the side bars: in from them - as far in the view left as before in
	// the whole screen)
	const f32 nhv_in = WIELDMESH_OFFSET_X * 2.0f * s_nhv_view_side;
	wield_position.X -= nhv_in;
	const f32 nhv_turn = g_settings->getFloat("nhv_hand_turn");
	m_wieldnode->setPosition(wield_position);
	m_wieldnode->setRotation(nhv_turned(wield_rotation, nhv_turn));

	// NetHack Voxel: the left hand, mirrored across the middle of the view,
	// with its own swing (as the right hand's)
	if (m_nhv_offnode->isVisible()) {
		v3f off_pos = v3f(-m_wieldmesh_offset.X, m_wieldmesh_offset.Y, 65);
		v3f off_rot = v3f(-100, -120, 100);
		if (m_nhv_off_anim >= 0.0f) {
			f32 frac = m_nhv_off_anim;
			off_pos.X += 50 * std::sin(std::pow(frac, 0.8f) * M_PI);
			off_pos.Y += 24 * std::sin(frac * 1.8 * M_PI);
			off_pos.Z += 25 * 0.5;
			core::quaternion q_begin(off_rot * core::DEGTORAD);
			core::quaternion q_end(v3f(80, -30, -100) * core::DEGTORAD);
			core::quaternion q;
			q.slerp(q_begin, q_end, std::sin(frac * M_PI));
			q.toEuler(off_rot);
			off_rot *= core::RADTODEG;
		} else {
			// (sways the same way as the right hand, not mirrored)
			f32 bobfrac = my_modf(m_view_bobbing_anim);
			off_pos.X -= std::sin(bobfrac * M_PI * 2.0) * 3.0;
			off_pos.Y += std::sin(my_modf(bobfrac * 2.0) * M_PI) * 3.0;
		}
		off_pos.Y -= nhv_down;
		off_pos.X += nhv_in;
		m_nhv_offnode->setPosition(off_pos);
		m_nhv_offnode->setRotation(nhv_turned(off_rot, -nhv_turn));
	}

	m_player_light_color = player->light_color;
	video::SColor wield_light = m_player_light_color;
	if (m_nhv_fade > 0.0f) {
		// dark at the middle of the fade, back to normal at its ends
		f32 k = std::fabs(m_nhv_fade - NHV_FADE / 2) / (NHV_FADE / 2);
		wield_light.setRed(wield_light.getRed() * k);
		wield_light.setGreen(wield_light.getGreen() * k);
		wield_light.setBlue(wield_light.getBlue() * k);
	}
	// NetHack Voxel: a glow over the items in your hands (the game's
	// nhv_camera::get_hand_fx), pulsing - their colours drawn towards the
	// glow's, as bright as it whatever the light (the objects shader's
	// nhvHandGlow, while they're drawn: drawWieldedTool). Smoothly: the
	// pulse goes on from where it is when it quickens or slows (it doesn't
	// jump), and the glow fades in and out rather than coming and going.
	{
		nhv_camera::HandFx fx = nhv_camera::get_hand_fx();
		if (fx.amount > 0.0f) {
			m_nhv_glow_r = fx.r, m_nhv_glow_g = fx.g, m_nhv_glow_b = fx.b;
			m_nhv_glow_phase = std::fmod(m_nhv_glow_phase + frametime * fx.hz, 1.0f);
		}
		f32 want = fx.amount > 0.0f ? fx.amount : 0.0f;
		f32 step = frametime * 1.5f; // (a fade over about two thirds of a second)
		m_nhv_glow += std::max(-step, std::min(step, want - m_nhv_glow));
		if (m_nhv_glow > 0.001f) {
			// (low to high and back: a soft swell, not a blink)
			f32 p = fx.hz > 0.0f || fx.amount <= 0.0f
				? 0.5f - 0.5f * std::cos(m_nhv_glow_phase * 2.0f * M_PI) : 1.0f;
			nhv_camera::hand_glow[0] = m_nhv_glow_r / 255.0f;
			nhv_camera::hand_glow[1] = m_nhv_glow_g / 255.0f;
			nhv_camera::hand_glow[2] = m_nhv_glow_b / 255.0f;
			nhv_camera::hand_glow[3] = std::min(1.0f, m_nhv_glow * (0.2f + 0.8f * p));
		} else {
			nhv_camera::hand_glow[3] = 0.0f;
		}
	}
	m_wieldnode->setLightColorAndAnimation(wield_light,
			m_client->getAnimationTime());
	if (m_nhv_offnode->isVisible())
		m_nhv_offnode->setLightColorAndAnimation(wield_light,
				m_client->getAnimationTime());

	// Set render distance
	updateViewingRange();

	// If the player is walking, swimming, or climbing,
	// view bobbing is enabled and free_move is off,
	// start (or continue) the view bobbing animation.
	const v3f &speed = player->getSpeed();
	const bool movement_XZ = std::hypot(speed.X, speed.Z) > BS;
	const bool movement_Y = std::abs(speed.Y) > BS;

	const bool walking = movement_XZ && player->touching_ground;
	const bool swimming = (movement_XZ || player->swimming_vertical) && player->in_liquid;
	const bool climbing = movement_Y && player->is_climbing;
	const bool flying = g_settings->getBool("free_move")
		&& m_client->checkLocalPrivilege("fly");
	if ((walking || swimming || climbing) && !flying) {
		// Start animation
		m_view_bobbing_state = 1;
		m_view_bobbing_speed = MYMIN(speed.getLength(), 70);
	} else if (m_view_bobbing_state == 1) {
		// Stop animation
		m_view_bobbing_state = 2;
		m_view_bobbing_speed = 60;
	}
}

void Camera::updateViewingRange()
{
	f32 viewing_range = g_settings->getFloat("viewing_range");

	m_cameranode->setNearValue(0.1f * BS);

	m_draw_control.wanted_range = std::fmin(adjustDist(viewing_range, getFovMax()), 6000);
	if (m_draw_control.range_all) {
		m_cameranode->setFarValue(100000.0);
		return;
	}
	m_cameranode->setFarValue(std::fmax(2000, m_draw_control.wanted_range) * BS);
}

void Camera::setDigging(s32 button)
{
	// If placing, do not desynchronize the animation and placement sound.
	if (button == 1) {
		m_digging_button = button;
		m_digging_anim = 0.0f;
	} else if (m_digging_button == -1) {
		// Any other action.
		m_digging_button = button;
	}
}

void Camera::wield(const ItemStack &item, bool animate)
{
	if (item.name != m_wield_item_next.name ||
			item.metadata != m_wield_item_next.metadata) {
		// NetHack Voxel: the same inventory item (letter) with a new
		// picture fades over instead of being put away and taken out
		const std::string invlet = item.metadata.getString("nhv_invlet");
		bool same = animate && !invlet.empty() && m_wield_change_timer >= 0
				&& invlet == m_wield_item_next.metadata.getString("nhv_invlet");
		m_wield_item_next = item;
		if (same) {
			m_nhv_fade = NHV_FADE;
			m_nhv_fade_swapped = false;
			return;
		}

		if (!animate) {
			updateWieldedTool();
			return;
		}

		if (m_wield_change_timer > 0)
			m_wield_change_timer = -m_wield_change_timer;
		else if (m_wield_change_timer == 0)
			m_wield_change_timer = -0.001;
	}
}

void Camera::drawWieldedTool(core::matrix4* translation)
{
	// Clear Z buffer so that the wielded tool stays in front of world geometry
	m_wieldmgr->getVideoDriver()->clearBuffers(video::ECBF_DEPTH);

	// Draw the wielded node (in a separate scene manager)
	scene::ICameraSceneNode* cam = m_wieldmgr->getActiveCamera();
	cam->setAspectRatio(m_cameranode->getAspectRatio());
	cam->setFOV(72.0*M_PI/180.0);
	cam->setNearValue(10);
	cam->setFarValue(1000);
	if (translation != NULL)
	{
		core::matrix4 startMatrix = cam->getAbsoluteTransformation();
		core::vector3df focusPoint = (cam->getTarget()
				- cam->getAbsolutePosition()).setLength(1)
				+ cam->getAbsolutePosition();

		core::vector3df camera_pos =
				(startMatrix * *translation).getTranslation();
		cam->setPosition(camera_pos);
		cam->updateAbsolutePosition();
		cam->setTarget(focusPoint);
	}
	nhv_camera::hand_glow_drawing = true; // (NetHack Voxel: only they glow)
	m_wieldmgr->drawAll();
	nhv_camera::hand_glow_drawing = false;
}

void Camera::toggleCameraMode()
{
	if (m_camera_mode == CAMERA_MODE_FIRST)
		m_camera_mode = CAMERA_MODE_THIRD;
	else if (m_camera_mode == CAMERA_MODE_THIRD)
		m_camera_mode = CAMERA_MODE_THIRD_FRONT;
	else
		m_camera_mode = CAMERA_MODE_FIRST;
}

void Camera::drawNametags()
{
	core::matrix4 trans = m_cameranode->getProjectionMatrix();
	trans *= m_cameranode->getViewMatrix();

	// This isn't the actual size, just a placeholder so we can easily apply
	// the user's font size preference...
	const u32 default_font_size = 16;
	// ...by multiplying this in.
	const f32 font_size_mult = g_fontengine->getFontSize(FM_Unspecified) / (float)default_font_size;

	// Minimum distance until z-scaled nametags actually become smaller
	const f32 minimum_d = 3.0f * BS;
	// Smoothing constant: larger = slower size falloff with distance
	const f32 smoothing_k = 4.0f * BS;

	video::IVideoDriver *driver = RenderingEngine::get_video_driver();
	v2u32 screensize = driver->getScreenSize();

	// Note: hidden nametags (e.g. GenericCAO) are removed from the array
	for (const Nametag *nametag : m_nametags) {
		v3f pos = nametag->parent_node->getAbsolutePosition() + nametag->pos * BS;
		f32 transformed_pos[4] = { pos.X, pos.Y, pos.Z, 1.0f };
		trans.multiplyWith1x4Matrix(transformed_pos);
		if (transformed_pos[3] <= 0) // negative Z means behind camera
			continue;
		f32 zDiv = transformed_pos[3] == 0.0f ? 1.0f : (1.0f / transformed_pos[3]);

		u32 font_size = 0;
		if (nametag->scale_z) {
			// Higher default since nametag should be reasonably visible
			// even at distance.
			u32 base_size = nametag->textsize.value_or(default_font_size * 3.2f);
			f32 adjusted_d = std::max(transformed_pos[3] - minimum_d, 0.0f);
			// Normalized for base_size * BS
			f32 scale = (smoothing_k / (adjusted_d + smoothing_k)) / BS;
			font_size = myround(font_size_mult *
				rangelim(base_size * BS * scale, 0, base_size));
		} else {
			font_size = myround(font_size_mult * nametag->textsize.value_or(default_font_size));
		}
		if (font_size <= 1)
			continue;
		// TODO: This is quite primitive. It would be better to let the GPU handle
		// scaling (draw to RTT first?).
		{
			// Because the current approach puts a high load on the font engine
			// we quantize the font size and set an arbitrary maximum...
			font_size = MYMIN(font_size, 256);
			if (font_size > 128)
				font_size &= ~(1|2|4);
			else if (font_size > 64)
				font_size &= ~(1|2);
			else if (font_size > 32)
				font_size &= ~1;
		}
		auto *font = g_fontengine->getFont(font_size);
		assert(font);

		const auto wtext = utf8_to_wide(nametag->text);
		// Measure dimensions with escapes removed
		core::dimension2du textsize = font->getDimension(unescape_translate(wtext).c_str());
		v2s32 screen_pos;
		screen_pos.X = screensize.X *
			(0.5f + transformed_pos[0] * zDiv * 0.5f) - textsize.Width / 2;
		screen_pos.Y = screensize.Y *
			(0.5f - transformed_pos[1] * zDiv * 0.5f) - textsize.Height / 2;
		core::rect<s32> size(0, 0, textsize.Width, textsize.Height);

		auto bgcolor = nametag->getBgColor(m_show_nametag_backgrounds);
		if (bgcolor.getAlpha() != 0) {
			core::rect<s32> bg_size(-2, 0, textsize.Width + 2, textsize.Height);
			driver->draw2DRectangle(bgcolor, bg_size + screen_pos);
		}

		// but draw text with escapes
		font->draw(translate_string(wtext).c_str(),
			size + screen_pos, nametag->textcolor);
	}
}

Nametag *Camera::addNametag(const Nametag &params)
{
	assert(params.parent_node);
	auto *nametag = new Nametag(params);
	m_nametags.push_back(nametag);
	return nametag;
}

void Camera::removeNametag(Nametag *nametag)
{
	auto it = std::find(m_nametags.begin(), m_nametags.end(), nametag);
	assert(it != m_nametags.end());
	m_nametags.erase(it);
	delete nametag;
}

std::array<core::plane3d<f32>, 4> Camera::getFrustumCullPlanes() const
{
	using scene::SViewFrustum;
	const auto &frustum_planes = m_cameranode->getViewFrustum()->planes;
	return {
		frustum_planes[SViewFrustum::VF_LEFT_PLANE],
		frustum_planes[SViewFrustum::VF_RIGHT_PLANE],
		frustum_planes[SViewFrustum::VF_BOTTOM_PLANE],
		frustum_planes[SViewFrustum::VF_TOP_PLANE],
	};
}

void Camera::nhvSetOffhand(const ItemStack &item)
{
	std::string s = item.getItemString();
	if (s == m_nhv_off_item)
		return;
	m_nhv_off_item = s;
	m_nhv_offnode->setItem(item, m_client);
	m_nhv_offnode->setVisible(!item.empty());
	m_nhv_offnode->setLightColorAndAnimation(m_player_light_color, m_client->getAnimationTime());
}

void Camera::updateWieldedTool()
{
	m_wieldnode->setItem(m_wield_item_next, m_client);
	m_wieldnode->setLightColorAndAnimation(m_player_light_color, m_client->getAnimationTime());
}
