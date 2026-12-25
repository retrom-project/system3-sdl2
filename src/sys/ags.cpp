/*
	ALICE SOFT SYSTEM 3 for Win32

	[ AGS ]
*/

#include "ags.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "game_id.h"
#include "config.h"
#include "fileio.h"
#include "retrom_font.h"
#include "retrom_text_hook.h"
#include "debugger/debugger.h"
#ifdef __EMSCRIPTEN__
#include "nact.h"
#include "retrom_host.h"
#include "retrom_wasmfs.h"
#endif

extern SDL_Window* g_window;
extern SDL_Renderer* g_renderer;

namespace {

const uint32 SCANLINE_ALPHA = 0x38;  // 0-255

SDL_Texture* create_scanline_texture(SDL_Renderer* renderer, int width, int height)
{
	SDL_Surface* sf = sdl::CreateSurface(width, height, SDL_PIXELFORMAT_ARGB8888);
	for (int y = 0; y < height; y++) {
		uint32* p = reinterpret_cast<uint32*>(surface_line(sf, y));
		uint32 v = y % 2 ? (SCANLINE_ALPHA << 24) : 0;
		for (int x = 0; x < width; x++) {
			p[x] = v;
		}
	}
	SDL_Texture* tx = SDL_CreateTextureFromSurface(renderer, sf);
	SDL_SetTextureBlendMode(tx, SDL_BLENDMODE_BLEND);
	sdl::DestroySurface(sf);
	return tx;
}

bool read_stream_all(sdl::IOStream* stream, std::vector<uint8_t>& out)
{
	if (!stream) return false;
	out.clear();
	int64_t end = sdl::SeekIO(stream, 0, SEEK_END);
	if (end > 0) {
		sdl::SeekIO(stream, 0, SEEK_SET);
		out.resize(static_cast<size_t>(end));
		size_t got = sdl::ReadIO(stream, out.data(), out.size());
		out.resize(got);
		return !out.empty();
	}
	sdl::SeekIO(stream, 0, SEEK_SET);
	uint8_t chunk[16384];
	for (;;) {
		size_t got = sdl::ReadIO(stream, chunk, sizeof(chunk));
		if (got == 0) break;
		out.insert(out.end(), chunk, chunk + got);
	}
	return !out.empty();
}

TTF_Font* open_size_from_memory(const std::vector<uint8_t>& bytes, int size, long face_index)
{
	if (bytes.empty()) return nullptr;
	sdl::IOStream* rw = sdl::IOFromConstMem(bytes.data(), bytes.size());
	if (!rw) return nullptr;
	TTF_Font* f = ttf::OpenFontIndexIO(rw, size, face_index, true);
	if (!f && face_index != 0) {
		rw = sdl::IOFromConstMem(bytes.data(), bytes.size());
		if (rw) {
			f = ttf::OpenFontIndexIO(rw, size, 0, true);
		}
	}
	return f;
}

template <typename Bundle>
bool load_font_bundle_from_stream(sdl::IOStream* stream, Bundle& bundle)
{
	bundle.close();
	if (!stream) return false;
	bool read_ok = read_stream_all(stream, bundle.bytes);
	sdl::CloseIO(stream);
	if (!read_ok) {
		bundle.close();
		return false;
	}
	bundle.scalable = retrom::font_bytes_is_scalable(bundle.bytes.data(), bundle.bytes.size(), 0);
	// Pin variable fonts (e.g. NotoSansSC[wght].ttf) to regular wght=400.0 via FreeType named instance index.
	long face_index = retrom::font_bytes_regular_face_index(bundle.bytes.data(), bundle.bytes.size(), 0);
	bundle.f16 = open_size_from_memory(bundle.bytes, 16, face_index);
	bundle.f24 = open_size_from_memory(bundle.bytes, 24, face_index);
	bundle.f32 = open_size_from_memory(bundle.bytes, 32, face_index);
	bundle.f48 = open_size_from_memory(bundle.bytes, 48, face_index);
	bundle.f64 = open_size_from_memory(bundle.bytes, 64, face_index);
	if (!bundle.valid()) {
		bundle.close();
		return false;
	}
	return true;
}

} // namespace

