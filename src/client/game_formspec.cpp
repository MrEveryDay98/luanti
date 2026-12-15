// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (C) 2010-2013 celeron55, Perttu Ahola <celeron55@gmail.com>

#include "game_formspec.h"
#include "nhv_demo.h" // (VoxHack)

#include "gettext.h"
#include "nodemetadata.h"
#include "renderingengine.h"
#include "client/fontengine.h"
#include <IGUIFont.h>
#include "client.h"
#include "scripting_client.h"
#include "cpp_api/s_client_common.h"
#include "clientmap.h"
#include "gui/guiFormSpecMenu.h"
#include "gui/mainmenumanager.h"
#include "gui/touchcontrols.h"
#include "gui/touchscreeneditor.h"
#include "gui/guiPasswordChange.h"
#include "gui/guiPasswordChange.h"
#include "gui/guiOpenURL.h"
#include "gui/guiVolumeChange.h"
#include "localplayer.h"

/*
	Text input system
*/

struct TextDestNodeMetadata : public TextDest
{
	TextDestNodeMetadata(v3s16 p, Client *client)
	{
		m_p = p;
		m_client = client;
	}
	void gotText(const StringMap &fields)
	{
		m_client->sendNodemetaFields(m_p, "", fields);
	}

	v3s16 m_p;
	Client *m_client;
};

struct TextDestPlayerInventory : public TextDest
{
	TextDestPlayerInventory(Client *client)
	{
		m_client = client;
		m_formname.clear();
	}
	TextDestPlayerInventory(Client *client, const std::string &formname)
	{
		m_client = client;
		m_formname = formname;
	}
	void gotText(const StringMap &fields)
	{
		m_client->sendInventoryFields(m_formname, fields);
	}

	Client *m_client;
};

struct LocalScriptingFormspecHandler : public TextDest
{
	LocalScriptingFormspecHandler(const std::string &formname, ScriptApiClientCommon *script)
	{
		m_formname = formname;
		m_script = script;
	}

	void gotText(const StringMap &fields)
	{
		m_script->on_formspec_input(m_formname, fields);
	}

	ScriptApiClientCommon *m_script = nullptr;
};

struct HardcodedPauseFormspecHandler : public TextDest
{
	HardcodedPauseFormspecHandler(Client *client = nullptr) : m_client(client)
	{
		m_formname = "MT_PAUSE_MENU";
	}

	Client *m_client = nullptr;

	void gotText(const StringMap &fields)
	{
		if (fields.find("btn_settings") != fields.end()) {
			g_gamecallback->openSettings();
			return;
		}

		if (fields.find("btn_sound") != fields.end()) {
			g_gamecallback->changeVolume();
			return;
		}

		if (fields.find("btn_exit_menu") != fields.end()) {
			nhv_demo::play_leave(); // (VoxHack: a demo left - no more of it)
			g_gamecallback->disconnect();
			return;
		}

		// VoxHack: Help shows the keys (the game's help screen)
		if (fields.find("btn_nhv_help") != fields.end()) {
			if (m_client)
				m_client->sendChatMessage(L"/nhvhelp");
			return;
		}

		// VoxHack: the game's achievements, NetHack's options (the game shows them)
		if (fields.find("btn_nhv_achievements") != fields.end()) {
			if (m_client)
				m_client->sendChatMessage(L"/nhvachievements");
			return;
		}
		if (fields.find("btn_nhv_options") != fields.end()) {
			if (m_client)
				m_client->sendChatMessage(L"/nhvoptions");
			return;
		}

		// NetHack Voxel: Quit saves and goes back to the game's title screen
		if (fields.find("btn_nhv_title") != fields.end()) {
			if (m_client)
				m_client->sendChatMessage(L"/nhvtitle");
			return;
		}

		if (fields.find("btn_exit_os") != fields.end()) {
			g_gamecallback->exitToOS();
#ifndef __ANDROID__
			RenderingEngine::get_raw_device()->closeDevice();
#endif
			return;
		}

		if (fields.find("btn_change_password") != fields.end()) {
			g_gamecallback->changePassword();
			return;
		}
	}
};

struct LegacyDeathFormspecHandler : public TextDest
{
	LegacyDeathFormspecHandler(Client *client)
	{
		m_formname = "MT_DEATH_SCREEN";
		m_client = client;
	}

	void gotText(const StringMap &fields)
	{
		if (fields.find("quit") != fields.end())
			m_client->sendRespawnLegacy();
	}

	Client *m_client = nullptr;
};

