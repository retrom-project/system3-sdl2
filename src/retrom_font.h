/* Copyright (C) 2026 Retrom Project
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, see <http://gnu.org/licenses/>.
 */

#ifndef SYSTEM3_RETROM_FONT_H_
#define SYSTEM3_RETROM_FONT_H_

#include <cstddef>
#include <cstdint>

namespace retrom {

// Canonical 24-codepoint Simplified Chinese coverage probe shared across Retrom VN cores.
inline constexpr uint32_t kScCoverageProbe[24] = {
	0x8FD9, /* 这 */ 0x4EEC, /* 们 */ 0x8BF4, /* 说 */ 0x6CA1, /* 没 */
	0x5BF9, /* 对 */ 0x8BA9, /* 让 */ 0x8FD8, /* 还 */ 0x8FDB, /* 进 */
	0x7ED9, /* 给 */ 0x8FC7, /* 过 */ 0x4F1A, /* 会 */ 0x6765, /* 来 */
	0x7740, /* 着 */ 0x91CC, /* 里 */ 0x4E48, /* 么 */ 0x4E3A, /* 为 */
	0x79CD, /* 种 */ 0x6837, /* 样 */ 0x70B9, /* 点 */ 0x5934, /* 头 */
	0x9CB7, /* 鲷 */ 0x908B, /* 邋 */ 0x9062, /* 遢 */ 0x9AA4, /* 骤 */
};

// Returns true when the SFNT/TTC face contains scalable outlines (glyf, CFF, or CFF2),
// and false for bitmap-only or malformed fonts.
bool font_bytes_is_scalable(const uint8_t* data, size_t size, int base_face_index = 0);

// Inspects SFNT/TTC 'fvar' table for a 'wght' variation axis whose default is not
// regular (400.0). If a named instance exists, returns the FreeType face_index
// encoding ((named_instance_1based << 16) | base_face_index) closest to wght=400.0
// (e.g. NotoSansSC[wght].ttf -> instance 4, face_index = 4 << 16).
// Otherwise returns base_face_index unchanged.
long font_bytes_regular_face_index(const uint8_t* data, size_t size, int base_face_index = 0);

// Generic probe helper: returns true iff every codepoint in kScCoverageProbe is covered.
template <typename GlyphProbeFn>
bool probe_sc_coverage(GlyphProbeFn&& has_glyph) {
	for (uint32_t cp : kScCoverageProbe) {
		if (!has_glyph(cp)) return false;
	}
	return true;
}

// Decision result when selecting between a game/configured font and the host CJK fallback.
enum class FontRoleChoice {
	KeepGamePrimaryWithCjkFallback,
	SwitchToCjkPrimary,
	UseCjkOnly,
	UseGameOnly,
};

FontRoleChoice choose_font_roles(bool has_game_font,
                                 bool game_font_scalable,
                                 bool game_font_covers_sc,
                                 bool has_cjk_fallback,
                                 bool font_priority);

} // namespace retrom

#endif // SYSTEM3_RETROM_FONT_H_
