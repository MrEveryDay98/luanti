// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (C) 2010-2013 kwolekr, Ryan Kwolek <kwolekr@minetest.net>
// Copyright (C) 2017 red-001 <red-001@outlook.ie>

#pragma once

#include "irrlichttypes_bloated.h"
#include <string>
#include "util/enum_string.h"

#define HUD_DIR_LEFT_RIGHT 0
#define HUD_DIR_RIGHT_LEFT 1
#define HUD_DIR_TOP_BOTTOM 2
#define HUD_DIR_BOTTOM_TOP 3

#define HUD_CORNER_UPPER  0
#define HUD_CORNER_LOWER  1
#define HUD_CORNER_CENTER 2

#define HUD_STYLE_BOLD   1
#define HUD_STYLE_ITALIC 2
#define HUD_STYLE_MONO   4
// VoxHack: moved across with the big map as it scrolls (client/hud.h's
// nhv_map_scroll: one shift for them all, eased smoothly every frame)
#define HUD_STYLE_NHV_MAP_SCROLL 256
// VoxHack: drawn only while the HUD flag nhv_big_map is on (the big map's
// squares: kept while it's closed, not sent all over again each time it
// opens)
#define HUD_STYLE_NHV_BIG_MAP 512
// VoxHack: in the side bars' own font (client/fontengine.h's FM_NhvBar)
#define HUD_STYLE_NHV_BAR 1024
// VoxHack: the zoomed corner map's squares - moved with it as it follows
// you (client/hud.h's nhv_near_map: one shift across and down for them
// all, eased every frame) and cut off at its box's edges
#define HUD_STYLE_NHV_NEAR_MAP 2048

// Note that these visibility flags do not determine if the hud items are
// actually drawn, but rather, whether to draw the item should the rest
// of the game state permit it.
#define HUD_FLAG_HOTBAR_VISIBLE        (1 << 0)
#define HUD_FLAG_HEALTHBAR_VISIBLE     (1 << 1)
#define HUD_FLAG_CROSSHAIR_VISIBLE     (1 << 2)
#define HUD_FLAG_WIELDITEM_VISIBLE     (1 << 3)
#define HUD_FLAG_BREATHBAR_VISIBLE     (1 << 4)
#define HUD_FLAG_MINIMAP_VISIBLE       (1 << 5)
#define HUD_FLAG_MINIMAP_RADAR_VISIBLE (1 << 6)
#define HUD_FLAG_BASIC_DEBUG           (1 << 7)
#define HUD_FLAG_CHAT_VISIBLE          (1 << 8)
// NetHack Voxel: the camera stays put while the mouse still turns the player
// (for the action wheel), right-click doesn't swing the arm by itself, and
// toggling nhv_swing plays one swing (when an action really happens)
#define HUD_FLAG_NHV_CAMERA_LOCK       (1 << 9)
#define HUD_FLAG_NHV_NO_PLACE_SWING    (1 << 10)
#define HUD_FLAG_NHV_SWING             (1 << 11)
// nothing selects hotbar slots; the number keys are sent to the server as
// "/nhvkey <n>" (the game's action keys)
#define HUD_FLAG_NHV_ACTION_KEYS       (1 << 12)
// tell the server when the chat prompt opens and closes ("/nhvchat open",
// "/nhvchat close") and when any menu does ("/nhvmenu open" / "close"), so
// the game can pause meanwhile
#define HUD_FLAG_NHV_CHAT_EVENTS       (1 << 13)
// the hero is confused / stunned: walking is rotated (a slow drift) /
// reversed, and looking up and down is inverted
#define HUD_FLAG_NHV_CONFUSED          (1 << 14)
#define HUD_FLAG_NHV_STUNNED           (1 << 15)
// the hero is hallucinating: the screen waves and its colours drift (the
// confused / stunned flags add a gentler wave)
#define HUD_FLAG_NHV_HALLU             (1 << 16)
// left-click doesn't swing the arm by itself either: the server swings it
// (nhv_swing) only when an attack really happens
#define HUD_FLAG_NHV_NO_DIG_SWING      (1 << 17)
// everything drawn at full brightness, ignoring light (the prefab editor)
#define HUD_FLAG_NHV_FULLBRIGHT        (1 << 18)
// the left hand (dual wielding): toggling nhv_off_swing swings it once; what
// it holds is the player's inventory list "nhv_offhand" (empty: no left hand)
#define HUD_FLAG_NHV_OFF_SWING         (1 << 19)
// toggling nhv_hands_down drops both hands out of view and brings them back
// (a kick: your body moved, not your arms); toggling nhv_shake shakes the
// view for a moment (a kick landing)
#define HUD_FLAG_NHV_HANDS_DOWN        (1 << 20)
#define HUD_FLAG_NHV_SHAKE             (1 << 21)
// the 3D view at the window's full resolution, whatever "undersampling" says
// (the level atlas); the setting itself is left alone
#define HUD_FLAG_NHV_FULL_RES          (1 << 22)
// toggling nhv_stab thrusts the wielded item forward once (a polearm's or
// Snickersnee's hit from a distance)
#define HUD_FLAG_NHV_STAB              (1 << 23)
// no outline round what's pointed at (the game: outside the editors)
#define HUD_FLAG_NHV_NO_SELECTION      (1 << 24)
// the big map open: its elements (HUD_STYLE_NHV_BIG_MAP) drawn
#define HUD_FLAG_NHV_BIG_MAP           (1 << 25)

