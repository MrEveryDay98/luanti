// NetHack Voxel
// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include "lua_api/l_base.h"

// Bindings for nethack.dll (see nhcore/nhv_api.h in the NetHack Voxel
// repository). Registered as core.nh_* on the server side.
class ModApiNetHack : public ModApiBase {
private:
	static int l_nh_start(lua_State *L);
	static int l_nh_unload(lua_State *L);
	static int l_nh_state(lua_State *L);
	static int l_nh_wait(lua_State *L);
	static int l_nh_exit_code(lua_State *L);
	static int l_nh_request(lua_State *L);
	static int l_nh_send_key(lua_State *L);
	static int l_nh_send_text(lua_State *L);
	static int l_nh_send_menu(lua_State *L);
	static int l_nh_clear_input(lua_State *L);
	static int l_nh_poll_events(lua_State *L);
	static int l_nh_get_map(lua_State *L);
	static int l_nh_get_monsters(lua_State *L);
	static int l_nh_get_hero(lua_State *L);
	static int l_nh_get_inventory(lua_State *L);
	static int l_nh_get_floor_objects(lua_State *L);
	static int l_nh_jump_squares(lua_State *L);
	static int l_nh_get_container(lua_State *L);
	static int l_nh_glyph_info(lua_State *L);
	static int l_nh_max_glyph(lua_State *L);
	static int l_nhv_camera(lua_State *L);
	static int l_nhv_camera_roll(lua_State *L);
	static int l_nh_get_bubbles(lua_State *L);
	static int l_nhv_player_drift(lua_State *L);
	static int l_nhv_drift_facing(lua_State *L);
	static int l_nhv_hero_blind(lua_State *L);
	static int l_nhv_hand_fx(lua_State *L);
	static int l_nhv_steam(lua_State *L);
	static int l_nhv_steam_achieve(lua_State *L);
	static int l_nhv_steam_presence(lua_State *L);
	static int l_nhv_bubble_floor(lua_State *L);
	static int l_nhv_camera_orbit(lua_State *L);
	static int l_nhv_camera_path(lua_State *L);
	static int l_nhv_demo_info(lua_State *L);
	static int l_nhv_demo_list(lua_State *L);
	static int l_nhv_demo_delete(lua_State *L);
	static int l_nhv_demo_play(lua_State *L);
	static int l_nhv_demo_recording(lua_State *L);
	static int l_nhv_demo_restart(lua_State *L);
	static int l_nhv_voice_seconds(lua_State *L);
	static int l_nhv_map_scroll(lua_State *L);
	static int l_nhv_near_map(lua_State *L);
	static int l_nhv_hero_light(lua_State *L);
	static int l_nhv_rt_scan(lua_State *L);
	static int l_nhv_rt_lights(lua_State *L);
	static int l_nhv_rt_light_at(lua_State *L);
	static int l_nhv_console_margins(lua_State *L);
	static int l_nhv_view_sides(lua_State *L);
	static int l_nhv_fog(lua_State *L);
	static int l_nh_tile_count(lua_State *L);
	static int l_nh_cmap_name(lua_State *L);
	static int l_nh_cmap_tile(lua_State *L);
	static int l_nh_mon_name(lua_State *L);
	static int l_nh_obj_name(lua_State *L);
	static int l_nh_get_spells(lua_State *L);
	static int l_nh_game_id(lua_State *L);
	static int l_nh_level_await(lua_State *L);
	static int l_nh_level_progress(lua_State *L);
	static int l_nh_profile_read(lua_State *L);
	static int l_nh_profile_write(lua_State *L);
	static int l_nh_set_freemove(lua_State *L);
	static int l_nh_mm_grudge(lua_State *L);
	static int l_nh_set_monstates(lua_State *L);
	static int l_nh_get_all_monsters(lua_State *L);
	static int l_nh_move_monster(lua_State *L);
	static int l_nh_load(lua_State *L);
	static int l_nh_num_monsters(lua_State *L);
	static int l_nh_mon_info(lua_State *L);
	static int l_nh_get_missiles(lua_State *L);
	static int l_nh_get_rolls(lua_State *L);
	static int l_nh_get_boulders(lua_State *L);
	static int l_nh_clear_missiles(lua_State *L);
	static int l_nh_get_rays(lua_State *L);
	static int l_nh_get_lights(lua_State *L);
	static int l_nh_get_ball(lua_State *L);
	static int l_nh_get_shops(lua_State *L);
	static int l_nh_get_dungeons(lua_State *L);
	static int l_nh_level_proto(lua_State *L);
	static int l_nh_clear_rays(lua_State *L);

public:
	static void Initialize(lua_State *L, int top);
};
