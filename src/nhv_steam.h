// VoxHack: Steam, when the game is the Steam build
//
// The game has no Steam code of its own: the Steam build ships a separate
// program, steam/voxhack_steam.exe beside this one, which this starts and
// writes text lines to ("achieve medusa", "presence status Alex..."); that
// program talks to Steam (VoxHack's steam/helper: its README.md has the
// lines). The zip and itch builds don't ship it, and play exactly as without
// (every call here does nothing). A slow or stuck helper never holds the
// game up: lines are written by a thread of its own.
//
// What the game uses (core.nhv_steam*: l_nethack.cpp): achievements, by
// their API names in Steamworks (the game's own ids: achievements.lua),
// and rich presence (what friends see you doing).

#pragma once

#include <string>

namespace nhv_steam
{
// start the helper (main.cpp, before the window); false: there is none
bool init();
// let it store what's left and end (3 seconds at most)
void shutdown();
// the helper's running and hasn't said there's no Steam
bool active();
// unlock an achievement; true: passed on
bool achieve(const std::string &name);
// rich presence: key = value ("" clears that key); clear_presence: all
bool presence(const std::string &key, const std::string &value);
void clear_presence();
}