AGS::AGS(const Config& config, const GameId& game_id) : game_id(game_id)
{
	// 画面サイズ
	if (game_id.is(GameId::GAKUEN_SENKI)) {
		window_width = 582;
		screen_width = 512;
		window_height = screen_height = 424;
	} else {
		window_width = screen_width = 640;
		window_height = screen_height = 400;
	}

	sdl::SetWindowContentSize(g_window, window_width, window_height);
	sdl::SetRenderLogicalPresentation(g_renderer, window_width, window_height);
#ifdef __EMSCRIPTEN__
	retrom_notify_size(window_width, window_height);
#endif
	sdlTexture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, screen_width, screen_height);
	scanline_texture = NULL;

	// DIBSection 8bpp
	for(int i = 0; i < NR_SCREENS; i++) {
		hBmpScreen[i] = sdl::CreateSurface(640, 480, SDL_PIXELFORMAT_INDEX8);
		vram[i] = reinterpret_cast<uint8_t(*)[640]>(hBmpScreen[i]->pixels);
	}

	// All surfaces share the same palette.
	screen_palette = sdl::GetSurfacePalette(hBmpScreen[SCREEN_FRONT]);
	SDL_SetSurfacePalette(hBmpScreen[SCREEN_BACK], screen_palette);

	if (!config.censor_list.empty())
		load_censor_list(config.censor_list.c_str());

	// フォント
	TTF_Init();
	FontBundle game_bundle;
	bool has_game_font = false;
	if (!config.font_file.empty()) {
		sdl::IOStream* game_rw = open_file(config.font_file.c_str());
		if (game_rw) {
			has_game_font = load_font_bundle_from_stream(game_rw, game_bundle);
		}
		if (!has_game_font) {
#ifdef __EMSCRIPTEN__
			WARNING("Cannot open font file %s; falling back to bundled font", config.font_file.c_str());
#else
			sys_error("Cannot open font file %s", config.font_file.c_str());
#endif
		}
	}

	FontBundle cjk_bundle;
	bool has_cjk_font = false;
	if (!config.cjk_font_file.empty()) {
		sdl::IOStream* cjk_rw = open_file(config.cjk_font_file.c_str());
		if (cjk_rw) {
			has_cjk_font = load_font_bundle_from_stream(cjk_rw, cjk_bundle);
		}
	}
#ifdef __EMSCRIPTEN__
	if (!has_cjk_font) {
		const char* host_cjk_path = retrom_get_cjk_font_path();
		if (host_cjk_path && *host_cjk_path) {
			sdl::IOStream* cjk_rw = sdl::IOFromFile(host_cjk_path, "rb");
			if (cjk_rw) {
				has_cjk_font = load_font_bundle_from_stream(cjk_rw, cjk_bundle);
			}
		}
	}
