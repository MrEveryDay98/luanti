// Luanti
// SPDX-License-Identifier: LGPL-2.1-or-later
// Copyright (C) 2010-2013 celeron55, Perttu Ahola <celeron55@gmail.com>
// Copyright (C) 2017 nerzhul, Loic Blot <loic.blot@unix-experience.fr>

#include <optional>
#include <irrlicht.h>
#include "IMeshCache.h"
#include "fontengine.h"
#include "client.h"
#include "clouds.h"
#include "util/numeric.h"
#include "guiscalingfilter.h"
#include "localplayer.h"
#include "gettext.h"
#include "client/hud.h"
#include "client/texturesource.h"
#include "camera.h"
#include "minimap.h"
#include "porting.h"
#include "clientmap.h"
#include "renderingengine.h"
#include "render/core.h"
#include "render/factory.h"
#include "filesys.h"
#include "irrlicht_changes/static_text.h"
#include "irrlicht_changes/CGUITTFont.h" // (VoxHack: the loading screen's font)
#include "irr_ptr.h"

RenderingEngine *RenderingEngine::s_singleton = nullptr;

/* Helper classes */

void FpsControl::reset()
{
	last_time = porting::getTimeUs();
}

void FpsControl::limit(IrrlichtDevice *device, f32 *dtime)
{
	const float fps_limit = device->isWindowFocused()
			? g_settings->getFloat("fps_max")
			: g_settings->getFloat("fps_max_unfocused");
	const u64 frametime_min = 1000000.0f / std::max(fps_limit, 1.0f);

	u64 time = porting::getTimeUs();

	if (time > last_time) // Make sure time hasn't overflowed
		busy_time = time - last_time;
	else
		busy_time = 0;

	if (busy_time < frametime_min) {
		sleep_time = frametime_min - busy_time;
		porting::preciseSleepUs(sleep_time);
	} else {
		sleep_time = 0;
	}

	// Read the timer again to accurately determine how long we actually slept,
	// rather than calculating it by adding sleep_time to time.
	time = porting::getTimeUs();

	if (time > last_time) // Make sure last_time hasn't overflowed
		*dtime = (time - last_time) / 1000000.0f;
	else
		*dtime = 0;

	last_time = time;
}

class FogShaderUniformSetter : public IShaderUniformSetter
{
	CachedPixelShaderSetting<float, 4> m_fog_color{"fogColor"};
	CachedPixelShaderSetting<float> m_fog_distance{"fogDistance"};
	CachedPixelShaderSetting<float> m_fog_shading_parameter{"fogShadingParameter"};
	// NetHack Voxel: the "nhv:xray" objects (sensed monsters, seen through
	// walls) aren't fogged either - they show through the blind fog
	bool m_no_fog = false;

public:
	void onSetMaterial(const video::SMaterial &material) override
	{
		m_no_fog = !material.FogEnable && material.ZBuffer == video::ECFN_DISABLED;
	}

	void onSetUniforms(video::IMaterialRendererServices *services) override
	{
		auto *driver = services->getVideoDriver();
		assert(driver);

		video::SColor fog_color;
		video::E_FOG_TYPE fog_type = video::EFT_FOG_LINEAR;
		f32 fog_start = 0;
		f32 fog_end = 0;
		f32 fog_density = 0;
		bool fog_pixelfog = false;
		bool fog_rangefog = false;
		driver->getFog(fog_color, fog_type, fog_start, fog_end, fog_density,
				fog_pixelfog, fog_rangefog);

		video::SColorf fog_colorf(fog_color);
		m_fog_color.set(fog_colorf, services);

		float parameter = 0;
		if (fog_end > 0)
			parameter = 1.0f / (1.0f - fog_start / fog_end);
		if (m_no_fog) {
			// (clarity = parameter * (1 - distance / fog end): all but 1)
			fog_end = 1e9f;
			parameter = 1.0f;
		}
		m_fog_distance.set(&fog_end, services);
		m_fog_shading_parameter.set(&parameter, services);
	}
};

IShaderUniformSetter *FogShaderUniformSetterFactory::create(const std::string &name)
{
	return new FogShaderUniformSetter();
}

/* Other helpers */

static std::optional<video::E_DRIVER_TYPE> chooseVideoDriver()
{
	auto &&configured_name = g_settings->get("video_driver");
	if (configured_name.empty())
		return std::nullopt;

	auto &&drivers = RenderingEngine::getSupportedVideoDrivers();
	for (auto driver: drivers) {
		auto &&info = RenderingEngine::getVideoDriverInfo(driver);
		if (!strcasecmp(configured_name.c_str(), info.name.c_str()))
			return driver;
	}

	errorstream << "Invalid video_driver specified: " << configured_name << std::endl;
	return std::nullopt;
}