/* Form update callback */

class NodeMetadataFormSource: public IFormSource
{
public:
	NodeMetadataFormSource(ClientMap *map, v3s16 p):
		m_map(map),
		m_p(p)
	{
	}
	const std::string &getForm() const
	{
		static const std::string empty_string = "";
		NodeMetadata *meta = m_map->getNodeMetadata(m_p);

		if (!meta)
			return empty_string;

		return meta->getString("formspec");
	}

	virtual std::string resolveText(const std::string &str)
	{
		NodeMetadata *meta = m_map->getNodeMetadata(m_p);

		if (!meta)
			return str;

		return meta->resolveString(str);
	}

	ClientMap *m_map;
	v3s16 m_p;
};

class PlayerInventoryFormSource: public IFormSource
{
public:
	PlayerInventoryFormSource(Client *client):
		m_client(client)
	{
	}

	const std::string &getForm() const
	{
		LocalPlayer *player = m_client->getEnv().getLocalPlayer();

		if (!player->inventory_formspec_override.empty())
			return player->inventory_formspec_override;

		return player->inventory_formspec;
	}

	Client *m_client;
};


//// GameFormSpec

void GameFormSpec::init(Client *client, RenderingEngine *rendering_engine, InputHandler *input)
{
	m_client = client;
	m_rendering_engine = rendering_engine;
	m_input = input;
	m_pause_script = std::make_unique<PauseMenuScripting>(client);
	m_pause_script->loadBuiltin();

	// Make sure any remaining game callback requests are cleared out.
	*g_gamecallback = MainGameCallback();
}

void GameFormSpec::deleteFormspec()
{
	if (m_formspec) {
		m_formspec->drop();
		m_formspec = nullptr;
	}
	if (m_nhv_demo_fs) {
		m_nhv_demo_fs->drop();
		m_nhv_demo_fs = nullptr;
	}
}

void GameFormSpec::reset()
{
	if (m_formspec)
		m_formspec->quitMenu();
	if (m_nhv_demo_fs)
		m_nhv_demo_fs->quitMenu();
	deleteFormspec();
}

// (VoxHack: a demo playing - where the menus it recorded go: their own slot,
// so the pause menu (Esc: to leave it) doesn't take their place)
GUIFormSpecMenu *&GameFormSpec::nhvSlot()
{
	return nhv_demo::playing() ? m_nhv_demo_fs : m_formspec;
}

// (and out of the menu stack: drawn, but the keys still the demo's - Space,
// W, S, Esc - not the menu's, which no one's there to answer)
void GameFormSpec::nhvViewOnly()
{
	if (nhv_demo::playing() && m_nhv_demo_fs)
		g_menumgr.deletingMenu(m_nhv_demo_fs);
}

bool GameFormSpec::handleEmptyFormspec(const std::string &formspec, const std::string &formname)
{
	if (formspec.empty()) {
		GUIModalMenu *menu = g_menumgr.tryGetTopMenu();
		if (menu && (formname.empty() || formname == menu->getName())) {
			// `m_formspec` will be fixed up in `GameFormSpec::update()`
			menu->quitMenu();
		}
		return true;
	}
	return false;
}

void GameFormSpec::showFormSpec(const std::string &formspec, const std::string &formname)
{
	// (VoxHack: a demo playing - a recorded menu closed: only its own)
	if (formspec.empty() && nhv_demo::playing()) {
		if (m_nhv_demo_fs && (formname.empty() || formname == m_nhv_demo_fs->getName()))
			m_nhv_demo_fs->quitMenu();
		return;
	}
	if (handleEmptyFormspec(formspec, formname))
		return;

	FormspecFormSource *fs_src =
		new FormspecFormSource(formspec);
	TextDestPlayerInventory *txt_dst =
		new TextDestPlayerInventory(m_client, formname);

	// Replace the currently open formspec
	GUIFormSpecMenu *&slot = nhvSlot();
	GUIFormSpecMenu::create(slot, m_client, m_rendering_engine->get_gui_env(),
		fs_src, txt_dst, m_client->getFormspecPrepend(),
		m_client->getSoundManager());
	slot->setName(formname);
	nhvViewOnly();
}

void GameFormSpec::showCSMFormSpec(const std::string &formspec, const std::string &formname)
{
	if (handleEmptyFormspec(formspec, formname))
		return;

	FormspecFormSource *fs_src = new FormspecFormSource(formspec);
	LocalScriptingFormspecHandler *txt_dst =
		new LocalScriptingFormspecHandler(formname, m_client->getScript());

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setName(formname);
}

