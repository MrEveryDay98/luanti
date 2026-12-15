// VoxHack: its own menus, drawn by RmlUi through Irrlicht's driver (see
// nhv_ui.h). The proof of concept: RmlUi in the engine, drawing a test
// panel (the setting nhv_ui_test) - its render interface (geometry,
// textures, clipping), its system interface, and its text in the engine's
// own fonts (the font bridge); screens sent by the server's Lua as trees of
// nodes (TOCLIENT_NHV_UI), patched by id, their clicks sent back
// (TOSERVER_NHV_UI_EVENT) - a host menu in the engine's menu stack while one
// takes the mouse and keys, so the cursor's freed and the game paused just
// as for a formspec.

#include "nhv_ui.h"
#include "client/client.h"
#include "client/fontengine.h"
#include "client/keycode.h"
#include "client/nhv_demo.h"
#include "client/renderingengine.h"
#include "client/texturesource.h"
#include "gui/mainmenumanager.h"
#include "gui/modalMenu.h"
#include "util/string.h"
#include "log.h"
#include "porting.h"
#include "settings.h"
#include "irrlicht_changes/CGUITTFont.h"
#include <IVideoDriver.h>
#include <IImage.h>
#include <ITexture.h>
#include <SMaterial.h>
#include <S3DVertex.h>
#include <RmlUi/Core.h>
#include <RmlUi/Core/FontEngineInterface.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/StringUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <cmath>
#include <cstring>
#include <json/json.h>
#include <map>
#include <sstream>
#include <memory>
#include <unordered_set>
#include <vector>

namespace nhv_ui
{

// ------------------------------------------------------------ rendering
// RmlUi's colours are premultiplied by their alpha; Irrlicht's 2D drawing
// blends straight alpha - so colours (and the textures RmlUi makes) are
// turned straight on the way in. Textures from files are straight already.
static video::SColor straight(const Rml::ColourbPremultiplied &c)
{
	if (c.alpha == 0)
		return video::SColor(0, 0, 0, 0);
	auto un = [&](Rml::byte v) {
		return (u32)std::min(255, (int)v * 255 / (int)c.alpha);
	};
	return video::SColor(c.alpha, un(c.red), un(c.green), un(c.blue));
}

// The fonts' glyph pages, as RmlUi textures: "[nhv_glyphs]<address>" - only
// pages the font bridge handed out (the set: emptied when the fonts are
// made again, their pages gone)
static const char *GLYPH_PAGE = "[nhv_glyphs]";
static std::unordered_set<video::ITexture *> s_glyph_pages;

static Rml::String glyph_page_name(video::ITexture *tex)
{
	char buf[32];
	snprintf(buf, sizeof(buf), "%llx", (unsigned long long)(uintptr_t)tex);
	return Rml::String(GLYPH_PAGE) + buf;
}

struct Geometry {
	std::vector<video::S3DVertex> vertices;
	std::vector<u32> indices;
	f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0; // (its bounds: what's out of sight, not drawn)
};

class RenderIrr : public Rml::RenderInterface
{
public:
	// (for a frame's drawing)
	void begin(video::IVideoDriver *driver, ITextureSource *tsrc)
	{
		m_driver = driver;
		m_tsrc = tsrc;
		m_scissor_on = false;
	}
	// (pictures are loaded whenever RmlUi lays out - opening a screen too)
	void setTextureSource(ITextureSource *tsrc) { m_tsrc = tsrc; }
	void end()
	{
		if (m_driver)
			m_driver->nhvSetScissor(nullptr);
	}

	Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
			Rml::Span<const int> indices) override
	{
		auto *g = new Geometry();
		g->vertices.reserve(vertices.size());
		for (const Rml::Vertex &v : vertices)
			g->vertices.emplace_back(v.position.x, v.position.y, 0.0f, 0.0f, 0.0f, 1.0f,
					straight(v.colour), v.tex_coord.x, v.tex_coord.y);
		g->indices.assign(indices.begin(), indices.end());
		if (!g->vertices.empty()) {
			g->x0 = g->x1 = g->vertices[0].Pos.X;
			g->y0 = g->y1 = g->vertices[0].Pos.Y;
			for (const video::S3DVertex &v : g->vertices) {
				g->x0 = std::min(g->x0, v.Pos.X);
				g->x1 = std::max(g->x1, v.Pos.X);
				g->y0 = std::min(g->y0, v.Pos.Y);
				g->y1 = std::max(g->y1, v.Pos.Y);
			}
		}
		// (Irrlicht's 2D drawing culls back faces - its own material, not
		// ours - and RmlUi winds either way: every triangle turned to face
		// the screen, clockwise as the screen's y runs down)
		for (size_t i = 0; i + 2 < g->indices.size(); i += 3) {
			const core::vector3df &a = g->vertices[g->indices[i]].Pos;
			const core::vector3df &b = g->vertices[g->indices[i + 1]].Pos;
			const core::vector3df &c = g->vertices[g->indices[i + 2]].Pos;
			const f32 cross = (b.X - a.X) * (c.Y - a.Y) - (b.Y - a.Y) * (c.X - a.X);
			if (cross < 0.0f)
				std::swap(g->indices[i + 1], g->indices[i + 2]);
		}
		return reinterpret_cast<Rml::CompiledGeometryHandle>(g);
	}

	void RenderGeometry(Rml::CompiledGeometryHandle handle, Rml::Vector2f translation,
			Rml::TextureHandle texture) override
	{
		auto *g = reinterpret_cast<Geometry *>(handle);
		if (!g || !m_driver || g->indices.empty())
			return;
		// (moved by whole pixels only: pixel art stays on the pixel grid)
		const f32 tx = std::round(translation.x), ty = std::round(translation.y);
		// (wholly out of sight - scrolled out of its box, off the screen: not
		// drawn; a long list's rows cost nothing there)
		const f32 x0 = g->x0 + tx, y0 = g->y0 + ty, x1 = g->x1 + tx, y1 = g->y1 + ty;
		if (m_scissor_on) {
			if (x1 <= m_scissor.Left() || y1 <= m_scissor.Top() ||
					x0 >= m_scissor.Left() + m_scissor.Width() || y0 >= m_scissor.Top() + m_scissor.Height())
				return;
		}
		const core::dimension2du screen = m_driver->getCurrentRenderTargetSize();
		if (x1 <= 0 || y1 <= 0 || x0 >= (f32)screen.Width || y0 >= (f32)screen.Height)
			return;
		m_scratch = g->vertices;
		for (video::S3DVertex &v : m_scratch) {
			v.Pos.X += tx;
			v.Pos.Y += ty;
		}
		video::ITexture *tex = reinterpret_cast<video::ITexture *>(texture);
		video::SMaterial mat = m_driver->getMaterial2D();
		mat.MaterialType = video::EMT_ONETEXTURE_BLEND;
		mat.MaterialTypeParam = video::pack_textureBlendFunc(video::EBF_SRC_ALPHA,
				video::EBF_ONE_MINUS_SRC_ALPHA, video::EMFN_MODULATE_1X,
				video::EAS_TEXTURE | video::EAS_VERTEX_COLOR);
		mat.setTexture(0, tex);
		// (nearest: pixel art, never smeared)
		mat.TextureLayers[0].MinFilter = video::ETMINF_NEAREST_MIPMAP_NEAREST;
		mat.TextureLayers[0].MagFilter = video::ETMAGF_NEAREST;
		m_driver->setMaterial(mat);
		// (set again for every draw: other drawing may have turned it off)
		if (m_scissor_on) {
			core::rect<s32> r(m_scissor.Left(), m_scissor.Top(),
					m_scissor.Left() + m_scissor.Width(), m_scissor.Top() + m_scissor.Height());
			m_driver->nhvSetScissor(&r);
		} else {
			m_driver->nhvSetScissor(nullptr);
		}
		m_driver->draw2DVertexPrimitiveList(m_scratch.data(), m_scratch.size(),
				g->indices.data(), g->indices.size() / 3,
				video::EVT_STANDARD, scene::EPT_TRIANGLES, video::EIT_32BIT);
	}

	void ReleaseGeometry(Rml::CompiledGeometryHandle handle) override
	{
		delete reinterpret_cast<Geometry *>(handle);
	}