static inline auto getVideoDriverName(video::E_DRIVER_TYPE driver)
{
	return RenderingEngine::getVideoDriverInfo(driver).friendly_name;
}

static IrrlichtDevice *createDevice(SIrrlichtCreationParameters params, std::optional<video::E_DRIVER_TYPE> requested_driver)
{
	if (requested_driver) {
		params.DriverType = *requested_driver;
		infostream << "Trying video driver " << getVideoDriverName(params.DriverType) << std::endl;
		if (auto *device = createDeviceEx(params))
			return device;
		errorstream << "Failed to initialize the " << getVideoDriverName(params.DriverType) << " video driver" << std::endl;
	}
	sanity_check(requested_driver != video::EDT_NULL);

	// try to find any working video driver
	for (auto fallback_driver: RenderingEngine::getSupportedVideoDrivers()) {
		if (fallback_driver == video::EDT_NULL || fallback_driver == requested_driver)
			continue;
		params.DriverType = fallback_driver;
		infostream << "Trying video driver " << getVideoDriverName(params.DriverType) << std::endl;
		if (auto *device = createDeviceEx(params))
			return device;
	}

	throw BaseException(gettext("Could not initialize any supported video driver!"));
}

/* RenderingEngine class */

RenderingEngine::RenderingEngine(MyEventReceiver *receiver)
{
	sanity_check(!s_singleton);

	// Resolution selection
	bool fullscreen = g_settings->getBool("fullscreen");
#ifdef __ANDROID__
	u16 screen_w = 0, screen_h = 0;
	bool window_maximized = false;
#else
	u16 screen_w = std::max<u16>(g_settings->getU16("screen_w"), 1);
	u16 screen_h = std::max<u16>(g_settings->getU16("screen_h"), 1);
	// If I…
	// 1. … set fullscreen = true and window_maximized = true on startup
	// 2. … set fullscreen = false later
	// on Linux with SDL, everything breaks.
	// => Don't do it.
	bool window_maximized = !fullscreen && g_settings->getBool("window_maximized");
#endif

	// bpp, fsaa, vsync
	bool vsync = g_settings->getBool("vsync");
	// Don't enable MSAA in OpenGL context creation if post-processing is enabled,
	// the post-processing pipeline handles it.
	bool enable_fsaa = g_settings->get("antialiasing") == "fsaa" &&
			!g_settings->getBool("enable_post_processing");
	u16 fsaa = enable_fsaa ? MYMAX(2, g_settings->getU16("fsaa")) : 0;

	// Determine driver
	auto driverType = chooseVideoDriver();

	SIrrlichtCreationParameters params = SIrrlichtCreationParameters();
	if (tracestream)
		params.LoggingLevel = ELL_DEBUG;
	params.WindowSize = core::dimension2d<u32>(screen_w, screen_h);
	params.AntiAlias = fsaa;
	params.Fullscreen = fullscreen;
	params.WindowMaximized = window_maximized;
	params.WindowResizable = 1; // 1 means always (required for window_maximized)
	params.Stencilbuffer = false;
	params.Vsync = vsync;
	params.EventReceiver = receiver;
	params.DriverDebug = g_settings->getBool("opengl_debug");

	// there is no standardized path for these on desktop
	std::string rel_path = std::string("client") + DIR_DELIM
			+ "shaders" + DIR_DELIM + "Irrlicht";
	params.OGLES2ShaderPath = (porting::path_share + DIR_DELIM + rel_path + DIR_DELIM).c_str();

	m_device = createDevice(params, driverType);
	driver = m_device->getVideoDriver();
	verbosestream << "Using the " << getVideoDriverName(driver->getDriverType()) << " video driver" << std::endl;

	// This changes the minimum allowed number of vertices in a VBO. Default is 500.
	driver->setMinHardwareBufferVertexCount(4);

	m_receiver = receiver;

	s_singleton = this;

	g_settings->registerChangedCallback("fullscreen", settingChangedCallback, this);
	g_settings->registerChangedCallback("window_maximized", settingChangedCallback, this);
	g_settings->registerChangedCallback("undersampling", settingChangedCallback, this);
}

RenderingEngine::~RenderingEngine()
{
	sanity_check(s_singleton == this);

	g_settings->deregisterAllChangedCallbacks(this);

	core.reset();
	m_device->closeDevice();
	m_device->drop();
	s_singleton = nullptr;
}

