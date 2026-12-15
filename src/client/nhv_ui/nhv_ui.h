// VoxHack: its own menus, drawn by RmlUi (lib/rmlui) through Irrlicht's
// driver - so retro mode's small screen, scaled up, takes them too
// (docs/menu-revamp.md in VoxHack's repository: the proof of concept).
#pragma once

class Client;

namespace nhv_ui
{

// Draw VoxHack's menus (in the HUD step, over everything else). Nothing to
// draw: nothing done, RmlUi not even started.
void draw(Client *client);

// Before the video driver goes: RmlUi's textures and geometry released.
void shutdown();

}