	// A texture string, as everywhere in Luanti ("a.png^[opacity:200"...),
	// through the texture source - its texture is the source's to keep
	Rml::TextureHandle LoadTexture(Rml::Vector2i &dimensions, const Rml::String &source) override
	{
		const size_t prefix = strlen(GLYPH_PAGE);
		if (source.compare(0, prefix, GLYPH_PAGE) == 0) {
			auto *page = reinterpret_cast<video::ITexture *>(
					(uintptr_t)strtoull(source.c_str() + prefix, nullptr, 16));
			if (!s_glyph_pages.count(page))
				return 0;
			const core::dimension2du size = page->getSize();
			dimensions = Rml::Vector2i((int)size.Width, (int)size.Height);
			return reinterpret_cast<Rml::TextureHandle>(page);
		}
		if (!m_tsrc)
			return 0;
		video::ITexture *tex = m_tsrc->getTexture(source);
		if (!tex)
			return 0;
		const core::dimension2du size = tex->getOriginalSize();
		dimensions = Rml::Vector2i((int)size.Width, (int)size.Height);
		return reinterpret_cast<Rml::TextureHandle>(tex);
	}

	// One RmlUi makes (gradients, shadows, glyphs): RGBA, premultiplied
	Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
			Rml::Vector2i dims) override
	{
		video::IVideoDriver *driver = m_driver ? m_driver : RenderingEngine::get_video_driver();
		if (dims.x <= 0 || dims.y <= 0)
			return 0;
		std::vector<u32> px((size_t)dims.x * dims.y);
		for (size_t i = 0; i < px.size(); i++) {
			Rml::ColourbPremultiplied c(source[i * 4], source[i * 4 + 1],
					source[i * 4 + 2], source[i * 4 + 3]);
			px[i] = straight(c).color;
		}
		video::IImage *img = driver->createImageFromData(video::ECF_A8R8G8B8,
				core::dimension2du(dims.x, dims.y), px.data(), false, false);
		video::ITexture *tex = driver->addTexture(
				"nhv_ui_gen_" + std::to_string(m_generated_n++), img);
		img->drop();
		if (!tex)
			return 0;
		m_owned.insert(tex);
		return reinterpret_cast<Rml::TextureHandle>(tex);
	}

	void ReleaseTexture(Rml::TextureHandle handle) override
	{
		auto *tex = reinterpret_cast<video::ITexture *>(handle);
		if (m_owned.erase(tex))
			RenderingEngine::get_video_driver()->removeTexture(tex);
	}

	void EnableScissorRegion(bool enable) override
	{
		m_scissor_on = enable;
	}
	void SetScissorRegion(Rml::Rectanglei region) override
	{
		m_scissor = region;
	}

private:
	video::IVideoDriver *m_driver = nullptr;
	ITextureSource *m_tsrc = nullptr;
	std::vector<video::S3DVertex> m_scratch;
	std::unordered_set<video::ITexture *> m_owned;
	u32 m_generated_n = 0;

	bool m_scissor_on = false;
	Rml::Rectanglei m_scissor;
};

// -------------------------------------------------------------- system
class SystemIrr : public Rml::SystemInterface
{
public:
	double GetElapsedTime() override
	{
		return (porting::getTimeMs() - m_start_ms) / 1000.0;
	}
	// (texture strings are left as they are: no paths joined onto them)
	void JoinPath(Rml::String &translated, const Rml::String &, const Rml::String &path) override
	{
		translated = path;
	}
	bool LogMessage(Rml::Log::Type type, const Rml::String &message) override
	{
		switch (type) {
		case Rml::Log::LT_ERROR:
		case Rml::Log::LT_ASSERT:
			errorstream << "[nhv_ui] " << message << std::endl;
			break;
		case Rml::Log::LT_WARNING:
			warningstream << "[nhv_ui] " << message << std::endl;
			break;
		default:
			infostream << "[nhv_ui] " << message << std::endl;
			break;
		}
		return true;
	}

private:
	u64 m_start_ms = porting::getTimeMs();
};

// ---------------------------------------------------------------- fonts
// RmlUi's text in the engine's own fonts (through the font engine: the
// pixel font in the retro style, the fallback font for what a font hasn't -
// CJK...), at exact pixel sizes: each letter a quad cut from the font's own
// glyph page, on whole pixels. font-family: mono (the monospace font),
// small (the side bars' font); anything else, the regular font. (Bold and
// italic not yet: the pixel fonts have none - the engine's are Arimo's.)
class FontIrr : public Rml::FontEngineInterface
{
public:
	Rml::FontFaceHandle GetFontFaceHandle(const Rml::String &family, Rml::Style::FontStyle,
			Rml::Style::FontWeight, int size) override
	{
		FontMode mode = FM_Standard;
		if (family == "mono")
			mode = FM_Mono;
		else if (family == "small")
			mode = FM_NhvBar;
		size = std::max(1, size);
		for (size_t i = 0; i < m_faces.size(); i++) {
			if (m_faces[i].mode == mode && m_faces[i].size == size)
				return (Rml::FontFaceHandle)(i + 1);
		}
		Face f;
		f.mode = mode;
		f.size = size;
		m_faces.push_back(f);
		return (Rml::FontFaceHandle)m_faces.size();
	}

	const Rml::FontMetrics &GetFontMetrics(Rml::FontFaceHandle handle) override
	{
		return face(handle).metrics;
	}

	int GetStringWidth(Rml::FontFaceHandle handle, Rml::StringView string,
			const Rml::TextShapingContext &shaping, Rml::Character prior) override
	{
		gui::CGUITTFont *font = face(handle).font;
		if (!font)
			return 0;
		int width = 0;
		char32_t previous = (char32_t)prior;
		gui::CGUITTFont::NhvGlyph glyph;
		for (auto it = Rml::StringIteratorU8(string); it; ++it) {
			const char32_t c = (char32_t)*it;
			if (previous)
				width += font->nhvKerning(c, previous);
			font->nhvGetGlyph(c, glyph);
			width += glyph.advance + (int)shaping.letter_spacing;
			previous = c;
		}
		return std::max(width, 0);
	}

	int GenerateString(Rml::RenderManager &render_manager, Rml::FontFaceHandle handle,
			Rml::FontEffectsHandle, Rml::StringView string, Rml::Vector2f position,
			Rml::ColourbPremultiplied colour, float, const Rml::TextShapingContext &shaping,
			Rml::TexturedMeshList &mesh_list) override
	{
		gui::CGUITTFont *font = face(handle).font;
		if (!font)
			return 0;
		const int x0 = (int)std::round(position.x);
		const int baseline = (int)std::round(position.y);
		int x = x0;
		char32_t previous = 0;
		const size_t first = mesh_list.size();
		std::vector<video::ITexture *> pages; // (a mesh for each page used)
		gui::CGUITTFont::NhvGlyph glyph;
		for (auto it = Rml::StringIteratorU8(string); it; ++it) {
			const char32_t c = (char32_t)*it;
			if (previous)
				x += font->nhvKerning(c, previous);
			if (font->nhvGetGlyph(c, glyph)) {
				size_t m = 0;
				while (m < pages.size() && pages[m] != glyph.texture)
					m++;
				if (m == pages.size()) {
					pages.push_back(glyph.texture);
					s_glyph_pages.insert(glyph.texture);
					mesh_list.emplace_back();
					mesh_list.back().texture =
							render_manager.LoadTexture(glyph_page_name(glyph.texture));
				}
				const core::dimension2du ts = glyph.texture->getSize();
				const core::recti &src = glyph.source;
				Rml::MeshUtilities::GenerateQuad(mesh_list[first + m].mesh,
						Rml::Vector2f((float)(x + glyph.offset.X), (float)(baseline + glyph.offset.Y)),
						Rml::Vector2f((float)src.getWidth(), (float)src.getHeight()), colour,
						Rml::Vector2f((float)src.UpperLeftCorner.X / ts.Width,
								(float)src.UpperLeftCorner.Y / ts.Height),
						Rml::Vector2f((float)src.LowerRightCorner.X / ts.Width,
								(float)src.LowerRightCorner.Y / ts.Height));
			}
			x += glyph.advance + (int)shaping.letter_spacing;
			previous = c;
		}
		font->nhvUploadGlyphs();
		return x - x0;
	}

	// (the text made again when the fonts are)
	int GetVersion(Rml::FontFaceHandle) override
	{
		return (int)g_fontengine->nhvGeneration();
	}

private:
	struct Face {
		FontMode mode = FM_Standard;
		int size = 1;
		u32 generation = ~0u;
		gui::CGUITTFont *font = nullptr;
		Rml::FontMetrics metrics = {};
	};
	std::vector<Face> m_faces;

