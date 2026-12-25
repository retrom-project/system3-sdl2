#ifndef SYSTEM3_TTF_COMPAT_H_
#define SYSTEM3_TTF_COMPAT_H_

#include "sdl_compat.h"

#if SYSTEM3_SDL_VERSION == 2
#include <SDL_ttf.h>
#elif SYSTEM3_SDL_VERSION == 3
#include <SDL3_ttf/SDL_ttf.h>
#else
#error "Unsupported SYSTEM3_SDL_VERSION"
#endif

static_assert(SDL_TTF_MAJOR_VERSION == SYSTEM3_SDL_VERSION,
			  "SDL_ttf and SDL must use the same major version");

namespace ttf {

inline TTF_Font* OpenFontIO(sdl::IOStream* stream, int point_size)
{
#if SYSTEM3_SDL_VERSION == 2
	return TTF_OpenFontRW(stream, 0, point_size);
#else
	return TTF_OpenFontIO(stream, false, point_size);
#endif
}

inline TTF_Font* OpenFontIndexIO(sdl::IOStream* stream, int point_size, long index, bool close_stream = false)
{
#if SYSTEM3_SDL_VERSION == 2
	return TTF_OpenFontIndexRW(stream, close_stream ? 1 : 0, point_size, index);
#else
	SDL_PropertiesID props = SDL_CreateProperties();
	if (!props) {
		if (close_stream && stream) sdl::CloseIO(stream);
		return nullptr;
	}
	SDL_SetPointerProperty(props, TTF_PROP_FONT_CREATE_IOSTREAM_POINTER, stream);
	SDL_SetBooleanProperty(props, TTF_PROP_FONT_CREATE_IOSTREAM_AUTOCLOSE_BOOLEAN, close_stream);
	SDL_SetFloatProperty(props, TTF_PROP_FONT_CREATE_SIZE_FLOAT, static_cast<float>(point_size));
	SDL_SetNumberProperty(props, TTF_PROP_FONT_CREATE_FACE_NUMBER, static_cast<Sint64>(index));
	TTF_Font* font = TTF_OpenFontWithProperties(props);
	SDL_DestroyProperties(props);
	return font;
#endif
}

inline bool GlyphIsProvided(TTF_Font* font, Uint32 code)
{
	if (!font) return false;
#if SYSTEM3_SDL_VERSION == 2
#if defined(SDL_TTF_VERSION_ATLEAST) && SDL_TTF_VERSION_ATLEAST(2, 0, 18)
	return TTF_GlyphIsProvided32(font, code) != 0;
#else
	return code <= 0xFFFFu && TTF_GlyphIsProvided(font, static_cast<Uint16>(code)) != 0;
#endif
#else
	return TTF_FontHasGlyph(font, code);
#endif
}

inline SDL_Surface* RenderGlyphSolid(TTF_Font* font, Uint32 code, SDL_Color fg)
{
	if (!font) return nullptr;
#if SYSTEM3_SDL_VERSION == 2
#if defined(SDL_TTF_VERSION_ATLEAST) && SDL_TTF_VERSION_ATLEAST(2, 0, 18)
	return TTF_RenderGlyph32_Solid(font, code, fg);
#else
	return TTF_RenderGlyph_Solid(font, static_cast<Uint16>(code), fg);
#endif
#else
	return TTF_RenderGlyph_Solid(font, code, fg);
#endif
}

inline SDL_Surface* RenderGlyphShaded(TTF_Font* font, Uint32 code, SDL_Color fg, SDL_Color bg)
{
	if (!font) return nullptr;
#if SYSTEM3_SDL_VERSION == 2
#if defined(SDL_TTF_VERSION_ATLEAST) && SDL_TTF_VERSION_ATLEAST(2, 0, 18)
	return TTF_RenderGlyph32_Shaded(font, code, fg, bg);
#else
	return TTF_RenderGlyph_Shaded(font, static_cast<Uint16>(code), fg, bg);
#endif
#else
	return TTF_RenderGlyph_Shaded(font, code, fg, bg);
#endif
}

inline int GetFontAscent(TTF_Font* font)
{
#if SYSTEM3_SDL_VERSION == 2
	return TTF_FontAscent(font);
#else
	return TTF_GetFontAscent(font);
#endif
}

inline int GetFontDescent(TTF_Font* font)
{
#if SYSTEM3_SDL_VERSION == 2
	return TTF_FontDescent(font);
#else
	return TTF_GetFontDescent(font);
#endif
}

inline bool GetGlyphMetrics(TTF_Font* font, Uint32 code, int* minx, int* maxx,
		int* miny, int* maxy, int* advance)
{
#if SYSTEM3_SDL_VERSION == 2
#if defined(SDL_TTF_VERSION_ATLEAST) && SDL_TTF_VERSION_ATLEAST(2, 0, 18)
	return TTF_GlyphMetrics32(font, code, minx, maxx, miny, maxy, advance) == 0;
#else
	return TTF_GlyphMetrics(font, static_cast<Uint16>(code), minx, maxx, miny, maxy, advance) == 0;
#endif
#else
	return TTF_GetGlyphMetrics(font, code, minx, maxx, miny, maxy, advance);
#endif
}

} // namespace ttf

#endif // SYSTEM3_TTF_COMPAT_H_