void RenderingEngine::settingChangedCallback(const std::string &name, void *data)
{
	IrrlichtDevice *device = static_cast<RenderingEngine*>(data)->m_device;
	if (name == "undersampling") {
		static_cast<RenderingEngine*>(data)->m_rebuild_core = true;
	} else if (name == "fullscreen") {
		device->setFullscreen(g_settings->getBool("fullscreen"));

	} else if (name == "window_maximized") {
		if (!device->isFullscreen()) {
			if (g_settings->getBool("window_maximized"))
				device->maximizeWindow();
			else
				device->restoreWindow();
		}
	}
}

v2u32 RenderingEngine::_getWindowSize() const
{
	if (core)
		return core->getVirtualSize();
	return m_device->getVideoDriver()->getScreenSize();
}

void RenderingEngine::setResizable(bool resize)
{
	m_device->setResizable(resize);
}

void RenderingEngine::cleanupMeshCache()
{
	auto mesh_cache = m_device->getSceneManager()->getMeshCache();
	mesh_cache->clear();
}

bool RenderingEngine::setupTopLevelWindow()
{
	return setWindowIcon();
}

bool RenderingEngine::setWindowIcon()
{
	// (VoxHack: its own - tools/make_icon.py - else Luanti's)
	irr_ptr<video::IImage> img(driver->createImageFromFile(
			(porting::path_share + "/textures/base/pack/nhv_icon.png").c_str()));
	if (!img)
		img.reset(driver->createImageFromFile(
				(porting::path_share + "/textures/base/pack/logo.png").c_str()));
	if (!img) {
		warningstream << "Could not load icon file." << std::endl;
		return false;
	}

	return m_device->setWindowIcon(img.get());
}

/*
	Draws a screen with a single text on it.
	Text will be removed when the screen is drawn the next time.
	Additionally, a progressbar can be drawn when percent is set between 0 and 100.
*/
// VoxHack: the loading screen - whatever is loading, however far: black,
// and "LOADING..." in white, in VoxHack's retro font, slanted (each
// letter drawn upright once into a picture, then copied to the screen a
// row of pixels at a time, each row shifted on from the one below: a
// pixel italic, every row whole), its letters hopping up one after another
// in a wave, as Symphony of the Night's "Now Loading" does
static gui::CGUITTFont *nhv_load_font = nullptr;
static u32 nhv_load_font_size = 0;
static u32 nhv_load_letters_size = 0; // (the picture of the letters: for this size)

static gui::IGUIFont *nhv_loading_font(gui::IGUIEnvironment *guienv, u32 size)
{
	if (nhv_load_font && nhv_load_font_size == size)
		return nhv_load_font;
	static gui::SGUITTFace *face = nullptr;
	if (!face) {
		std::string path = porting::path_share + DIR_DELIM "games" DIR_DELIM "nethackvoxel"
				DIR_DELIM "mods" DIR_DELIM "nhv" DIR_DELIM "fonts" DIR_DELIM "nhv_retro.ttf";
		face = gui::SGUITTFace::loadFace(path.c_str());
	}
	if (!face)
		return g_fontengine->getFont();
	if (nhv_load_font)
		nhv_load_font->drop();
	// (not smoothed: crisp pixels)
	nhv_load_font = gui::CGUITTFont::createTTFont(guienv, face, size, false, true);
	nhv_load_font_size = size;
	return nhv_load_font ? (gui::IGUIFont *)nhv_load_font : g_fontengine->getFont();
}