	Face &face(Rml::FontFaceHandle handle)
	{
		Face &f = m_faces.at((size_t)handle - 1);
		const u32 generation = g_fontengine->nhvGeneration();
		if (f.generation != generation) {
			f.generation = generation;
			FontSpec spec(f.size, f.mode, false, false);
			spec.nhv_exact_px = true;
			f.font = dynamic_cast<gui::CGUITTFont *>(g_fontengine->getFont(spec));
			f.metrics = {};
			f.metrics.size = f.size;
			if (f.font) {
				f.metrics.ascent = (float)f.font->nhvAscender();
				f.metrics.descent = (float)f.font->nhvDescender();
				f.metrics.line_spacing = (float)f.font->nhvLineHeight();
				gui::CGUITTFont::NhvGlyph glyph;
				f.metrics.x_height = f.font->nhvGetGlyph(U'x', glyph) ?
						(float)glyph.source.getHeight() : f.metrics.ascent / 2;
				f.metrics.underline_thickness = (float)std::max(1, f.size / 14);
				f.metrics.underline_position = std::max(1.0f, f.metrics.descent / 2);
				f.metrics.has_ellipsis = f.font->nhvGetGlyph(U'\u2026', glyph);
			}
		}
		return f;
	}
};

// --------------------------------------------------------------- state
static RenderIrr s_render;
static SystemIrr s_system;
static FontIrr s_fonts;
static u32 s_font_generation = 0;
static bool s_started = false;
static Rml::Context *s_context = nullptr;
static Rml::ElementDocument *s_test_doc = nullptr;
static u32 s_frames = 0;

// The test panel (nhv_ui_test): the game's retro frame and button, 9-sliced;
// see-through colour; a border; and a box clipping what spills out of it
// (a child in the flow: RmlUi doesn't clip absolutely placed ones). Beside
// it, text: the regular font at 1x, 2x and 3x its pixel size; the fallback
// font; the small font; wrapping; colours; a button's centred label. (RmlUi
// has no default style: div and p are inline until made blocks.)
static const char *TEST_RML = R"RML(
<rml>
<head>
<style>
@spritesheet nhv {
	src: nhv_ui_panel.png;
	panel-outer: 0px 0px 16px 16px;
	panel-inner: 4px 4px 8px 8px;
}
@spritesheet nhvbutton {
	src: nhv_ui_button.png;
	button-outer: 0px 0px 8px 8px;
	button-inner: 2px 2px 4px 4px;
}
body { width: 100%; height: 100%; font-family: voxhack; font-size: 14px; color: #FFFFFF; }
div, p { display: block; }
#text {
	position: absolute; left: 300px; top: 40px; width: 860px; padding: 12px;
	decorator: ninepatch(panel-outer, panel-inner);
}
p { margin-bottom: 6px; }
.x2 { font-size: 28px; }
.x3 { font-size: 42px; }
.small { font-family: small; font-size: 8px; }
.yellow { color: #FFFF55; }
.faint { color: #FF555580; }
#wrap { width: 280px; background-color: #00000080; }
.btn {
	width: 160px; padding: 5px 0px; text-align: center;
	decorator: ninepatch(button-outer, button-inner);
}
#panel {
	position: absolute; left: 40px; top: 40px; width: 240px; height: 160px;
	decorator: ninepatch(panel-outer, panel-inner);
}
#button {
	position: absolute; left: 16px; top: 16px; width: 96px; height: 24px;
	decorator: ninepatch(button-outer, button-inner);
}
#glass {
	position: absolute; left: 128px; top: 16px; width: 96px; height: 56px;
	background-color: #FF000080; border: 2px #FFFF55;
}
#clip {
	position: absolute; left: 16px; top: 88px; width: 208px; height: 56px;
	overflow: hidden; background-color: #000000;
}
#spill {
	display: block; margin-left: -20px; margin-top: 20px; width: 260px; height: 80px;
	background-color: #55FFFF;
}
</style>
</head>
<body>
<div id="panel">
	<div id="button"/>
	<div id="glass"/>
	<div id="clip"><div id="spill"/></div>
</div>
<div id="text">
	<p>The quick brown fox jumps over the lazy dog. 0123456789 ()[]{}!?</p>
	<p class="x2">You hear the footsteps of a guard on patrol.</p>
	<p class="x3">Welcome to VoxHack!</p>
	<p>The fallback font: 日本語 한국어 Ελληνικά Русский</p>
	<p class="small">The side bars' small font: HP 12(12) Pw 5(5) AC 7 Dlvl 1 $0</p>
	<p id="wrap">A long line that wraps inside a narrow box, to check word wrapping with the engine's own font metrics.</p>
	<p><span class="yellow">Coloured</span> and <span class="faint">see-through</span> words in one line.</p>
	<div class="btn">Button</div>
</div>
</body>
</rml>
)RML";

// ------------------------------------------------------------- screens
// One RmlUi document each, named by the server; the latest revision (every
// open and patch: events carry it, and the server drops stale ones); keys
// that click a button (a character -> the button's id).
struct Screen {
	Rml::ElementDocument *doc = nullptr;
	s64 rev = 0;
	bool capture = false;
	u64 order = 0; // (opened when: the newest capturing one gets the keys)
	std::map<std::string, std::string> keys;
	bool pause = false; // (the game paused under it, as by the pause menu)
	bool dismiss_local = false; // (a click beside its panel closes it)
	bool pass_keys = false; // (a key it has no use for goes to the server)
	// (keys closing it: a key setting's name - "keymap_nhv_wiki", whatever
	// it's bound to - or a key's, "KEY_F2")
	std::vector<std::string> close_keys;
};
static std::map<std::string, Screen> s_screens;
static u64 s_opened_n = 0;
static Rml::SharedPtr<Rml::StyleSheetContainer> s_sheet;
static float s_scale = 1.0f; // (the theme's: the text size)
static bool s_smooth = false; // (the theme's: not pixel art)
static Client *s_client = nullptr;

static const std::string *screen_of(Rml::ElementDocument *doc)
{
	for (const auto &it : s_screens) {
		if (it.second.doc == doc)
			return &it.first;
	}
	return nullptr;
}

// a control's value, as text: a text field's text, a slider's number, a
// choice's place in its list (from 1), a toggle's "true" or "false", tabs'
// tab (from 1), a key's setting value ("SYSTEM_SCANCODE_59"); "" if it isn't
// a control with a value
static std::string value_of(Rml::Element *el)
{
	const std::string type = el->GetAttribute<Rml::String>("data-type", "");
	if (type == "textinput" || type == "slider")
		return static_cast<Rml::ElementFormControl *>(el)->GetValue();
	if (type == "choice")
		return std::to_string(static_cast<Rml::ElementFormControlSelect *>(el)->GetSelection() + 1);
	if (type == "toggle")
		return el->IsClassSet("checked") ? "true" : "false";
	if (type == "tabs")
		return el->GetAttribute<Rml::String>("data-selected", "1");
	if (type == "keycapture")
		return el->GetAttribute<Rml::String>("data-key", "");
	return "";
}

// (sent with everything done: as a formspec's fields and dropdowns are -
// not toggles or tabs, which (as its checkboxes and tabs) say when changed)
static bool has_value(Rml::Element *el)
{
	const std::string type = el->GetAttribute<Rml::String>("data-type", "");
	return type == "textinput" || type == "slider" || type == "choice" || type == "keycapture";
}

static void collect_values(Rml::Element *el, Json::Value &out)
{
	if (has_value(el) && !el->GetId().empty())
		out[el->GetId()] = value_of(el);
	for (int i = 0; i < el->GetNumChildren(); i++)
		collect_values(el->GetChild(i), out);
}

// (true while the server's operations are applied: what they change - a
// text set, a choice made - isn't sent back as if done by the player)
static bool s_applying = false;