#endif
	if (!has_cjk_font) {
		sdl::IOStream* default_rw = open_resource(FONT_RESOURCE_NAME, "fonts");
		if (default_rw) {
			has_cjk_font = load_font_bundle_from_stream(default_rw, cjk_bundle);
		}
	}

	bool game_covers_sc = has_game_font && game_bundle.scalable &&
		retrom::probe_sc_coverage([&](uint32_t cp) {
			return ttf::GlyphIsProvided(game_bundle.f16, cp);
		});
	bool font_priority = retrom::TextHookTable::global().font_priority();
	retrom::FontRoleChoice role = retrom::choose_font_roles(
		has_game_font, has_game_font && game_bundle.scalable, game_covers_sc,
		has_cjk_font, font_priority);

	switch (role) {
	case retrom::FontRoleChoice::KeepGamePrimaryWithCjkFallback:
		primary_font = std::move(game_bundle);
		fallback_font = std::move(cjk_bundle);
		break;
	case retrom::FontRoleChoice::SwitchToCjkPrimary:
		primary_font = std::move(cjk_bundle);
		if (has_game_font && game_bundle.scalable) {
			fallback_font = std::move(game_bundle);
		} else {
			game_bundle.close();
		}
		break;
	case retrom::FontRoleChoice::UseCjkOnly:
		primary_font = std::move(cjk_bundle);
		break;
	case retrom::FontRoleChoice::UseGameOnly:
		primary_font = std::move(game_bundle);
		break;
	}

	if (!primary_font.valid()) {
		sys_error("Cannot open font: %s", SDL_GetError());
	}
	if (config.no_antialias)
		ags_setAntialiasedStringMode(0);

	// カーソル初期化
	for(int i = 0; i < 10; i++) {
		hCursor[i] = NULL;
	}

	// GAIJI.DAT読み込み
	memset(gaiji, 0, sizeof(gaiji));

	auto fio = FILEIO::open("GAIJI.DAT", FILEIO_READ_BINARY);
	if (fio) {
		int row, cell;
		while ((cell = fio->getc()) != EOF) {
			row = fio->getc();
			if (0x76 <= row && row <= 0x77 && 0x21 <= cell && cell <= 0x7e) {
				int idx = (row - 0x76) * 94 + (cell - 0x21);
				fio->read(gaiji[idx], 32);
			} else {
				fio->seek(32, SEEK_CUR);
			}
		}
	}
	fio.reset();

	// SYSTEM3 初期化

	acg.open("ACG.DAT");

	// パレット
	program_palette = sdl::CreatePalette(256);
	program_palette->colors[0x00] = {0x00, 0x00, 0x00, 0xff};
	program_palette->colors[0x01] = {0x00, 0x00, 0xaa, 0xff};
	program_palette->colors[0x02] = {0xaa, 0x00, 0x00, 0xff};
	program_palette->colors[0x03] = {0xaa, 0x00, 0xaa, 0xff};
	program_palette->colors[0x04] = {0x00, 0x00, 0x00, 0xff};
	program_palette->colors[0x05] = {0x00, 0xaa, 0xaa, 0xff};
	program_palette->colors[0x06] = {0xaa, 0xaa, 0x00, 0xff};
	program_palette->colors[0x07] = {0xdd, 0xdd, 0xdd, 0xff};
	program_palette->colors[0x08] = {0x77, 0x77, 0x77, 0xff};
	program_palette->colors[0x09] = {0x00, 0x00, 0xff, 0xff};
	program_palette->colors[0x0a] = {0xff, 0x00, 0x00, 0xff};
	program_palette->colors[0x0b] = {0xff, 0x00, 0xff, 0xff};
	program_palette->colors[0x0c] = {0x00, 0xff, 0x00, 0xff};
	program_palette->colors[0x0d] = {0x00, 0xff, 0xff, 0xff};
	program_palette->colors[0x0e] = {0xff, 0xff, 0x00, 0xff};
	program_palette->colors[0x0f] = {0xff, 0xff, 0xff, 0xff};
	if (game_id.sys_ver == 1) {
		program_palette->colors[0x10] = {0x00, 0x00, 0x00, 0xff};
		program_palette->colors[0x11] = {0x00, 0x00, 0xff, 0xff};
		program_palette->colors[0x12] = {0xff, 0x00, 0x00, 0xff};
		program_palette->colors[0x13] = {0xff, 0x00, 0xff, 0xff};
		program_palette->colors[0x14] = {0x00, 0xff, 0x00, 0xff};
		program_palette->colors[0x15] = {0x00, 0xff, 0xff, 0xff};
		program_palette->colors[0x16] = {0xff, 0xff, 0x00, 0xff};
		program_palette->colors[0x17] = {0xff, 0xff, 0xff, 0xff};
		program_palette->colors[0x18] = {0x00, 0x00, 0x00, 0xff};
		program_palette->colors[0x19] = {0x00, 0x00, 0xff, 0xff};
		program_palette->colors[0x1a] = {0xff, 0x00, 0x00, 0xff};
		program_palette->colors[0x1b] = {0xff, 0x00, 0xff, 0xff};
		program_palette->colors[0x1c] = {0x00, 0xff, 0x00, 0xff};
		program_palette->colors[0x1d] = {0x00, 0xff, 0xff, 0xff};
		program_palette->colors[0x1e] = {0xff, 0xff, 0x00, 0xff};
	}
	program_palette->colors[0x1f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0x2f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0x3f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0x4f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0x5f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0x6f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0x7f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0x8f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0x9f] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0xaf] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0xbf] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0xcf] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0xdf] = {0xff, 0xff, 0xff, 0xff};
	program_palette->colors[0xef] = {0xff, 0xff, 0xff, 0xff};

	// To improve the quality of text antialiasing, preset the antialiasing
	// colors for text drawn in the primary colors (red, green, blue, yellow,
	// magenta, cyan, and white) on a black background.
	for (int i = 1; i <= 7; i++) {
		for (int j = 0; j <= 7; j++) {
			int n = 255 * j / 7;
			uint8_t r = (i & 4) ? n : 0;
			uint8_t g = (i & 2) ? n : 0;
			uint8_t b = (i & 1) ? n : 0;
			program_palette->colors[0xc0 + i * 8 + j] = {r, g, b, 255};
		}
	}

	SDL_SetPaletteColors(screen_palette, program_palette->colors, 0, 256);

	// CG表示
	cg_dest = std::nullopt;
	palette_bank = -1;

	// マウスカーソル
	cursor_index = 0;

	set_scanline_mode(config.scanline);
}

AGS::~AGS()
{
	// カーソル開放
	for(int i = 0; i < 10; i++) {
		if(hCursor[i]) {
			sdl::DestroyCursor(hCursor[i]);
		}
	}

	// フォント開放
	primary_font.close();
	fallback_font.close();

	sdl::DestroyPalette(program_palette);

	for(int i = 0; i < NR_SCREENS; i++) {
		sdl::DestroySurface(hBmpScreen[i]);
	}

	SDL_DestroyTexture(sdlTexture);
}