void RenderingEngine::draw_load_screen(const std::wstring &text,
		gui::IGUIEnvironment *guienv, ITextureSource *tsrc, float dtime,
		int percent, float *indef_pos, const std::wstring &bottom_text)
{
	nhvApplyRetro();
	v2u32 screensize = getWindowSize();
	auto *driver = get_video_driver();
	driver->beginScene(true, true, video::SColor(255, 0, 0, 0));

	// (a whole number of the font's pixels: it's drawn on a grid of 14, and at
	// any size between, FreeType leaves rows of holes across the letters)
	const u32 size = std::max<u32>(1, (screensize.Y / 14 + 7) / 14) * 14;
	gui::IGUIFont *font = nhv_loading_font(guienv, size);
	const std::wstring word = L"LOADING...";
	const f32 t = porting::getTimeMs() / 1000.0f;
	const s32 height = font->getDimension(L"L").Height;
	const f32 slant = 0.25f;                 // (pixels right per pixel up)
	const s32 hop = height * 0.35f;          // (how high a letter hops)
	const video::SColor white(255, 255, 255, 255);

	// the letters' places, centred (with a little room between them)
	std::vector<s32> widths;
	s32 total = 0;
	for (wchar_t c : word) {
		s32 w = font->getDimension(std::wstring(1, c).c_str()).Width + height / 10;
		widths.push_back(w);
		total += w;
	}
	// the letters drawn upright into a picture, side by side (once for each
	// size of the screen)
	// (found by name each time: never a picture the driver has let go of)
	video::ITexture *nhv_load_letters = driver->findTexture("nhv_loading");
	if (nhv_load_letters && nhv_load_letters_size != size) {
		driver->removeTexture(nhv_load_letters);
		nhv_load_letters = nullptr;
	}
	if (!nhv_load_letters && driver->queryFeature(video::EVDF_RENDER_TO_TARGET)) {
		nhv_load_letters = driver->addRenderTargetTexture(
				core::dimension2du(total, height), "nhv_loading", video::ECF_A8R8G8B8);
		nhv_load_letters_size = size;
		if (nhv_load_letters) {
			driver->setRenderTarget(nhv_load_letters, video::ECBF_COLOR | video::ECBF_DEPTH,
					video::SColor(0, 0, 0, 0));
			s32 lx = 0;
			for (size_t i = 0; i < word.size(); i++) {
				std::wstring c(1, word[i]);
				font->draw(c.c_str(), core::rect<s32>(lx, 0, lx + widths[i], height), white);
				lx += widths[i];
			}
			driver->setRenderTarget(nullptr, video::ECBF_NONE);
		}
	}

	s32 x = (s32)screensize.X / 2 - total / 2;
	s32 src_x = 0;
	const s32 base_y = (s32)screensize.Y / 2 - height / 2;
	for (size_t i = 0; i < word.size(); i++) {
		// (each in its turn: a hop, then waiting while the others go)
		f32 phase = t * 4.0f - i * 0.55f;
		f32 up = std::max(0.0f, std::sin(phase));
		s32 y = base_y - (s32)(up * up * hop);
		if (nhv_load_letters) {
			// (a row of pixels at a time, exactly: no seams; the picture's rows
			// are kept bottom first)
			for (s32 r = 0; r < height; r++) {
				s32 dx = (s32)((height - r) * slant);
				s32 sr = height - 1 - r;
				driver->draw2DImage(nhv_load_letters, core::position2d<s32>(x + dx, y + r),
						core::rect<s32>(src_x, sr, src_x + widths[i], sr + 1), nullptr, white, true);
			}
		} else {
			// (no drawing into pictures: upright)
			std::wstring c(1, word[i]);
			font->draw(c.c_str(), core::rect<s32>(x, y, x + widths[i], y + height), white);
		}
		x += widths[i];
		src_x += widths[i];
	}

	driver->endScene();
}

std::vector<video::E_DRIVER_TYPE> RenderingEngine::getSupportedVideoDrivers()
{
	// Only check these drivers. We do not support software and D3D in any capacity.
	// ordered by preference (best first)
	static const video::E_DRIVER_TYPE glDrivers[] = {
		video::EDT_OPENGL3,
		video::EDT_OPENGL,
		video::EDT_OGLES2,
		video::EDT_NULL,
	};
	std::vector<video::E_DRIVER_TYPE> drivers;

	for (auto driver : glDrivers) {
		if (IrrlichtDevice::isDriverSupported(driver))
			drivers.push_back(driver);
	}

	return drivers;
}

void RenderingEngine::initialize(Client *client, Hud *hud)
{
	const std::string &draw_mode = g_settings->get("3d_mode");
	m_client = client;
	m_hud = hud;
	m_rebuild_core = false;
	core.reset(createRenderingCore(draw_mode, m_device, client, hud));
}

void RenderingEngine::finalize()
{
	core.reset();
	m_client = nullptr;
	m_hud = nullptr;
}

extern bool nhv_full_res; // (render/plain.cpp)
extern bool nhv_retro; // (render/plain.cpp)
extern u16 nhv_retro_undersampling; // (render/plain.cpp)

