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

#include "retrom_font.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace retrom {

namespace {

inline uint16_t read_u16_be(const uint8_t* p) {
	return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8u) | p[1]);
}

inline uint32_t read_u32_be(const uint8_t* p) {
	return (static_cast<uint32_t>(p[0]) << 24u) |
	       (static_cast<uint32_t>(p[1]) << 16u) |
	       (static_cast<uint32_t>(p[2]) << 8u) |
	       static_cast<uint32_t>(p[3]);
}

inline int32_t read_i32_be(const uint8_t* p) {
	return static_cast<int32_t>(read_u32_be(p));
}

bool resolve_sfnt_offset(const uint8_t* data, size_t size, int base_face_index, size_t& out_offset) {
	if (!data || size < 12u || base_face_index < 0) return false;
	uint32_t tag = read_u32_be(data);
	if (tag == 0x74746366u) { // 'ttcf'
		if (size < 16u) return false;
		uint32_t num_fonts = read_u32_be(data + 8u);
		if (static_cast<uint32_t>(base_face_index) >= num_fonts) return false;
		size_t off_pos = 12u + static_cast<size_t>(base_face_index) * 4u;
		if (off_pos + 4u > size) return false;
		uint32_t font_off = read_u32_be(data + off_pos);
		if (static_cast<size_t>(font_off) + 12u > size) return false;
		out_offset = font_off;
		return true;
	}
	if (tag == 0x00010000u || tag == 0x4F54544Fu /* 'OTTO' */ ||
	    tag == 0x74727565u /* 'true' */ || tag == 0x74797031u /* 'typ1' */) {
		if (base_face_index != 0) return false;
		out_offset = 0;
		return true;
	}
	return false;
}

bool find_sfnt_table(const uint8_t* data, size_t size, size_t sfnt_off,
                     const char tag[4], size_t& out_off, size_t& out_len) {
	if (sfnt_off + 12u > size) return false;
	uint16_t num_tables = read_u16_be(data + sfnt_off + 4u);
	size_t dir_off = sfnt_off + 12u;
	if (dir_off + static_cast<size_t>(num_tables) * 16u > size) return false;
	for (uint16_t i = 0; i < num_tables; ++i) {
		const uint8_t* entry = data + dir_off + static_cast<size_t>(i) * 16u;
		if (std::memcmp(entry, tag, 4u) == 0) {
			uint32_t off = read_u32_be(entry + 8u);
			uint32_t len = read_u32_be(entry + 12u);
			if (static_cast<size_t>(off) > size || static_cast<size_t>(len) > size - off) {
				return false;
			}
			out_off = off;
			out_len = len;
			return true;
		}
	}
	return false;
}

} // namespace

bool font_bytes_is_scalable(const uint8_t* data, size_t size, int base_face_index) {
	size_t sfnt_off = 0;
	if (!resolve_sfnt_offset(data, size, base_face_index, sfnt_off)) return false;
	size_t off = 0, len = 0;
	if (find_sfnt_table(data, size, sfnt_off, "glyf", off, len) && len > 0) return true;
	if (find_sfnt_table(data, size, sfnt_off, "CFF ", off, len) && len > 0) return true;
	if (find_sfnt_table(data, size, sfnt_off, "CFF2", off, len) && len > 0) return true;
	return false;
}

long font_bytes_regular_face_index(const uint8_t* data, size_t size, int base_face_index) {
	const long base = static_cast<long>(base_face_index & 0xFFFF);
	size_t sfnt_off = 0;
	if (!resolve_sfnt_offset(data, size, base_face_index, sfnt_off)) return base;

	size_t fvar_off = 0, fvar_len = 0;
	if (!find_sfnt_table(data, size, sfnt_off, "fvar", fvar_off, fvar_len)) return base;
	if (fvar_len < 16u) return base;

	const uint8_t* fvar = data + fvar_off;
	uint16_t major = read_u16_be(fvar + 0u);
	if (major != 1u) return base;
	uint16_t axes_off = read_u16_be(fvar + 4u);
	uint16_t axis_count = read_u16_be(fvar + 8u);
	uint16_t axis_size = read_u16_be(fvar + 10u);
	uint16_t inst_count = read_u16_be(fvar + 12u);
	uint16_t inst_size = read_u16_be(fvar + 14u);

	if (axis_count == 0 || axis_size < 20u || inst_count == 0 ||
	    inst_size < 4u + static_cast<size_t>(axis_count) * 4u) {
		return base;
	}
	size_t axes_bytes = static_cast<size_t>(axis_count) * axis_size;
	size_t insts_bytes = static_cast<size_t>(inst_count) * inst_size;
	if (axes_off > fvar_len || axes_bytes > fvar_len - axes_off ||
	    insts_bytes > fvar_len - axes_off - axes_bytes) {
		return base;
	}

	int wght_axis = -1;
	std::vector<double> axis_defaults(axis_count, 0.0);
	for (uint16_t a = 0; a < axis_count; ++a) {
		const uint8_t* ax = fvar + axes_off + static_cast<size_t>(a) * axis_size;
		double def_val = static_cast<double>(read_i32_be(ax + 8u)) / 65536.0;
		axis_defaults[a] = def_val;
		if (std::memcmp(ax, "wght", 4u) == 0) {
			wght_axis = static_cast<int>(a);
		}
	}
	if (wght_axis < 0) return base;
	if (std::fabs(axis_defaults[wght_axis] - 400.0) <= 0.5) return base;

	const uint8_t* inst_base = fvar + axes_off + axes_bytes;
	int best_inst = -1;
	double best_score = std::numeric_limits<double>::infinity();
	for (uint16_t k = 0; k < inst_count; ++k) {
		const uint8_t* inst = inst_base + static_cast<size_t>(k) * inst_size;
		double score = 0.0;
		for (uint16_t a = 0; a < axis_count; ++a) {
			double v = static_cast<double>(read_i32_be(inst + 4u + static_cast<size_t>(a) * 4u)) / 65536.0;
			if (static_cast<int>(a) == wght_axis) {
				score += std::fabs(v - 400.0);
			} else {
				score += std::fabs(v - axis_defaults[a]) * 10.0;
			}
		}
		if (score < best_score) {
			best_score = score;
			best_inst = static_cast<int>(k) + 1; // FreeType named instance index is 1-based.
		}
	}

	if (best_inst <= 0 || best_inst > 0x7FFF) return base;
	return (static_cast<long>(best_inst) << 16) | base;
}

FontRoleChoice choose_font_roles(bool has_game_font,
                                 bool game_font_scalable,
                                 bool game_font_covers_sc,
                                 bool has_cjk_fallback,
                                 bool font_priority) {
	if (!has_game_font) {
		return FontRoleChoice::UseCjkOnly;
	}
	if (!has_cjk_fallback) {
		return FontRoleChoice::UseGameOnly;
	}
	if (font_priority) {
		if (game_font_scalable && game_font_covers_sc) {
			return FontRoleChoice::KeepGamePrimaryWithCjkFallback;
		}
		return FontRoleChoice::SwitchToCjkPrimary;
	}
	return FontRoleChoice::KeepGamePrimaryWithCjkFallback;
}

} // namespace retrom