void GameFormSpec::showPauseMenuFormSpec(const std::string &formspec, const std::string &formname)
{
	// The pause menu env is a trusted context like the mainmenu env and provides
	// the in-game settings formspec.
	// Neither CSM nor the server must be allowed to mess with it.

	// If we send updated formspec contents, we can either (1) recycle the old
	// GUIFormSpecMenu or (2) close the old and open a new one. This is option 2.
	(void)handleEmptyFormspec("", formname);
	if (formspec.empty())
		return;

	FormspecFormSource *fs_src = new FormspecFormSource(formspec);
	LocalScriptingFormspecHandler *txt_dst =
		new LocalScriptingFormspecHandler(formname, m_pause_script.get());

	GUIFormSpecMenu *fs = nullptr;
	GUIFormSpecMenu::create(fs, m_client, m_rendering_engine->get_gui_env(),
			// Ignore formspec prepend.
			fs_src, txt_dst, "",
			m_client->getSoundManager());

	fs->setName(formname);
	fs->doPause = true;
	fs->drop(); // 1 reference held by `g_menumgr`
}

void GameFormSpec::showNodeFormspec(const std::string &formspec, const v3s16 &nodepos)
{
	infostream << "Launching custom inventory view" << std::endl;

	InventoryLocation inventoryloc;
	inventoryloc.setNodeMeta(nodepos);

	NodeMetadataFormSource *fs_src = new NodeMetadataFormSource(
		&m_client->getEnv().getClientMap(), nodepos);
	TextDest *txt_dst = new TextDestNodeMetadata(nodepos, m_client);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
		fs_src, txt_dst, m_client->getFormspecPrepend(),
		m_client->getSoundManager());

	m_formspec->setFormSpec(formspec, inventoryloc);
}

void GameFormSpec::showPlayerInventory(const std::string *fs_override)
{
	/*
	 * Don't permit to open inventory is CAO or player doesn't exists.
	 * This prevent showing an empty inventory at player load
	 */

	LocalPlayer *player = m_client->getEnv().getLocalPlayer();
	if (!player || !player->getCAO())
		return;

	infostream << "Game: Launching inventory" << std::endl;

	auto fs_src = std::make_unique<PlayerInventoryFormSource>(m_client);

	InventoryLocation inventoryloc;
	inventoryloc.setCurrentPlayer();

	if (fs_override) {
		// Temporary overwrite for this specific formspec.
		player->inventory_formspec_override = *fs_override;
	} else {
		// Show the regular inventory formspec
		player->inventory_formspec_override.clear();
	}

	// If prevented by Client-Side Mods
	if (m_client->modsLoaded() && m_client->getScript()->on_inventory_open(m_client->getInventory(inventoryloc)))
		return;

	// Empty formspec -> do not show.
	if (fs_src->getForm().empty())
		return;

	TextDest *txt_dst = new TextDestPlayerInventory(m_client);

	GUIFormSpecMenu *&slot = nhvSlot(); // (VoxHack: a demo's - nhvSlot)
	GUIFormSpecMenu::create(slot, m_client, m_rendering_engine->get_gui_env(),
		fs_src.get(), txt_dst, m_client->getFormspecPrepend(),
		m_client->getSoundManager());

	slot->setFormSpec(fs_src->getForm(), inventoryloc);
	fs_src.release(); // owned by GUIFormSpecMenu
	nhvViewOnly();
	// (VoxHack: recording a demo - you opened it: the server never hears)
	nhv_demo::record_inventory_opened();
}

#define SIZE_TAG "size[14.25,7.275,true]" // Fixed size (ignored in touchscreen mode)