static void send_event(const std::string &screen, const char *type, const std::string &id = "",
		const char *value = nullptr, const Json::Value *extra = nullptr)
{
	auto it = s_screens.find(screen);
	if (!s_client || it == s_screens.end() || s_applying)
		return;
	Json::Value ev;
	ev["v"] = 1;
	ev["screen"] = screen;
	ev["rev"] = (Json::Int64)it->second.rev;
	ev["type"] = type;
	if (!id.empty())
		ev["id"] = id;
	if (value)
		ev["value"] = value;
	if (extra) {
		for (const std::string &k : extra->getMemberNames())
			ev[k] = (*extra)[k];
	}
	// (every control's value with it, as a formspec's fields are)
	Json::Value values(Json::objectValue);
	if (it->second.doc)
		collect_values(it->second.doc, values);
	ev["values"] = values;
	Json::StreamWriterBuilder writer;
	writer["indentation"] = "";
	s_client->sendNhvUiEvent(Json::writeString(writer, ev));
}

// What a control does, clicked or its key pressed: a toggle flips at once
// (its class "checked") and says so - a change, "true" or "false"; a button
// or a link, a click.
// tabs: one of its pages shown (from 1), its button marked
static void select_tab(Rml::Element *tabs, int index)
{
	if (tabs->GetNumChildren() < 2)
		return;
	Rml::Element *bar = tabs->GetChild(0), *pages = tabs->GetChild(1);
	const int n = pages->GetNumChildren();
	if (n == 0)
		return;
	index = std::max(1, std::min(n, index));
	tabs->SetAttribute("data-selected", std::to_string(index));
	for (int i = 0; i < n; i++) {
		pages->GetChild(i)->SetClass("hidden", i + 1 != index);
		if (i < bar->GetNumChildren())
			bar->GetChild(i)->SetClass("selected", i + 1 == index);
	}
}

static Rml::Element *tabs_of(Rml::Element *el)
{
	while (el && el->GetAttribute<Rml::String>("data-type", "") != "tabs")
		el = el->GetParentNode();
	return el;
}

// (the key capture waiting for a key, if any)
static Rml::Element *s_listening = nullptr;

static void stop_listening()
{
	if (s_listening)
		s_listening->SetClass("listening", false);
	s_listening = nullptr;
}

static void activate(const std::string &screen, Rml::Element *el)
{
	if (el->IsClassSet("disabled"))
		return;
	if (el->HasAttribute("data-toggle")) {
		const bool on = !el->IsClassSet("checked");
		el->SetClass("checked", on);
		send_event(screen, "change", el->GetId(), on ? "true" : "false");
	} else if (el->HasAttribute("data-tab")) {
		// (switched here at once - then said)
		if (Rml::Element *tabs = tabs_of(el)) {
			select_tab(tabs, el->GetAttribute<int>("data-tab", 1));
			const std::string v = value_of(tabs);
			send_event(screen, "change", tabs->GetId(), v.c_str());
		}
	} else if (el->HasAttribute("data-keycapture")) {
		// (the next key pressed is its new key; again, or Esc, and it isn't)
		const bool was = s_listening == el;
		stop_listening();
		if (!was) {
			s_listening = el;
			el->SetClass("listening", true);
		}
	} else {
		send_event(screen, "click", el->GetId());
	}
}

static bool is_control(Rml::Element *el)
{
	return el->HasAttribute("data-click") || el->HasAttribute("data-toggle") ||
			el->HasAttribute("data-tab") || el->HasAttribute("data-keycapture");
}

// a click on a control (or in it)
class ClickListener : public Rml::EventListener
{
public:
	void ProcessEvent(Rml::Event &event) override
	{
		Rml::Element *target = event.GetTargetElement();
		Rml::Element *el = target;
		while (el && !is_control(el))
			el = el->GetParentNode();
		if (!el) {
			// (beside everything on it - its page itself: a screen closed by
			// that, if it's one that is)
			Rml::ElementDocument *doc = target ? target->GetOwnerDocument() : nullptr;
			const std::string *screen = doc ? screen_of(doc) : nullptr;
			if (screen && target == doc && s_screens[*screen].dismiss_local)
				send_event(*screen, "close_request");
			return;
		}
		if (const std::string *screen = screen_of(el->GetOwnerDocument()))
			activate(*screen, el);
	}
};
static ClickListener s_clicks;

// a slider moved, a choice made, a text field typed in (one that says so:
// live - the rest go with what's done next): a change
class ChangeListener : public Rml::EventListener
{
public:
	void ProcessEvent(Rml::Event &event) override
	{
		Rml::Element *el = event.GetTargetElement();
		if (!el || s_applying)
			return;
		const std::string type = el->GetAttribute<Rml::String>("data-type", "");
		if (type != "slider" && type != "choice" && !(type == "textinput" && el->HasAttribute("data-live")))
			return;
		if (const std::string *screen = screen_of(el->GetOwnerDocument())) {
			const std::string v = value_of(el);
			send_event(*screen, "change", el->GetId(), v.c_str());
		}
	}
};
static ChangeListener s_changes;

// Node trees: plain tables from Lua, made into elements. Text is only ever
// text (a text node - never markup); classes, letters and digits only
// (looks come from the stylesheet, the game's ui/*.rcss).
static const std::unordered_set<std::string> NODE_TYPES = {
	"panel", "row", "column", "stack", "scroll", "list", "grid", "label", "span", "link", "image",
	"button", "toggle", "bar", "spacer", "textinput", "slider", "choice", "tabs", "keycapture",
};

// a colour, "#rgb" ... "#rrggbbaa" only
static bool safe_colour(const Json::Value &v)
{
	if (!v.isString())
		return false;
	const std::string s = v.asString();
	if (s.size() < 4 || s.size() > 9 || s[0] != '#')
		return false;
	for (size_t i = 1; i < s.size(); i++) {
		if (!isxdigit((unsigned char)s[i]))
			return false;
	}
	return true;
}

// a bar's fill (value 0 ... 1)
static void set_bar(Rml::Element *bar, double value)
{
	Rml::Element *fill = bar->GetNumChildren() > 0 ? bar->GetChild(0) : nullptr;
	if (fill) {
		const double v = std::max(0.0, std::min(1.0, value));
		fill->SetProperty("width", std::to_string(v * 100.0) + "%");
	}
}

// what a node can say about itself, on opening or patched
static void set_looks(Rml::Element *el, const Json::Value &n)
{
	if (safe_colour(n["color"]))
		el->SetProperty("color", n["color"].asString());
	if (n["width"].isNumeric())
		el->SetProperty("width", std::to_string(n["width"].asDouble()) + "dp");
	if (n["height"].isNumeric())
		el->SetProperty("height", std::to_string(n["height"].asDouble()) + "dp");
	// (a place - for something the stylesheet positions: a HUD panel placed
	// by the layout round it)
	if (n["left"].isNumeric())
		el->SetProperty("left", std::to_string(n["left"].asDouble()) + "dp");
	if (n["top"].isNumeric())
		el->SetProperty("top", std::to_string(n["top"].asDouble()) + "dp");
	if (n["checked"].isBool())
		el->SetClass("checked", n["checked"].asBool());
	if (n["value"].isNumeric() && el->GetAttribute<Rml::String>("data-type", "") == "bar")
		set_bar(el, n["value"].asDouble());
}

static std::string num_text(const Json::Value &v)
{
	std::ostringstream os;
	os << v.asDouble();
	return os.str();
}

// a choice's list: its entries' text (only ever text)
static void set_options(Rml::ElementDocument *doc, Rml::Element *el, const Json::Value &options)
{
	auto *select = static_cast<Rml::ElementFormControlSelect *>(el);
	select->RemoveAll();
	int i = 0;
	for (const Json::Value &o : options) {
		Rml::ElementPtr opt = doc->CreateElement("option");
		opt->SetAttribute("value", std::to_string(++i));
		opt->AppendChild(doc->CreateTextNode(o.asString()));
		select->Add(std::move(opt));
	}
}

// a control's value and what goes with it (after its children are made):
// value (a text field's text, a slider's number, a choice's or tabs' place
// from 1), options (a choice's list), key (a key capture's), disabled
static void set_value(Rml::ElementDocument *doc, Rml::Element *el, const Json::Value &n)
{
	const std::string type = el->GetAttribute<Rml::String>("data-type", "");
	const Json::Value &v = n["value"];
	if (type == "textinput" && v.isString())
		static_cast<Rml::ElementFormControl *>(el)->SetValue(v.asString());
	else if (type == "slider" && v.isNumeric())
		static_cast<Rml::ElementFormControl *>(el)->SetValue(num_text(v));
	else if (type == "choice") {
		if (n["options"].isArray())
			set_options(doc, el, n["options"]);
		if (v.isNumeric())
			static_cast<Rml::ElementFormControlSelect *>(el)->SetSelection(v.asInt() - 1);
	} else if (type == "tabs" && v.isNumeric()) {
		select_tab(el, v.asInt());
	}
	if (type == "keycapture" && n["key"].isString())
		el->SetAttribute("data-key", n["key"].asString());
	if (n["disabled"].isBool()) {
		const bool off = n["disabled"].asBool();
		el->SetClass("disabled", off);
		if (type == "textinput" || type == "slider" || type == "choice")
			static_cast<Rml::ElementFormControl *>(el)->SetDisabled(off);
	}
}