void AGS::set_cg_file(const char *file_name)
{
	bmp_prefix = NULL;
	if (game_id.sys_ver == 3) {
		// あゆみちゃん物語 フルカラー実写版
		if (!strcmp(file_name, "CGA000.BMP")) {
			bmp_prefix = "CGA";
			return;
		} else if (!strcmp(file_name, "CGB000.BMP")) {
			bmp_prefix = "CGB";
			return;
		}
	}
	acg.open(file_name);
}

void AGS::set_palette(int index, uint8_t r, uint8_t g, uint8_t b)
{
	SDL_Color color = {r, g, b, 255};
	if (index < 16) {
		color.r = (color.r & 0xf) * 0x11;
		color.g = (color.g & 0xf) * 0x11;
		color.b = (color.b & 0xf) * 0x11;
	}
	SDL_SetPaletteColors(screen_palette, &color, index, 1);
	SDL_SetPaletteColors(program_palette, &color, index, 1);
	dirty_rect = {0, 0, screen_width, screen_height};
}

void AGS::apply_palette(int first, int count)
{
	SDL_SetPaletteColors(screen_palette, program_palette->colors + first, first, count);
	dirty_rect = {0, 0, screen_width, screen_height};
#ifdef ENABLE_DEBUGGER
	if (g_debugger)
		g_debugger->on_palette_change();
#endif
}

std::vector<uint32_t> AGS::get_screen_palette() const
{
	std::vector<uint32_t> palette(256);
	for (int i = 0; i < 256; i++) {
		palette[i] = palR(i) << 16 | palG(i) << 8 | palB(i);
	}
	return palette;
}

void AGS::invalidate_screen(int sx, int sy, int width, int height)
{
	SDL_Rect rect = {sx, sy, width, height};
	SDL_Rect screen_rect = {0, 0, screen_width, screen_height};
	sdl::GetRectIntersection(&rect, &screen_rect, &rect);
	sdl::GetRectUnion(&dirty_rect, &rect, &dirty_rect);
}

void AGS::update_screen()
{
	if (!SDL_RectEmpty(&dirty_rect)) {
		SDL_Surface *sf;
		SDL_LockTextureToSurface(sdlTexture, &dirty_rect, &sf);
		SDL_BlitSurface(hBmpScreen[SCREEN_FRONT], &dirty_rect, sf, NULL);
		SDL_UnlockTexture(sdlTexture);
		dirty_rect = {};
	}

	SDL_RenderClear(g_renderer);
	SDL_Rect src = {0, 0, screen_width, screen_height};
	SDL_Rect dest = {0, 0, window_width, screen_height};
	if (scroll > 0) {
		src.y = scroll;
		src.h = dest.h = screen_height - scroll;
	} else if (scroll < 0) {
		dest.y = -scroll;
		src.h = dest.h = screen_height + scroll;
	}
	sdl::RenderTexture(g_renderer, sdlTexture, &src, &dest);

	if (fade_level) {
		SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(g_renderer, fade_color, fade_color, fade_color, fade_level);
		SDL_RenderFillRect(g_renderer, NULL);
		SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, 255);
		SDL_SetRenderDrawBlendMode(g_renderer, SDL_BLENDMODE_NONE);
	}
	if (scanline_texture)
		sdl::RenderTexture(g_renderer, scanline_texture, NULL, NULL);
	SDL_RenderPresent(g_renderer);
#ifdef __EMSCRIPTEN__
	retrom_on_frame_presented();
#endif
}

void AGS::set_scanline_mode(bool enable)
{
	if (enable && !scanline_texture) {
		scanline_texture = create_scanline_texture(g_renderer, screen_width, screen_height);
	} else if (!enable && scanline_texture) {
		SDL_DestroyTexture(scanline_texture);
		scanline_texture = NULL;
	}
}

bool AGS::save_screenshot(const char* path)
{
	SDL_Surface* sf = sdl::CreateSurfaceWithMasks(screen_width, screen_height, 32, 0, 0, 0, 0);
	SDL_BlitSurface(hBmpScreen[SCREEN_FRONT], NULL, sf, NULL);

	if (scanline_texture) {
		SDL_Renderer* renderer = SDL_CreateSoftwareRenderer(sf);
		SDL_Texture *tx = create_scanline_texture(renderer, screen_width, screen_height);
		sdl::RenderTexture(renderer, tx, NULL, NULL);
		SDL_DestroyTexture(tx);
		SDL_DestroyRenderer(renderer);
	}

	bool ok = sdl::SaveBMP(sf, path);
	if (!ok) {
#ifdef __EMSCRIPTEN__
		retrom_show_dialog(RETROM_DIALOG_ERROR, "system3", SDL_GetError());
#else
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "system3",
								 SDL_GetError(), g_window);
#endif
		SDL_ClearError();
	}

	sdl::DestroySurface(sf);
	return ok;
}