// VoxHack: the pause menu's tips, inside the menu at its left (the buttons
// are in its middle) - not out beside it, over the HUD's side bars. Each
// line is its own label, placed exactly.
// The tips' size in menu units (w, h: 0 0 without a font), and the tips
// drawn with their top left at <x,y>
static const wchar_t *const tip_keys[] = {L"F2", L"F3"};
static const wchar_t *const tip_what[] = {L"NetHackWiki", L"NetHack's commands"};
static double tipsUnit()
{
	return GUIFormSpecMenu::getFixedImgsize(RenderingEngine::getDisplayDensity() * 96,
		g_settings->getFloat("gui_scaling", 0.5f, 42.0f));
}
static void pauseMenuTipsSize(double &w, double &h)
{
	w = h = 0;
	gui::IGUIFont *font = g_fontengine->getFont();
	if (!font)
		return;
	const double u = tipsUnit();
	const double key_w = (font->getDimension(L"F3").Width + font->getDimension(L"  ").Width) / u;
	const double line_h = font->getDimension(L"Ag").Height * 1.3 / u;
	w = font->getDimension(L"Tips").Width / u;
	for (size_t i = 0; i < 2; i++)
		w = std::max(w, key_w + font->getDimension(tip_what[i]).Width / u);
	h = 3 * line_h;
}
static std::string pauseMenuTips(double x, double y)
{
	gui::IGUIFont *font = g_fontengine->getFont();
	if (!font)
		return "";
	const double u = tipsUnit();
	// (the key column's width, in menu units)
	double key_w = (font->getDimension(L"F3").Width + font->getDimension(L"  ").Width) / u;
	const double line_h = font->getDimension(L"Ag").Height * 1.3 / u;
	std::ostringstream os;
	os << "style_type[label;noclip=true]";
	// (a label's y is the middle of its line)
	y += line_h / 2;
	os << "label[" << x << "," << y << ";\x1b(c@#FFD25A)Tips]";
	for (size_t i = 0; i < 2; i++) {
		y += line_h;
		os << "label[" << x << "," << y << ";\x1b(c@#FFD080)" << wide_to_utf8(tip_keys[i]) << "]"
			<< "label[" << (x + key_w) << "," << y << ";\x1b(c@#E8E6DF)"
			<< wide_to_utf8(tip_what[i]) << "]";
	}
	return os.str();
}