// a grid's cells: columns across (its children's widths)
static void lay_grid(Rml::Element *el)
{
	const int cols = std::max(1, el->GetAttribute<int>("data-columns", 1));
	const std::string w = std::to_string(100.0 / cols) + "%";
	for (int i = 0; i < el->GetNumChildren(); i++)
		el->GetChild(i)->SetProperty("width", w);
}

static std::string safe_classes(const Json::Value &v)
{
	if (!v.isString())
		return "";
	std::string s = v.asString();
	for (char c : s) {
		if (!(isalnum((unsigned char)c) || c == '-' || c == '_' || c == ' '))
			return "";
	}
	return s;
}

static void set_text(Rml::ElementDocument *doc, Rml::Element *el, const std::string &text)
{
	// (a bar's text is its second child, over its fill)
	if (el->GetAttribute<Rml::String>("data-type", "") == "bar") {
		if (el->GetNumChildren() > 1)
			set_text(doc, el->GetChild(1), text);
		return;
	}
	while (el->GetNumChildren() > 0)
		el->RemoveChild(el->GetFirstChild());
	el->AppendChild(doc->CreateTextNode(text));
}

// A long list's rows: the first ROWS_AT_ONCE made with it, the rest
// ROWS_A_FRAME a frame after (a 100-item menu opens at once; what's below
// its fold comes in before it's scrolled to) - made at once all the same
// if they're needed (a key, a patch, for one of them).
static const Json::ArrayIndex ROWS_AT_ONCE = 32, ROWS_A_FRAME = 32;
struct Pending {
	Rml::ObserverPtr<Rml::Element> parent; // (gone with it: forgotten)
	Json::Value children;
	Json::ArrayIndex next = 0;
	int depth = 0;
};
static std::vector<Pending> s_pending;

static Rml::ElementPtr build(Rml::ElementDocument *doc, const Json::Value &n, int depth = 0);
static void lay_grid(Rml::Element *el);

// children, the first of them now (all: no limit) - the rest later
static void add_children(Rml::ElementDocument *doc, Rml::Element *el, const Json::Value &children,
		int depth, Json::ArrayIndex limit)
{
	const Json::ArrayIndex n = children.size();
	const Json::ArrayIndex now = std::min(n, limit);
	for (Json::ArrayIndex i = 0; i < now; i++) {
		if (Rml::ElementPtr c = build(doc, children[i], depth))
			el->AppendChild(std::move(c));
	}
	if (now < n) {
		Pending p;
		p.parent = el->GetObserverPtr();
		p.children = children;
		p.next = now;
		p.depth = depth;
		s_pending.push_back(std::move(p));
	}
}

// the rows still to make: up to so many of each list's (0: all), in a
// document (null: any)
static bool pending_in(Rml::ElementDocument *only)
{
	for (const Pending &p : s_pending) {
		Rml::Element *el = p.parent.get();
		if (el && (!only || el->GetOwnerDocument() == only))
			return true;
	}
	return false;
}

static void make_pending(Json::ArrayIndex rows, Rml::ElementDocument *only = nullptr)
{
	do {
		// (taken out while they're made: making rows may add lists of
		// their own - kept after these, in order)
		std::vector<Pending> work, keep;
		work.swap(s_pending);
		for (Pending &p : work) {
			Rml::Element *el = p.parent.get();
			if (!el)
				continue;
			if (only && el->GetOwnerDocument() != only) {
				keep.push_back(std::move(p));
				continue;
			}
			Rml::ElementDocument *doc = el->GetOwnerDocument();
			const Json::ArrayIndex end = rows ? std::min(p.children.size(), p.next + rows) : p.children.size();
			for (; p.next < end; p.next++) {
				if (Rml::ElementPtr c = build(doc, p.children[p.next], p.depth))
					el->AppendChild(std::move(c));
			}
			if (el->GetAttribute<Rml::String>("data-type", "") == "grid")
				lay_grid(el);
			if (p.next < p.children.size())
				keep.push_back(std::move(p));
		}
		for (Pending &p : s_pending)
			keep.push_back(std::move(p));
		s_pending.swap(keep);
	} while (rows == 0 && pending_in(only)); // (all: theirs too)
}

// an element by id, made first if it's one still to come
static Rml::Element *find(Rml::ElementDocument *doc, const std::string &id)
{
	Rml::Element *el = doc->GetElementById(id);
	if (!el && !s_pending.empty()) {
		make_pending(0, doc);
		el = doc->GetElementById(id);
	}
	return el;
}

static Rml::ElementPtr build(Rml::ElementDocument *doc, const Json::Value &n, int depth)
{
	if (!n.isObject() || depth > 64)
		return nullptr;
	const std::string type = n.get("type", "panel").asString();
	if (!NODE_TYPES.count(type)) {
		warningstream << "[nhv_ui] unknown node type: " << type << std::endl;
		return nullptr;
	}
	const char *tag = type == "image" ? "img" : (type == "span" || type == "link") ? "span" :
			(type == "textinput" || type == "slider") ? "input" : type == "choice" ? "select" : "div";
	Rml::ElementPtr el = doc->CreateElement(tag);
	el->SetAttribute("data-type", type);
	if (type == "textinput") {
		el->SetAttribute("type", "text");
		if (n["max_length"].isNumeric())
			el->SetAttribute("maxlength", n["max_length"].asInt());
		if (n["live"].asBool())
			el->SetAttribute("data-live", "1");
	} else if (type == "slider") {
		el->SetAttribute("type", "range");
		el->SetAttribute("min", n["min"].isNumeric() ? num_text(n["min"]) : "0");
		el->SetAttribute("max", n["max"].isNumeric() ? num_text(n["max"]) : "100");
		el->SetAttribute("step", n["step"].isNumeric() ? num_text(n["step"]) : "1");
	} else if (type == "keycapture") {
		el->SetAttribute("data-keycapture", "1");
	} else if (type == "grid") {
		el->SetAttribute("data-columns", n["columns"].isNumeric() ? n["columns"].asInt() : 2);
	}
	const std::string classes = safe_classes(n["class"]);
	el->SetClassNames(classes.empty() ? type : type + " " + classes);
	if (n["id"].isString())
		el->SetId(n["id"].asString());
	if (type == "image" && n["texture"].isString())
		el->SetAttribute("src", n["texture"].asString());
	if (type == "button" || type == "link")
		el->SetAttribute("data-click", "1");
	if (type == "toggle")
		el->SetAttribute("data-toggle", "1");
	if (type == "bar") {
		Rml::ElementPtr fill = doc->CreateElement("div");
		fill->SetClassNames("bar-fill");
		el->AppendChild(std::move(fill));
		Rml::ElementPtr text = doc->CreateElement("div");
		text->SetClassNames("bar-text");
		el->AppendChild(std::move(text));
	}
	set_looks(el.get(), n);
	if (n["text"].isString() && type != "textinput" && type != "slider" && type != "choice")
		set_text(doc, el.get(), n["text"].asString());
	if (type == "tabs") {
		// tabs: {type = "tab", title = ..., children = {...}} each - a bar of
		// their buttons, and their pages (one shown)
		Rml::ElementPtr bar = doc->CreateElement("div");
		bar->SetClassNames("tab-bar");
		Rml::ElementPtr pages = doc->CreateElement("div");
		pages->SetClassNames("tab-pages");
		int i = 0;
		if (n["children"].isArray()) {
			for (const Json::Value &tab : n["children"]) {
				if (!tab.isObject())
					continue;
				Rml::ElementPtr button = doc->CreateElement("div");
				button->SetClassNames("tab-button");
				button->SetAttribute("data-tab", ++i);
				button->AppendChild(doc->CreateTextNode(tab["title"].asString()));
				if (tab["id"].isString())
					button->SetId(tab["id"].asString());
				bar->AppendChild(std::move(button));
				Rml::ElementPtr page = doc->CreateElement("div");
				page->SetClassNames("tab-page");
				if (tab["children"].isArray()) {
					for (const Json::Value &child : tab["children"]) {
						if (Rml::ElementPtr c = build(doc, child, depth + 2))
							page->AppendChild(std::move(c));
					}
				}
				pages->AppendChild(std::move(page));
			}
		}
		el->AppendChild(std::move(bar));
		el->AppendChild(std::move(pages));
		select_tab(el.get(), 1);
	} else if (n["children"].isArray()) {
		add_children(doc, el.get(), n["children"], depth + 1, ROWS_AT_ONCE);
	}
	if (type == "grid")
		lay_grid(el.get());
	set_value(doc, el.get(), n);
	return el;
}