#ifdef __EMSCRIPTEN__
void AGS::capture_rgba(uint8_t** out_rgba, int* out_w, int* out_h) const
{
	if (!out_rgba || !out_w || !out_h)
		return;
	*out_rgba = nullptr;
	*out_w = 0;
	*out_h = 0;

	if (!hBmpScreen[SCREEN_FRONT] || !screen_palette || screen_width <= 0 || screen_height <= 0)
		return;

	const int w = screen_width;
	const int h = screen_height;
	uint8_t* rgba = static_cast<uint8_t*>(malloc(static_cast<size_t>(w) * static_cast<size_t>(h) * 4));
	if (!rgba)
		return;

	const uint8_t* base_pixels = static_cast<const uint8_t*>(hBmpScreen[SCREEN_FRONT]->pixels);
	const int pitch = hBmpScreen[SCREEN_FRONT]->pitch;
	const SDL_Color* colors = screen_palette->colors;
	const int ncolors = screen_palette->ncolors;
	const int fl = fade_level < 0 ? 0 : (fade_level > 255 ? 255 : fade_level);
	const int fc = fade_color;
	const bool do_scanline = (scanline_texture != NULL);

	for (int y = 0; y < h; ++y) {
		int src_y = y + scroll;
		uint8_t* dst_row = rgba + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
		bool valid_row = (src_y >= 0 && src_y < h && src_y < hBmpScreen[SCREEN_FRONT]->h);
		const uint8_t* src_row = valid_row ? (base_pixels + src_y * pitch) : nullptr;
		const bool scan_odd = do_scanline && ((y & 1) != 0);

		for (int x = 0; x < w; ++x) {
			int r = 0, g = 0, b = 0;
			if (src_row) {
				uint8_t idx = src_row[x];
				if (idx < ncolors) {
					r = colors[idx].r;
					g = colors[idx].g;
					b = colors[idx].b;
				}
			}
			if (fl) {
				r = (r * (255 - fl) + fc * fl + 127) / 255;
				g = (g * (255 - fl) + fc * fl + 127) / 255;
				b = (b * (255 - fl) + fc * fl + 127) / 255;
			}
			if (scan_odd) {
				r = (r * (255 - static_cast<int>(SCANLINE_ALPHA)) + 127) / 255;
				g = (g * (255 - static_cast<int>(SCANLINE_ALPHA)) + 127) / 255;
				b = (b * (255 - static_cast<int>(SCANLINE_ALPHA)) + 127) / 255;
			}
			dst_row[x * 4 + 0] = static_cast<uint8_t>(r);
			dst_row[x * 4 + 1] = static_cast<uint8_t>(g);
			dst_row[x * 4 + 2] = static_cast<uint8_t>(b);
			dst_row[x * 4 + 3] = 255;
		}
	}

	*out_rgba = rgba;
	*out_w = w;
	*out_h = h;
}

extern "C" void retrom_capture_main_surface(uint8_t** out_rgba, int* out_w, int* out_h)
{
	if (g_nact && g_nact->ags) {
		g_nact->ags->capture_rgba(out_rgba, out_w, out_h);
	} else {
		if (out_rgba) *out_rgba = nullptr;
		if (out_w) *out_w = 0;
		if (out_h) *out_h = 0;
	}
}
#endif

void AGS::load_censor_list(const char* fname)
{
	censor_list.clear();
	if (!fname || !*fname)
		return;

	FILE *fp = fopen(fname, "r");
	if (!fp) {
		ERROR("failed to open %s", fname);
		return;
	}

	char line[256];
	int line_no = 0;
	while (fgets(line, sizeof(line), fp)) {
		line_no++;
		char* p = line;
		char* comment = strchr(p, '#');
		if (comment)
			*comment = '\0';
		while (*p && isspace((unsigned char)*p))
			p++;
		if (*p == '\0')
			continue;

		char *endptr;
		censor_list.insert(strtol(p, &endptr, 10));

		while (*endptr && isspace((unsigned char)*endptr))
			endptr++;
		if (*endptr != '\0')
			WARNING("%s:%d: syntax error", fname, line_no);
	}

	fclose(fp);
}