void GameFormSpec::showPauseMenu()
{
	std::string control_text;

	if (g_touchcontrols) {
		control_text = strgettext("Controls:\n"
			"No menu open:\n"
			"- slide finger: look around\n"
			"- tap: place/punch/use (default)\n"
			"- long tap: dig/use (default)\n"
			"Menu/inventory open:\n"
			"- double tap (outside):\n"
			" --> close\n"
			"- touch stack, touch slot:\n"
			" --> move stack\n"
			"- touch&drag, tap 2nd finger\n"
			" --> place single item to slot\n"
			);
	}

	auto simple_singleplayer_mode = m_client->m_simple_singleplayer_mode;

	const float button_height = 0.8f;
	const float spacing = 0.38f;
	float ypos = simple_singleplayer_mode ? 1.05f : 0.325f;
	std::ostringstream os;

	// VoxHack: the buttons, as wide as the widest label needs (at least the
	// usual 3.5), centred; the menu as tall as they need
	struct PauseButton { bool exits; const char *name; std::string label; };
	std::vector<PauseButton> buttons;
	// TRANSLATORS: Pause menu button, try to keep the translation short
	buttons.push_back({true, "btn_continue", strgettext("Continue")});
	if (!simple_singleplayer_mode && !nhv_demo::playing())
		// TRANSLATORS: Pause menu button, try to keep the translation short
		buttons.push_back({false, "btn_change_password", strgettext("Change Password")});
	// (VoxHack: a demo playing - no game to ask for these)
	const bool demo = nhv_demo::playing();
	// VoxHack: the keys, explained (the game shows them)
	if (!demo)
		buttons.push_back({true, "btn_nhv_help", strgettext("Help")});
	// VoxHack: the game's achievements and NetHack's own options
	if (!demo)
		buttons.push_back({true, "btn_nhv_achievements", strgettext("Achievements")});
	// (VoxHack's options and NetHack's, one screen: Luanti's Settings below)
	if (!demo)
		buttons.push_back({true, "btn_nhv_options", strgettext("Options")});
	// TRANSLATORS: Try to keep the translation short
	buttons.push_back({false, "btn_settings", strgettext("Settings")});
#ifndef __ANDROID__
#if USE_SOUND
	// TRANSLATORS: Pause menu button, try to keep the translation short
	buttons.push_back({false, "btn_sound", strgettext("Sound Volume")});
#endif
#endif
	// NetHack Voxel: no main menu to go back to; Quit saves and goes back to
	// the game's title screen (Quit there leaves the game) - a demo playing:
	// it's left (back to the game, if it was played from its title)
	if (demo)
		buttons.push_back({true, "btn_exit_menu", strgettext("Leave the demo")});
	else
		buttons.push_back({true, "btn_nhv_title", strgettext("Quit")});

	double menu_w = 14.25;
	double button_w = 3.5;
	if (gui::IGUIFont *font = g_fontengine->getFont()) {
		const double u = GUIFormSpecMenu::getFixedImgsize(
			RenderingEngine::getDisplayDensity() * 96,
			g_settings->getFloat("gui_scaling", 0.5f, 42.0f));
		for (const PauseButton &b : buttons)
			button_w = std::max(button_w,
				font->getDimension(utf8_to_wide(b.label).c_str()).Width / u + 1.2);
		button_w = std::min(button_w, menu_w - 0.8);
	}
	double menu_h = std::max(7.275, ypos + buttons.size() * (button_height + spacing) + 0.3);
	// (VoxHack: the tips at the left, clear of the buttons - the menu made
	// wider for them, as far as the screen allows; else under the buttons)
	double tips_w = 0, tips_h = 0, tips_x = 0.4, tips_y = 1.0;
	if (simple_singleplayer_mode)
		pauseMenuTipsSize(tips_w, tips_h);
	if (tips_w > 0) {
		const double gap = 0.6;
		const double need = button_w + 2 * (tips_x + tips_w + gap);
		const double most = RenderingEngine::getWindowSize().X / tipsUnit() * 0.94;
		if (need <= std::max(menu_w, most)) {
			menu_w = std::max(menu_w, need);
		} else {
			tips_x = (menu_w - tips_w) / 2;
			tips_y = menu_h;
			menu_h += tips_h + 0.3;
		}
	}
	const double button_x = (menu_w - button_w) / 2;

	// (VoxHack: retro mode's small screen - the menu fitted to it, not a
	// fixed size that would run off it)
	const bool fit = g_settings->getBool("nhv_retro");
	os << "formspec_version[2]size[" << menu_w << "," << menu_h << (fit ? "]" : ",true]");

	if (simple_singleplayer_mode) {
		os << "style_type[label;halign=center;valign=center]";
		os << "label[" << button_x << ",0;" << button_w << "," << ypos << ";" << strgettext("Game paused") << "]";
	}

	os << "container[" << button_x << ",0]";
	for (size_t i = 0; i < buttons.size(); i++) {
		const PauseButton &b = buttons[i];
		if (i > 0)
			ypos += button_height + spacing;
		os << (b.exits ? "button_exit[0," : "button[0,") << ypos << ";" << button_w << ","
			<< button_height << ";" << b.name << ";" << b.label << "]";
	}
	os << "container_end[]";
	// VoxHack: tips, inside the menu at its left
	// (the wiki viewer and the command list are easy to miss)
	if (simple_singleplayer_mode)
		os << pauseMenuTips(tips_x, tips_y);
	if (!control_text.empty()) {
		os << "textarea[9.25,0.8;4.625,6.1;;" << control_text << ";]";
	}
	// NetHack Voxel: no version / server information
	if (false) {
	os << "textarea[0.375,0.8;4.625,6.075;;" << PROJECT_NAME_C " " VERSION_STRING "\n"
		<< "\n" <<  strgettext("Game info:") << "\n";

	const std::string &address = m_client->getAddressName();
	// TRANSLATORS: Game mode (server or singleplayer)
	os << strgettext("- Mode: ");
	if (!simple_singleplayer_mode) {
		if (address.empty())
			os << strgettext("Hosting server");
		else
			os << strgettext("Remote server");
	} else {
		os << strgettext("Singleplayer");
	}
	os << "\n";
	if (simple_singleplayer_mode || address.empty()) {
		static const std::string on = strgettext("On");
		static const std::string off = strgettext("Off");
		// Note: Status of enable_damage and creative_mode settings is intentionally
		// NOT shown here because the game might roll its own damage system and/or do
		// a per-player Creative Mode, in which case writing it here would mislead.
		bool damage = g_settings->getBool("enable_damage");
		const std::string &announced = g_settings->getBool("server_announce") ? on : off;
		if (!simple_singleplayer_mode) {
			if (damage) {
				const std::string &pvp = g_settings->getBool("enable_pvp") ? on : off;
				// TRANSLATORS: PvP = Player versus Player
				os << strgettext("- PvP: ") << pvp << "\n";
			}
			os << strgettext("- Public: ") << announced << "\n";
			std::string server_name = g_settings->get("server_name");
			str_formspec_escape(server_name);
			if (announced == on && !server_name.empty())
				os << strgettext("- Server Name: ") << server_name;

		}
	}
	os << ";]";
	}

	/* Create menu */
	/* Note: FormspecFormSource and LocalFormspecHandler  *
	 * are deleted by guiFormSpecMenu                     */
	FormspecFormSource *fs_src = new FormspecFormSource(os.str());
	HardcodedPauseFormspecHandler *txt_dst = new HardcodedPauseFormspecHandler(m_client);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
			fs_src, txt_dst, m_client->getFormspecPrepend(),
			m_client->getSoundManager());
	m_formspec->setFocus("btn_continue");
	// game will be paused in next step, if in singleplayer (see Game::m_is_paused)
	m_formspec->doPause = true;
}