static void update_host();

// screens fading out: gone from s_screens (nothing done on them counts any
// more), closed when the fade's over
struct Fading {
	Rml::ElementDocument *doc;
	u64 until_ms;
};
static std::vector<Fading> s_fading;

// (nhv_ui_profile: frames measured, their time, the longest; a screen
// just opened, its first frame to report)
static u32 s_profile_frames = 0;
static u64 s_profile_us = 0, s_profile_max = 0;
static std::string s_profile_opened;

// (measuring it - nhv_ui_profile: each frame's cost, a screen's opening)
static bool profiling()
{
	return g_settings->getBool("nhv_ui_profile");
}

static size_t count_elements(Rml::Element *el)
{
	size_t n = 1;
	for (int i = 0; i < el->GetNumChildren(); i++)
		n += count_elements(el->GetChild(i));
	return n;
}

static void close_screen(const std::string &name, double fade_out = 0)
{
	auto it = s_screens.find(name);
	if (it == s_screens.end())
		return;
	Rml::ElementDocument *doc = it->second.doc;
	s_screens.erase(it);
	if (!doc)
		return;
	if (s_listening && s_listening->GetOwnerDocument() == doc)
		s_listening = nullptr;
	if (fade_out > 0) {
		doc->Animate("opacity", Rml::Property(0.0f, Rml::Unit::NUMBER), (float)fade_out);
		s_fading.push_back({doc, porting::getTimeMs() + (u64)(fade_out * 1000)});
	} else {
		doc->Close();
	}
}

static void op_open(const Json::Value &op)
{
	const std::string name = op["screen"].asString();
	if (name.empty())
		return;
	const u64 t0 = porting::getTimeUs();
	close_screen(name);
	Rml::ElementDocument *doc = s_context->LoadDocumentFromMemory(
			"<rml><head></head><body></body></rml>", "nhv_screen");
	if (!doc)
		return;
	if (s_sheet)
		doc->SetStyleSheetContainer(s_sheet);
	const std::string layer = safe_classes(op["layer"]);
	doc->SetClassNames("layer-" + (layer.empty() ? std::string("modal") : layer));
	if (Rml::ElementPtr tree = build(doc, op["tree"]))
		doc->AppendChild(std::move(tree));
	doc->AddEventListener(Rml::EventId::Click, &s_clicks);
	doc->AddEventListener(Rml::EventId::Change, &s_changes);

	Screen &s = s_screens[name];
	s.doc = doc;
	s.rev = op["rev"].asInt64();
	s.capture = op.get("capture", true).asBool();
	s.order = ++s_opened_n;
	if (op["keys"].isObject()) {
		for (const std::string &key : op["keys"].getMemberNames())
			s.keys[key] = op["keys"][key].asString();
	}
	s.pause = op["pause"].asBool();
	s.dismiss_local = op["dismiss"].asString() == "local";
	s.pass_keys = op["pass_keys"].asBool();
	if (op["close_keys"].isArray()) {
		for (const Json::Value &k : op["close_keys"])
			s.close_keys.push_back(k.asString());
	}
	doc->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
	// (a panel - part of the HUD - behind the rest)
	if (layer == "panel")
		doc->PushToBack();
	if (op["fade_in"].isNumeric() && op["fade_in"].asDouble() > 0) {
		const Rml::Property clear(0.0f, Rml::Unit::NUMBER);
		doc->Animate("opacity", Rml::Property(1.0f, Rml::Unit::NUMBER),
				(float)op["fade_in"].asDouble(), Rml::Tween{}, 1, true, 0.0f, &clear);
	}
	if (profiling()) {
		// (laid out now, to count that in: drawn at the next frame)
		s_context->Update();
		const u64 t1 = porting::getTimeUs();
		actionstream << "[nhv_ui] opened " << name << ": " << count_elements(doc)
				<< " elements, built and laid out in " << (t1 - t0) / 1000.0 << " ms" << std::endl;
		s_profile_opened = name;
	}
}

// a node changed: its text, classes, picture, or children (all made again)
static void op_patch(const Json::Value &op)
{
	auto it = s_screens.find(op["screen"].asString());
	if (it == s_screens.end())
		return;
	Screen &s = it->second;
	s.rev = op["rev"].asInt64();
	Rml::Element *el = find(s.doc, op["id"].asString());
	if (!el)
		return;
	if (op["text"].isString())
		set_text(s.doc, el, op["text"].asString());
	if (op.isMember("class")) {
		const std::string type = el->GetAttribute<Rml::String>("data-type", "panel");
		const std::string classes = safe_classes(op["class"]);
		el->SetClassNames(classes.empty() ? type : type + " " + classes);
	}
	if (op["texture"].isString())
		el->SetAttribute("src", op["texture"].asString());
	set_looks(el, op);
	const std::string type = el->GetAttribute<Rml::String>("data-type", "");
	if (op["children"].isArray() && type != "tabs") {
		// (what was still to come of its old children: not any more)
		for (Pending &p : s_pending) {
			if (p.parent.get() == el)
				p.parent = Rml::ObserverPtr<Rml::Element>();
		}
		while (el->GetNumChildren() > 0)
			el->RemoveChild(el->GetFirstChild());
		add_children(s.doc, el, op["children"], 1, ROWS_AT_ONCE);
		if (type == "grid")
			lay_grid(el);
	}
	set_value(s.doc, el, op);
}

// the stylesheet (the game's ui/*.rcss, sent whole), for every screen; the
// scale (the text size: what a dp is, in pixels - whole ones, pixel art)
// - or, smooth, any, grown with the menus' size and the display's density as
// the engine's own menus are
static void update_scale()
{
	float dp = std::max(1.0f, std::round(s_scale));
	if (s_smooth)
		dp = rangelim(s_scale * g_settings->getFloat("gui_scaling") *
				RenderingEngine::getDisplayDensity(), 0.5f, 8.0f);
	s_context->SetDensityIndependentPixelRatio(dp); // (nothing, if it's that now)
}

static void op_theme(const Json::Value &op)
{
	if (op["scale"].isNumeric())
		s_scale = (float)op["scale"].asDouble();
	s_smooth = op["smooth"].asBool();
	update_scale();
	s_sheet = Rml::Factory::InstanceStyleSheetString(op["rcss"].asString());
	// (the screens open now: one each - RmlUi tells only the first document
	// to take a sheet that it's new, the rest would keep their old looks)
	for (auto &it : s_screens) {
		if (auto sheet = Rml::Factory::InstanceStyleSheetString(op["rcss"].asString()))
			it.second.doc->SetStyleSheetContainer(sheet);
	}
}

// ---------------------------------------------------------- host menu
// In the engine's menu stack while a screen takes the mouse and keys: the
// cursor freed, the game paused, input routed here - mouse to RmlUi; Esc a
// close asked for; a screen's keys work its controls (a character, or
// "Enter" - after the control with the focus, if any). (Draws nothing
// itself: drawn with the HUD.)
static bool press_key(const std::string &name, Screen &s, const std::string &key)
{
	auto it = s.keys.find(key);
	if (it == s.keys.end())
		return false;
	if (Rml::Element *el = find(s.doc, it->second))
		activate(name, el);
	else
		send_event(name, "click", it->second);
	return true;
}

// the text field with the focus in a screen, if any
static Rml::Element *text_focus(Screen &s)
{
	Rml::Element *focus = s_context ? s_context->GetFocusElement() : nullptr;
	if (focus && focus->GetOwnerDocument() == s.doc &&
			focus->GetAttribute<Rml::String>("data-type", "") == "textinput")
		return focus;
	return nullptr;
}

// a key one of a screen's closing keys
static bool closes(const Screen &s, const KeyPress &kp)
{
	for (const std::string &k : s.close_keys) {
		if (k.compare(0, 7, "keymap_") == 0 ? keySettingHasMatch(k, kp) : KeyPress(k) == kp)
			return true;
	}
	return false;
}