void RenderingEngine::nhvApplyRetro()
{
	bool retro = g_settings->getBool("nhv_retro");
	// (the screen: nhv_retro_res, "<w>x<h>", 320..1920 by 200..1200)
	core::dimension2du screen(800, 600);
	unsigned w = 0, h = 0;
	if (sscanf(g_settings->get("nhv_retro_res").c_str(), "%ux%u", &w, &h) == 2 &&
			w >= 320 && w <= 1920 && h >= 200 && h <= 1200)
		screen = core::dimension2du(w, h);
	auto *driver = get_video_driver();
	driver->setVirtualScreenWholeScale(g_settings->getBool("nhv_retro_whole"));
	// (widescreen: as wide as the window's shape makes it - nhv_retro_wide)
	driver->setVirtualScreenWide(g_settings->getBool("nhv_retro_wide"));
	driver->setVirtualScreenSize(retro ? screen : core::dimension2du(0, 0));
	if (retro != nhv_retro) {
		// (the render resolution changes with it: render/plain.cpp)
		nhv_retro = retro;
		m_rebuild_core = true;
	}
	// (its game view drawn smaller still: 1/N of its screen)
	u16 under = rangelim(g_settings->getU16("nhv_retro_undersampling"), 1, 8);
	if (under != nhv_retro_undersampling) {
		nhv_retro_undersampling = under;
		if (retro)
			m_rebuild_core = true;
	}
}

void RenderingEngine::draw_scene(video::SColor skycolor, bool show_hud,
		bool draw_wield_tool, bool draw_crosshair)
{
	// NetHack Voxel: the hud flag nhv_full_res turns undersampling off
	if (m_client) {
		LocalPlayer *lp = m_client->getEnv().getLocalPlayer();
		bool full = lp && (lp->hud_flags & HUD_FLAG_NHV_FULL_RES);
		if (full != nhv_full_res) {
			nhv_full_res = full;
			m_rebuild_core = true;
		}
	}
	if (m_rebuild_core.exchange(false) && m_client) {
		core.reset();
		core.reset(createRenderingCore(g_settings->get("3d_mode"), m_device, m_client, m_hud));
	}
	core->draw(skycolor, show_hud, draw_wield_tool, draw_crosshair);
}

const VideoDriverInfo &RenderingEngine::getVideoDriverInfo(video::E_DRIVER_TYPE type)
{
	static const std::unordered_map<int, VideoDriverInfo> driver_info_map = {
		{(int)video::EDT_NULL,    {"null",    "NULL Driver"}},
		{(int)video::EDT_OPENGL,  {"opengl",  "OpenGL (legacy)"}},
		{(int)video::EDT_OPENGL3, {"opengl3", "OpenGL 3+"}},
		{(int)video::EDT_OGLES2,  {"ogles2",  "OpenGL ES 2"}},
	};
	return driver_info_map.at((int)type);
}

void RenderingEngine::showErrorMessageBox(const std::string &message)
{
	auto *device = s_singleton ? s_singleton->m_device : nullptr;
	::showErrorMessageBox(device, PROJECT_NAME_C, message.c_str());
}

float RenderingEngine::getDisplayDensity()
{
	// (VoxHack: retro mode's screen is its own, whatever the monitor: its
	// HUD and menus sized for it alone)
	extern bool nhv_retro;
	if (nhv_retro)
		return 1.0f;
	float user_factor = g_settings->getFloat("display_density_factor", 0.5f, 5.0f);
#ifndef __ANDROID__
	float dpi = get_raw_device()->getDisplayDensity();
	if (dpi == 0.0f)
		dpi = 96.0f;
	return std::max(dpi / 96.0f * user_factor, 0.5f);
#else // __ANDROID__
	return porting::getDisplayDensity() * user_factor;
#endif // __ANDROID__
}

void RenderingEngine::autosaveScreensizeAndCo(
		const core::dimension2d<u32> initial_screen_size,
		const bool initial_window_maximized)
{
	if (!g_settings->getBool("autosave_screensize"))
		return;

	// Note: If the screensize or similar hasn't changed (i.e. it's the same as
	// the setting was when minetest started, as given by the initial_* parameters),
	// we do not want to save the thing. This allows users to also manually change
	// the settings.

	// Don't save the fullscreen size, we want the windowed size.
	bool fullscreen = RenderingEngine::get_raw_device()->isFullscreen();
	// Screen size
	const core::dimension2d<u32> current_screen_size =
		RenderingEngine::get_video_driver()->getScreenSize();
	// Don't replace good value with (0, 0)
	if (!fullscreen &&
			current_screen_size != core::dimension2d<u32>(0, 0) &&
			current_screen_size != initial_screen_size) {
		g_settings->setU16("screen_w", current_screen_size.Width);
		g_settings->setU16("screen_h", current_screen_size.Height);
	}

	// Window maximized
	const bool is_window_maximized = RenderingEngine::get_raw_device()
			->isWindowMaximized();
	if (is_window_maximized != initial_window_maximized)
		g_settings->setBool("window_maximized", is_window_maximized);
}
