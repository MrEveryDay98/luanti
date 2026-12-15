// VoxHack: its own menus, drawn by RmlUi through Irrlicht's driver (see
// nhv_ui.h). The proof of concept: RmlUi in the engine, drawing a test
// panel (the setting nhv_ui_test) - its render interface (geometry,
// textures, clipping), its system interface, and its text in the engine's
// own fonts (the font bridge).

#include "nhv_ui.h"
#include "client/client.h"
#include "client/fontengine.h"
#include "client/renderingengine.h"
#include "client/texturesource.h"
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
#include <cmath>
#include <cstring>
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

void draw(Client *client)
{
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
	}

	const Rml::Vector2i dims(size.Width, size.Height);
	if (s_context->GetDimensions() != dims)
		s_context->SetDimensions(dims);
	s_context->Update();
	s_render.begin(driver, client->tsrc());
	s_context->Render();
	s_render.end();

	// (for checking it: a screenshot this many frames in - nhv_ui_test_shot)
	const u32 shot = g_settings->getU32("nhv_ui_test_shot");
	if (shot > 0 && ++s_frames == shot)
		client->requestScreenshot();
}

void shutdown()
{
	if (!s_started)
		return;
	s_test_doc = nullptr;
	s_context = nullptr;
	Rml::Shutdown();
	s_started = false;
}

}