// (a key's own, editing a text field: RmlUi's)
static Rml::Input::KeyIdentifier rml_key(EKEY_CODE key)
{
	switch (key) {
	case KEY_BACK: return Rml::Input::KI_BACK;
	case KEY_DELETE: return Rml::Input::KI_DELETE;
	case KEY_LEFT: return Rml::Input::KI_LEFT;
	case KEY_RIGHT: return Rml::Input::KI_RIGHT;
	case KEY_HOME: return Rml::Input::KI_HOME;
	case KEY_END: return Rml::Input::KI_END;
	case KEY_KEY_A: return Rml::Input::KI_A;
	case KEY_KEY_C: return Rml::Input::KI_C;
	case KEY_KEY_V: return Rml::Input::KI_V;
	case KEY_KEY_X: return Rml::Input::KI_X;
	case KEY_KEY_Z: return Rml::Input::KI_Z;
	default: return Rml::Input::KI_UNKNOWN;
	}
}

// LB / RB: the screen's (first) tabs, the one before or after
static void step_tabs(const std::string &name, Screen &top, int by)
{
	Rml::ElementList found;
	top.doc->GetElementsByClassName(found, "tabs");
	if (found.empty())
		return;
	Rml::Element *tabs = found[0];
	const int n = tabs->GetNumChildren() > 1 ? tabs->GetChild(1)->GetNumChildren() : 0;
	if (n < 2)
		return;
	const int cur = tabs->GetAttribute<int>("data-selected", 1);
	select_tab(tabs, (cur - 1 + by + n) % n + 1);
	const std::string v = value_of(tabs);
	send_event(name, "change", tabs->GetId(), v.c_str());
}

static Screen *top_capturing(std::string *name = nullptr)
{
	Screen *top = nullptr;
	for (auto &it : s_screens) {
		if (it.second.capture && (!top || it.second.order > top->order)) {
			top = &it.second;
			if (name)
				*name = it.first;
		}
	}
	return top;
}

// moving between a screen's controls (Tab, the arrows, the d-pad): RmlUi's
// own - the first press goes to the first control
static void navigate(Screen &top, Rml::Input::KeyIdentifier key, bool shift)
{
	make_pending(0, top.doc);
	Rml::Element *focus = s_context->GetFocusElement();
	const bool inside = focus && focus != top.doc && focus->GetOwnerDocument() == top.doc;
	if (!inside) {
		top.doc->Focus();
		key = Rml::Input::KI_TAB;
		shift = false;
	}
	s_context->ProcessKeyDown(key, shift ? Rml::Input::KM_SHIFT : 0);
}

// Enter (or a controller's A): the control with the focus, else the
// screen's own Enter
static void press_enter(const std::string &name, Screen &top)
{
	Rml::Element *focus = s_context->GetFocusElement();
	const bool mine = focus && focus->GetOwnerDocument() == top.doc;
	const std::string type = mine ? focus->GetAttribute<Rml::String>("data-type", "") : "";
	if (type == "textinput") {
		const std::string v = value_of(focus);
		send_event(name, "submit", focus->GetId(), v.c_str());
	} else if (type == "choice") {
		s_context->ProcessKeyDown(Rml::Input::KI_RETURN, 0);
	} else if (mine && is_control(focus)) {
		activate(name, focus);
	} else {
		press_key(name, top, "Enter");
	}
}

class UiHostMenu;
static UiHostMenu *s_host_menu = nullptr;

class UiHostMenu : public GUIModalMenu
{
public:
	UiHostMenu(gui::IGUIEnvironment *env) :
		GUIModalMenu(env, env->getRootGUIElement(), -1, &g_menumgr, false)
	{}
	~UiHostMenu()
	{
		if (s_host_menu == this)
			s_host_menu = nullptr;
	}

	void regenerateGui(v2u32 screensize) override
	{
		DesiredRect = core::rect<s32>(0, 0, screensize.X, screensize.Y);
		recalculateAbsolutePosition(false);
		Environment->setFocus(this);
	}
	void drawMenu() override {}

	// (a screen that pauses the game: the pause menu's way)
	bool pausesGame() override
	{
		Screen *top = top_capturing();
		return top && top->pause;
	}

	// (a text field with the focus: the system's text input on - IME too)
	bool acceptsIME() override
	{
		Screen *top = top_capturing();
		return top && text_focus(*top);
	}

	bool OnEvent(const SEvent &event) override
	{
		if (!s_context)
			return false;
		if (event.EventType == EET_MOUSE_INPUT_EVENT) {
			const SEvent::SMouseInput &m = event.MouseInput;
			const int mods = (m.Control ? Rml::Input::KM_CTRL : 0) |
					(m.Shift ? Rml::Input::KM_SHIFT : 0);
			s_context->ProcessMouseMove(m.X, m.Y, mods);
			switch (m.Event) {
			case EMIE_LMOUSE_PRESSED_DOWN: s_context->ProcessMouseButtonDown(0, mods); break;
			case EMIE_LMOUSE_LEFT_UP: s_context->ProcessMouseButtonUp(0, mods); break;
			case EMIE_RMOUSE_PRESSED_DOWN: s_context->ProcessMouseButtonDown(1, mods); break;
			case EMIE_RMOUSE_LEFT_UP: s_context->ProcessMouseButtonUp(1, mods); break;
			case EMIE_MMOUSE_PRESSED_DOWN: s_context->ProcessMouseButtonDown(2, mods); break;
			case EMIE_MMOUSE_LEFT_UP: s_context->ProcessMouseButtonUp(2, mods); break;
			case EMIE_MOUSE_WHEEL:
				s_context->ProcessMouseWheel(Rml::Vector2f(0.0f, -m.Wheel), mods);
				break;
			default: break;
			}
			return true;
		}
		if (event.EventType == EET_STRING_INPUT_EVENT && event.StringInput.Str) {
			// (text typed - IME's too: into the text field with the focus)
			Screen *top = top_capturing();
			if (top && text_focus(*top))
				s_context->ProcessTextInput(wide_to_utf8(
						std::wstring(event.StringInput.Str->c_str())));
			return true;
		}
		if (event.EventType == EET_KEY_INPUT_EVENT) {
			const SEvent::SKeyInput &k = event.KeyInput;
			if (!k.PressedDown)
				return true;
			std::string name;
			Screen *top = top_capturing(&name);
			if (!top)
				return true;
			const KeyPress kp(k);
			// (a key capture waiting: this key's its new one - Esc, none)
			if (s_listening && s_listening->GetOwnerDocument() == top->doc) {
				Rml::Element *el = s_listening;
				stop_listening();
				if (k.Key != KEY_ESCAPE && kp) {
					el->SetAttribute("data-key", kp.sym());
					set_text(top->doc, el, kp.name());
					const std::string v = kp.sym();
					send_event(name, "change", el->GetId(), v.c_str());
				}
				return true;
			}
			if (k.Key == KEY_ESCAPE || closes(*top, kp)) {
				send_event(name, "close_request");
				return true;
			}
			if (k.Key == KEY_RETURN) {
				press_enter(name, *top);
				return true;
			}
			const int mods = (k.Control ? Rml::Input::KM_CTRL : 0) |
					(k.Shift ? Rml::Input::KM_SHIFT : 0);
			Rml::Element *text = text_focus(*top);
			switch (k.Key) {
			case KEY_TAB: navigate(*top, Rml::Input::KI_TAB, k.Shift); return true;
			case KEY_UP: navigate(*top, Rml::Input::KI_UP, false); return true;
			case KEY_DOWN: navigate(*top, Rml::Input::KI_DOWN, false); return true;
			case KEY_LEFT:
			case KEY_RIGHT:
				// (in a text field, its cursor)
				if (text)
					s_context->ProcessKeyDown(rml_key(k.Key), mods);
				else
					navigate(*top, k.Key == KEY_LEFT ? Rml::Input::KI_LEFT : Rml::Input::KI_RIGHT, false);
				return true;
			default: break;
			}
			if (text) {
				// (typing: the text comes as text input; editing keys, here)
				const Rml::Input::KeyIdentifier ki = rml_key(k.Key);
				const bool letter = ki == Rml::Input::KI_A || ki == Rml::Input::KI_C ||
						ki == Rml::Input::KI_V || ki == Rml::Input::KI_X || ki == Rml::Input::KI_Z;
				if (ki != Rml::Input::KI_UNKNOWN && (!letter || k.Control))
					s_context->ProcessKeyDown(ki, mods);
				return true;
			}
			if (k.Char > 32 && press_key(name, *top, wide_to_utf8(std::wstring(1, k.Char))))
				return true;
			// (a key it has no use for: the server's, if it wants them)
			if (top->pass_keys && kp) {
				Json::Value extra;
				extra["key"] = kp.sym();
				if (k.Char > 32)
					extra["char"] = wide_to_utf8(std::wstring(1, k.Char));
				const std::string label = kp.name();
				send_event(name, "key", "", label.c_str(), &extra);
			}
			return true;
		}
		return false;
	}