#define HUD_PARAM_HOTBAR_ITEMCOUNT 1
#define HUD_PARAM_HOTBAR_IMAGE 2
#define HUD_PARAM_HOTBAR_SELECTED_IMAGE 3

#define HUD_HOTBAR_ITEMCOUNT_DEFAULT 8
#define HUD_HOTBAR_ITEMCOUNT_MAX     32

#define HOTBAR_IMAGE_SIZE 48

enum HudElementType {
	HUD_ELEM_IMAGE     = 0,
	HUD_ELEM_TEXT      = 1,
	HUD_ELEM_STATBAR   = 2,
	HUD_ELEM_INVENTORY = 3,
	HUD_ELEM_WAYPOINT  = 4,
	HUD_ELEM_IMAGE_WAYPOINT = 5,
	HUD_ELEM_COMPASS   = 6,
	HUD_ELEM_MINIMAP   = 7,
	HUD_ELEM_HOTBAR    = 8,
};

enum HudElementStat : u8 {
	HUD_STAT_POS = 0,
	HUD_STAT_NAME,
	HUD_STAT_SCALE,
	HUD_STAT_TEXT,
	HUD_STAT_NUMBER,
	HUD_STAT_ITEM,
	HUD_STAT_DIR,
	HUD_STAT_ALIGN,
	HUD_STAT_OFFSET,
	HUD_STAT_WORLD_POS,
	HUD_STAT_SIZE,
	HUD_STAT_Z_INDEX,
	HUD_STAT_TEXT2,
	HUD_STAT_STYLE,
	HUD_STAT_HIDEABLE,
	HudElementStat_END // Dummy for validity check
};

enum HudCompassDir {
	HUD_COMPASS_ROTATE = 0,
	HUD_COMPASS_ROTATE_REVERSE,
	HUD_COMPASS_TRANSLATE,
	HUD_COMPASS_TRANSLATE_REVERSE,
};

struct HudElement {
	HudElementType type;
	v2f pos;
	std::string name;
	v2f scale;
	std::string text;
	u32 number;
	u32 item;
	u32 dir;
	v2f align;
	v2f offset;
	v3f world_pos;
	v2f size; // Either pixel size (int) or fractional scaling of text (float)
	s16 z_index = 0;
	std::string text2;
	u32 style;
	bool hideable = true;
};

extern const EnumString es_HudElementType[];
extern const EnumString es_HudElementStat[];
extern const EnumString es_HudBuiltinElement[];

// Minimap stuff

enum MinimapType {
	MINIMAP_TYPE_OFF,
	MINIMAP_TYPE_SURFACE,
	MINIMAP_TYPE_RADAR,
	MINIMAP_TYPE_TEXTURE,
};

