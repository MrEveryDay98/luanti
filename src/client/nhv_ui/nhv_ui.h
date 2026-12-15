// VoxHack: its own menus, drawn by RmlUi (lib/rmlui) through Irrlicht's
// driver - so retro mode's small screen, scaled up, takes them too
// (docs/menu-revamp.md in VoxHack's repository: the proof of concept).
#pragma once

#include <string>

class Client;

namespace nhv_ui
{

// Draw VoxHack's menus (in the HUD step, over everything else). Nothing to
// draw: nothing done, RmlUi not even started.
void draw(Client *client);
// a batch of operations from the server (TOCLIENT_NHV_UI, JSON): screens
// opened, patched, closed; the stylesheet
void receive(Client *client, const std::string &json);

// Before the video driver goes: RmlUi's textures and geometry released.
void shutdown();

}