	// a controller: the d-pad moves, A is Enter, B is Esc (before anything
	// else sees it)
	bool preprocessEvent(const SEvent &event) override
	{
		if (GUIModalMenu::preprocessEvent(event))
			return true;
		if (event.EventType != EET_GAMEPAD_BUTTON_EVENT || !s_context)
			return false;
		if (!event.GamepadButtonEvent.PressedDown)
			return true;
		std::string name;
		Screen *top = top_capturing(&name);
		if (!top)
			return true;
		switch (event.GamepadButtonEvent.Button) {
		case GamepadButton::DPAD_UP: navigate(*top, Rml::Input::KI_UP, false); break;
		case GamepadButton::DPAD_DOWN: navigate(*top, Rml::Input::KI_DOWN, false); break;
		case GamepadButton::DPAD_LEFT: navigate(*top, Rml::Input::KI_LEFT, false); break;
		case GamepadButton::DPAD_RIGHT: navigate(*top, Rml::Input::KI_RIGHT, false); break;
		case GamepadButton::SOUTH: press_enter(name, *top); break;
		case GamepadButton::EAST: send_event(name, "close_request"); break;
		case GamepadButton::LEFT_SHOULDER: step_tabs(name, *top, -1); break;
		case GamepadButton::RIGHT_SHOULDER: step_tabs(name, *top, 1); break;
		default: break;
		}
		return true;
	}

protected:
	std::wstring getLabelByID(s32) override { return L""; }
	std::string getNameByID(s32) override { return ""; }
};

// the host there while (and only while) a screen takes the mouse and keys
// (not in a demo playing: its screens only shown - the demo's controls
// keep the keys)
static void update_host()
{
	const bool want = top_capturing() != nullptr && !nhv_demo::playing();
	if (want && !s_host_menu) {
		gui::IGUIEnvironment *env = RenderingEngine::get_raw_device()->getGUIEnvironment();
		if (!env)
			return;
		s_host_menu = new UiHostMenu(env);
		s_host_menu->drop(); // (its parent keeps it)
	} else if (!want && s_host_menu) {
		// (forgotten now, not by the destructor: the GUI may hold on to it a
		// while longer - it had the focus - and a screen opened straight
		// after, e.g. NetHack's next menu, needs a host of its own)
		UiHostMenu *host = s_host_menu;
		s_host_menu = nullptr;
		host->quitMenu();
	}
}

static bool start(const core::dimension2du &size)
{
	Rml::SetRenderInterface(&s_render);
	Rml::SetSystemInterface(&s_system);
	Rml::SetFontEngineInterface(&s_fonts);
	if (!Rml::Initialise()) {
		errorstream << "[nhv_ui] RmlUi didn't start" << std::endl;
		return false;
	}
	s_context = Rml::CreateContext("nhv", Rml::Vector2i(size.Width, size.Height));
	s_started = true;
	return s_context != nullptr;
}

void receive(Client *client, const std::string &json)
{
	s_client = client;
	s_render.setTextureSource(client->tsrc());
	if (!s_started && !start(RenderingEngine::get_video_driver()->getScreenSize()))
		return;
	if (!s_context)
		return;
	Json::Value msg;
	Json::CharReaderBuilder reader;
	std::string errors;
	std::istringstream in(json);
	if (!Json::parseFromStream(reader, in, &msg, &errors) || !msg.isObject() ||
			msg["v"].asInt() != 1 || !msg["ops"].isArray()) {
		errorstream << "[nhv_ui] a message that can't be read: " << errors << std::endl;
		return;
	}
	s_applying = true;
	for (const Json::Value &op : msg["ops"]) {
		const std::string kind = op["op"].asString();
		if (kind == "open")
			op_open(op);
		else if (kind == "patch")
			op_patch(op);
		else if (kind == "close")
			close_screen(op["screen"].asString(), op["fade_out"].asDouble());
		else if (kind == "theme")
			op_theme(op);
		else
			warningstream << "[nhv_ui] unknown operation: " << kind << std::endl;
	}
	// (what they changed laid out now: its changes, if RmlUi sends any, not
	// the player's)
	s_context->Update();
	s_applying = false;
	update_host();
}

void draw(Client *client)
{
	s_client = client;
	const bool test = g_settings->getBool("nhv_ui_test");
	if (!s_started && !test)
		return;
	video::IVideoDriver *driver = RenderingEngine::get_video_driver();
	const core::dimension2du size = driver->getCurrentRenderTargetSize();
	if (!s_started && !start(size))
		return;
	if (!s_context)
		return;

	if (test && !s_test_doc) {
		s_test_doc = s_context->LoadDocumentFromMemory(TEST_RML, "nhv_ui_test");
		if (!s_test_doc)
			errorstream << "[nhv_ui] the test document didn't load" << std::endl;
		if (s_test_doc)
			s_test_doc->Show();
	} else if (!test && s_test_doc) {
		s_test_doc->Close();
		s_test_doc = nullptr;
	}

	if (g_fontengine && g_fontengine->nhvGeneration() != s_font_generation) {
		s_font_generation = g_fontengine->nhvGeneration();
		s_glyph_pages.clear();
		Rml::ReleaseTextures();
		// (another font, other widths: every text measured and laid out again)
		s_applying = true;
		Rml::ReleaseFontResources();
		s_applying = false;
	}
	update_scale();

	// (faded out: closed now)
	const u64 now = porting::getTimeMs();
	for (size_t i = 0; i < s_fading.size();) {
		if (now >= s_fading[i].until_ms) {
			s_fading[i].doc->Close();
			s_fading.erase(s_fading.begin() + i);
		} else {
			i++;
		}
	}

	const Rml::Vector2i dims(size.Width, size.Height);
	if (s_context->GetDimensions() != dims)
		s_context->SetDimensions(dims);
	const u64 t0 = porting::getTimeUs();
	if (!s_pending.empty()) {
		s_applying = true; // (made by the server's tree, not the player)
		make_pending(ROWS_A_FRAME);
		s_applying = false;
	}
	s_render.begin(driver, client->tsrc());
	s_context->Update();
	s_context->Render();
	s_render.end();
	if (profiling()) {
		const u64 us = porting::getTimeUs() - t0;
		if (!s_profile_opened.empty()) {
			actionstream << "[nhv_ui] " << s_profile_opened << ": its first frame (all screens) "
					<< us / 1000.0 << " ms" << std::endl;
			s_profile_opened.clear();
		}
		s_profile_us += us;
		s_profile_max = std::max(s_profile_max, us);
		if (++s_profile_frames == 300) {
			actionstream << "[nhv_ui] 300 frames, " << s_context->GetNumDocuments() << " documents: "
					<< s_profile_us / 300.0 / 1000.0 << " ms a frame, at most "
					<< s_profile_max / 1000.0 << " ms" << std::endl;
			s_profile_frames = 0;
			s_profile_us = s_profile_max = 0;
		}
	}

	// (for checking it: a screenshot this many frames in - nhv_ui_test_shot;
	// done, it's set back to 0: a test sets 1 again for another, at once)
	const u32 shot = g_settings->getU32("nhv_ui_test_shot");
	if (shot > 0 && ++s_frames >= shot) {
		client->requestScreenshot();
		g_settings->set("nhv_ui_test_shot", "0");
		s_frames = 0;
	}
}

void shutdown()
{
	if (!s_started)
		return;
	s_test_doc = nullptr;
	s_pending.clear();
	s_screens.clear();
	s_fading.clear();
	s_sheet.reset();
	s_host_menu = nullptr; // (the GUI's own: gone with it)
	s_client = nullptr;
	s_context = nullptr;
	Rml::Shutdown();
	s_started = false;
}

}