void GameFormSpec::showDeathFormspecLegacy()
{
	static std::string formspec_str =
		std::string("formspec_version[2]") +
		SIZE_TAG
		"bgcolor[#320000b4;true]"
		"style_type[label;halign=center;valign=center]"
		"label[5.375,1.85;3.5,0.8;" + gettext("You died") + "]"
		"button_exit[5.375,3.725;3.5,0.8;btn_respawn;" + gettext("Respawn") + "]"
		;

	/* Create menu */
	/* Note: FormspecFormSource and LocalFormspecHandler  *
	 * are deleted by guiFormSpecMenu                     */
	FormspecFormSource *fs_src = new FormspecFormSource(formspec_str);
	LegacyDeathFormspecHandler *txt_dst = new LegacyDeathFormspecHandler(m_client);

	GUIFormSpecMenu::create(m_formspec, m_client, m_rendering_engine->get_gui_env(),
		fs_src, txt_dst, m_client->getFormspecPrepend(),
		m_client->getSoundManager());
	m_formspec->setFocus("btn_respawn");
}

void GameFormSpec::update()
{
	/*
	   make sure menu is on top
	   1. Delete formspec menu reference if menu was removed
	   2. Else, make sure formspec menu is on top
	*/
	// (VoxHack: a demo's recorded menu, closed: let go of)
	if (m_nhv_demo_fs && m_nhv_demo_fs->getReferenceCount() == 1) {
		m_nhv_demo_fs->drop();
		m_nhv_demo_fs = nullptr;
	}
	if (!m_formspec)
		return;

	if (m_formspec->getReferenceCount() == 1) {
		// See GUIFormSpecMenu::create what refcnt = 1 means
		this->deleteFormspec();
		return;
	}

	auto &loc = m_formspec->getFormspecLocation();
	if (loc.type == InventoryLocation::NODEMETA) {
		NodeMetadata *meta = m_client->getEnv().getClientMap().getNodeMetadata(loc.p);
		if (!meta || meta->getString("formspec").empty()) {
			m_formspec->quitMenu();
			return;
		}
	}

	if (isMenuActive())
		guiroot->bringToFront(m_formspec);
}

void GameFormSpec::disableDebugView()
{
	if (m_formspec) {
		m_formspec->setDebugView(false);
	}
}

/* returns false if game should exit, otherwise true
 */
bool GameFormSpec::handleCallbacks()
{
	auto texture_src = m_client->getTextureSource();

	if (g_gamecallback->disconnect_requested) {
		g_gamecallback->disconnect_requested = false;
		return false;
	}

	if (g_gamecallback->settings_requested) {
		m_pause_script->open_settings();
		g_gamecallback->settings_requested = false;
	}

	if (g_gamecallback->changepassword_requested) {
		(void)make_irr<GUIPasswordChange>(guienv, guiroot, -1,
				       &g_menumgr, m_client, texture_src);
		g_gamecallback->changepassword_requested = false;
	}

	if (g_gamecallback->changevolume_requested) {
		(void)make_irr<GUIVolumeChange>(guienv, guiroot, -1,
				     &g_menumgr, texture_src);
		g_gamecallback->changevolume_requested = false;
	}

	if (g_gamecallback->touchscreenlayout_requested) {
		(new GUITouchscreenLayout(guienv, guiroot, -1,
				     &g_menumgr, texture_src))->drop();
		g_gamecallback->touchscreenlayout_requested = false;
	}

	if (!g_gamecallback->show_open_url_dialog.empty()) {
		(void)make_irr<GUIOpenURLMenu>(guienv, guiroot, -1,
				 &g_menumgr, texture_src, g_gamecallback->show_open_url_dialog);
		g_gamecallback->show_open_url_dialog.clear();
	}

	return true;
}

#ifdef __ANDROID__
bool GameFormSpec::handleAndroidUIInput()
{
	// FIXME: m_formspec and this value are not in sync at all times.
	GUIModalMenu *menu = g_menumgr.tryGetTopMenu();
	if (menu) {
		menu->getAndroidUIInput();
		return true;
	}
	return false;
}
#endif
