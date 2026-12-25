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

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#ifdef HAVE_FREETYPE_TEST
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#endif

#include "encoding.h"
#include "retrom_font.h"
#include "retrom_text_hook.h"

// Stub required by src/encoding.cpp when compiled standalone for unit tests.
void sys_warning(const char* format, ...) {
	(void)format;
}

namespace {

#define CHECK(cond) do { \
	if (!(cond)) { \
		std::fprintf(stderr, "%s:%d CHECK FAILED: %s\n", __FILE__, __LINE__, #cond); \
		std::exit(1); \
	} \
} while (0)

void push_u32_le(std::vector<uint8_t>& out, uint32_t v) {
	out.push_back(static_cast<uint8_t>(v & 0xffu));
	out.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
	out.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
	out.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
}

void push_u16_be(std::vector<uint8_t>& out, uint16_t v) {
	out.push_back(static_cast<uint8_t>(v >> 8));
	out.push_back(static_cast<uint8_t>(v & 0xffu));
}

void push_u32_be(std::vector<uint8_t>& out, uint32_t v) {
	out.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
	out.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
	out.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
	out.push_back(static_cast<uint8_t>(v & 0xffu));
}

void put16_be(uint8_t* p, uint16_t v) {
	p[0] = static_cast<uint8_t>(v >> 8);
	p[1] = static_cast<uint8_t>(v & 0xffu);
}

void put32_be(uint8_t* p, uint32_t v) {
	p[0] = static_cast<uint8_t>((v >> 24) & 0xffu);
	p[1] = static_cast<uint8_t>((v >> 16) & 0xffu);
	p[2] = static_cast<uint8_t>((v >> 8) & 0xffu);
	p[3] = static_cast<uint8_t>(v & 0xffu);
}

using KV = std::pair<std::string, std::string>;

void push_section(std::vector<uint8_t>& out, const std::vector<KV>& items) {
	push_u32_le(out, static_cast<uint32_t>(items.size()));
	for (const auto& kv : items) {
		push_u32_le(out, static_cast<uint32_t>(kv.first.size()));
		out.insert(out.end(), kv.first.begin(), kv.first.end());
		push_u32_le(out, static_cast<uint32_t>(kv.second.size()));
		out.insert(out.end(), kv.second.begin(), kv.second.end());
	}
}

std::vector<uint8_t> build_hook_blob(uint32_t flags,
                                     const std::vector<KV>& speakers,
                                     const std::vector<KV>& by_id,
                                     const std::vector<KV>& by_text) {
	std::vector<uint8_t> out;
	const char magic[8] = {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'};
	out.insert(out.end(), magic, magic + 8);
	push_u32_le(out, 1u);
	push_u32_le(out, flags);
	push_section(out, speakers);
	push_section(out, by_id);
	push_section(out, by_text);
	return out;
}

struct SfntTable {
	const char* tag;
	std::vector<uint8_t> data;
};

std::vector<uint8_t> assemble_sfnt(const std::vector<SfntTable>& tables) {
	std::vector<uint8_t> out;
	uint16_t n = static_cast<uint16_t>(tables.size());
	uint16_t sr = 16, es = 0;
	while (sr * 2 <= n * 16) { sr *= 2; es++; }
	uint16_t rs = static_cast<uint16_t>(n * 16 - sr);
	push_u32_be(out, 0x00010000u);
	push_u16_be(out, n);
	push_u16_be(out, sr);
	push_u16_be(out, es);
	push_u16_be(out, rs);

	size_t dir_start = out.size();
	out.resize(out.size() + tables.size() * 16, 0);
	for (size_t i = 0; i < tables.size(); ++i) {
		while (out.size() % 4 != 0) out.push_back(0);
		uint32_t off = static_cast<uint32_t>(out.size());
		out.insert(out.end(), tables[i].data.begin(), tables[i].data.end());
		uint8_t* entry = out.data() + dir_start + i * 16;
		std::memcpy(entry, tables[i].tag, 4);
		put32_be(entry + 4, 0);
		put32_be(entry + 8, off);
		put32_be(entry + 12, static_cast<uint32_t>(tables[i].data.size()));
	}
	return out;
}

std::vector<uint8_t> build_cmap_format4(std::vector<uint16_t> cps) {
	std::sort(cps.begin(), cps.end());
	cps.erase(std::unique(cps.begin(), cps.end()), cps.end());
	uint16_t seg_count = static_cast<uint16_t>(cps.size() + 1);
	uint16_t seg_count_x2 = static_cast<uint16_t>(seg_count * 2);
	uint16_t sr = 2, es = 0;
	while (sr * 2 <= seg_count_x2) { sr *= 2; es++; }
	uint16_t rs = static_cast<uint16_t>(seg_count_x2 - sr);
	uint16_t sub_len = static_cast<uint16_t>(16 + seg_count * 8);

	std::vector<uint8_t> out;
	push_u16_be(out, 0); // version
	push_u16_be(out, 1); // numTables
	push_u16_be(out, 3); // Windows
	push_u16_be(out, 1); // Unicode BMP
	push_u32_be(out, 12);

	push_u16_be(out, 4);
	push_u16_be(out, sub_len);
	push_u16_be(out, 0);
	push_u16_be(out, seg_count_x2);
	push_u16_be(out, sr);
	push_u16_be(out, es);
	push_u16_be(out, rs);

	for (uint16_t cp : cps) push_u16_be(out, cp);
	push_u16_be(out, 0xFFFFu);
	push_u16_be(out, 0);
	for (uint16_t cp : cps) push_u16_be(out, cp);
	push_u16_be(out, 0xFFFFu);
	for (uint16_t cp : cps) push_u16_be(out, static_cast<uint16_t>((1u - cp) & 0xFFFFu));
	push_u16_be(out, 1);
	for (size_t i = 0; i < seg_count; ++i) push_u16_be(out, 0);
	return out;
}

std::vector<uint8_t> build_synthetic_ttf(const std::vector<uint16_t>& cps, bool include_glyf = true) {
	std::vector<uint8_t> head(54, 0);
	head[1] = 1;
	put32_be(head.data() + 12, 0x5F0F3CF5u);
	put16_be(head.data() + 18, 1000);

	std::vector<uint8_t> hhea(36, 0);
	hhea[1] = 1;
	put16_be(hhea.data() + 4, 800);
	put16_be(hhea.data() + 6, static_cast<uint16_t>(static_cast<int16_t>(-200)));
	put16_be(hhea.data() + 34, 2);

	std::vector<uint8_t> maxp(32, 0);
	put32_be(maxp.data(), 0x00010000u);
	put16_be(maxp.data() + 4, 2);
	put16_be(maxp.data() + 6, 4);
	put16_be(maxp.data() + 8, 1);

	std::vector<uint8_t> hmtx(8, 0);
	put16_be(hmtx.data() + 0, 500);
	put16_be(hmtx.data() + 4, 700);

	std::vector<uint8_t> glyf = {
		0, 1, 0, 0, 0, 0, 0, 180, 2, 188, 0, 3, 0, 0,
		0x31, 0x33, 0x11, 0x23, 180, 180, 2, 188,
	};
	std::vector<uint8_t> loca(6, 0);
	put16_be(loca.data() + 4, static_cast<uint16_t>(glyf.size() / 2));

	std::vector<SfntTable> tables;
	tables.push_back({"cmap", build_cmap_format4(cps)});
	if (include_glyf) {
		tables.push_back({"glyf", glyf});
		tables.push_back({"loca", loca});
	} else {
		tables.push_back({"EBDT", {0, 2, 0, 0}});
	}
	tables.push_back({"head", head});
	tables.push_back({"hhea", hhea});
	tables.push_back({"hmtx", hmtx});
	tables.push_back({"maxp", maxp});
	return assemble_sfnt(tables);
}

std::vector<uint8_t> build_synthetic_variable_wght_ttf() {
	std::vector<uint8_t> head(54, 0);
	head[1] = 1;
	put32_be(head.data() + 12, 0x5F0F3CF5u);
	put16_be(head.data() + 18, 1000);

	std::vector<uint8_t> hhea(36, 0);
	hhea[1] = 1;
	put16_be(hhea.data() + 4, 800);
	put16_be(hhea.data() + 6, static_cast<uint16_t>(static_cast<int16_t>(-200)));
	put16_be(hhea.data() + 34, 2);

	std::vector<uint8_t> maxp(32, 0);
	put32_be(maxp.data(), 0x00010000u);
	put16_be(maxp.data() + 4, 2);
	put16_be(maxp.data() + 6, 4);
	put16_be(maxp.data() + 8, 1);

	std::vector<uint8_t> hmtx(8, 0);
	put16_be(hmtx.data() + 0, 500);
	put16_be(hmtx.data() + 4, 700);

	std::vector<uint8_t> glyf = {
		0, 1, 0, 0, 0, 0, 0, 100, 2, 188, 0, 3, 0, 0,
		0x31, 0x33, 0x11, 0x23, 100, 100, 2, 188,
	};
	std::vector<uint8_t> loca(6, 0);
	put16_be(loca.data() + 4, static_cast<uint16_t>(glyf.size() / 2));

	// fvar: wght min=100, default=100, max=900; instance 1=100, instance 2=400, instance 3=700
	std::vector<uint8_t> fvar(60, 0);
	put16_be(fvar.data() + 0, 1);
	put16_be(fvar.data() + 4, 16);
	put16_be(fvar.data() + 6, 2);
	put16_be(fvar.data() + 8, 1);
	put16_be(fvar.data() + 10, 20);
	put16_be(fvar.data() + 12, 3); // instanceCount = 3
	put16_be(fvar.data() + 14, 8); // instanceSize = 8
	std::memcpy(fvar.data() + 16, "wght", 4);
	put32_be(fvar.data() + 20, 100u << 16);
	put32_be(fvar.data() + 24, 100u << 16);
	put32_be(fvar.data() + 28, 900u << 16);
	put16_be(fvar.data() + 34, 256);
	// Instance 1: 100.0
	put16_be(fvar.data() + 36, 257);
	put32_be(fvar.data() + 40, 100u << 16);
	// Instance 2: 400.0
	put16_be(fvar.data() + 44, 258);
	put32_be(fvar.data() + 48, 400u << 16);
	// Instance 3: 700.0
	put16_be(fvar.data() + 52, 259);
	put32_be(fvar.data() + 56, 700u << 16);

	// gvar: peak +1.0 (wght=900) expands p1 & p2 X by +400 em.
	std::vector<uint8_t> serialized(19, 0);
	serialized[0] = 0x00; // all points
	serialized[1] = 0x47; // 8 16-bit X deltas
	int16_t dxs[8] = {0, 400, 400, 0, 0, 0, 0, 0};
	for (int i = 0; i < 8; ++i) put16_be(serialized.data() + 2 + i * 2, static_cast<uint16_t>(dxs[i]));
	serialized[18] = 0x87; // 8 zero Y deltas

	std::vector<uint8_t> glyph1_gvar(30, 0);
	put16_be(glyph1_gvar.data() + 0, 1);
	put16_be(glyph1_gvar.data() + 2, 10);
	put16_be(glyph1_gvar.data() + 4, static_cast<uint16_t>(serialized.size()));
	put16_be(glyph1_gvar.data() + 6, 0xA000u); // EMBEDDED_PEAK_TUPLE | PRIVATE_POINT_NUMBERS
	put16_be(glyph1_gvar.data() + 8, 0x4000u); // peak +1.0
	std::memcpy(glyph1_gvar.data() + 10, serialized.data(), serialized.size());

	std::vector<uint8_t> gvar(26 + glyph1_gvar.size(), 0);
	put16_be(gvar.data() + 0, 1);
	put16_be(gvar.data() + 4, 1);
	put32_be(gvar.data() + 8, 26);
	put16_be(gvar.data() + 12, 2);
	put16_be(gvar.data() + 14, 0);
	put32_be(gvar.data() + 16, 26);
	put16_be(gvar.data() + 20, 0);
	put16_be(gvar.data() + 22, 0);
	put16_be(gvar.data() + 24, static_cast<uint16_t>(glyph1_gvar.size() / 2));
	std::memcpy(gvar.data() + 26, glyph1_gvar.data(), glyph1_gvar.size());

	return assemble_sfnt({
		{"cmap", build_cmap_format4({'A'})},
		{"fvar", fvar},
		{"glyf", glyf},
		{"gvar", gvar},
		{"head", head},
		{"hhea", hhea},
		{"hmtx", hmtx},
		{"loca", loca},
		{"maxp", maxp},
	});
}

void test_rtxtthk1_parse_and_validation() {
	retrom::TextHookTable hook;
	CHECK(!hook.is_active());
	CHECK(!hook.font_priority());

	auto empty_pri = build_hook_blob(retrom::kTextHookFlagFontPriority, {}, {}, {});
	CHECK(empty_pri.size() == 28);
	CHECK(hook.load(empty_pri.data(), empty_pri.size()));
	CHECK(hook.is_active());
	CHECK(hook.font_priority());
	CHECK(!hook.has_mappings());

	auto empty_nopri = build_hook_blob(0, {}, {}, {});
	CHECK(hook.load(empty_nopri.data(), empty_nopri.size()));
	CHECK(hook.is_active());
	CHECK(!hook.font_priority());

	// Invalid magic
	auto bad = empty_pri;
	bad[0] = 'Z';
	CHECK(!hook.load(bad.data(), bad.size()));
	CHECK(!hook.is_active());

	// Wrong version
	bad = empty_pri;
	bad[8] = 2;
	CHECK(!hook.load(bad.data(), bad.size()));

	// Truncated
	CHECK(!hook.load(empty_pri.data(), empty_pri.size() - 1));

	// Trailing garbage
	bad = empty_pri;
	bad.push_back(0);
	CHECK(!hook.load(bad.data(), bad.size()));

	// Invalid UTF-8
	auto bad_utf8 = build_hook_blob(1, {}, {}, {{std::string("\xFF\xFE", 2), "ok"}});
	CHECK(!hook.load(bad_utf8.data(), bad_utf8.size()));
}

void test_utf8_and_sjis_interception() {
	const std::string anomaly = "\xE3\x80\x90Retrom\xE5\xAE\x9E\xE6\xB5\x8B\xE3\x80\x91\xE9\xB2\xB7\xE9\xB1\xBC\xE7\x83\xA7\xC2\xB7\xE9\x82\x8B\xE9\x81\xA2\xC2\xB7\xE9\xAA\xA4";
	// 【Retrom实测】鲷鱼烧·邋遢·骤

	auto blob = build_hook_blob(
		retrom::kTextHookFlagFontPriority,
		{{"\xE7\x88\xB1\xE4\xB8\xBD\xE4\xB8\x9D", "\xE7\x88\xB1\xE4\xB8\xBD\xE4\xB8\x9D\xE5\xAE\x9E\xE6\xB5\x8B"}}, // 爱丽丝 -> 爱丽丝实测
		{{"line_1", anomaly}},
		{
			{"\xE4\xBB\x8E\xE5\xA4\xB4\xE5\xBC\x80\xE5\xA7\x8B", anomaly}, // 从头开始 -> anomaly
			{"\xE3\x80\x8C\xE4\xBD\xA0\xE5\xA5\xBD\xE3\x80\x82\xE6\x88\x91\xE6\x98\xAF\xE7\x88\xB1\xE4\xB8\xBD\xE4\xB8\x9D\xE3\x80\x82", "\xE3\x80\x8C\xE6\xAC\xA2\xE8\xBF\x8E\xE3\x80\x82"}, // 「你好。我是爱丽丝。 -> 「欢迎。
			{"\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF", anomaly}, // こんにちは -> anomaly
			{" \xE5\x85\xB0\xE6\x96\xAF" "4.1 [", anomaly}, // " 兰斯4.1 [" -> anomaly
		}
	);

	retrom::TextHookTable hook;
	CHECK(hook.load(blob.data(), blob.size()));
	CHECK(hook.speaker_count() == 1);
	CHECK(hook.by_id_count() == 1);
	CHECK(hook.by_text_count() == 4);

	std::string out;
	CHECK(hook.resolve_by_id("line_1", out));
	CHECK(out == anomaly);

	// 1. UTF-8 script interception (like 兰斯4.1 / Super D.P.S):
	auto utf8_enc = Encoding::create("UTF-8");
	std::string raw_r41 = " \xE5\x85\xB0\xE6\x96\xAF" "4.1 [";
	CHECK(hook.translate_utf8(utf8_enc->toUtf8(raw_r41), out));
	CHECK(out == anomaly);
	// Direct UTF-8 -> UTF-16 preserves exact halfwidth ASCII "Retrom" and anomaly CJK codepoints!
	std::u16string u16 = retrom::utf8_to_utf16(out);
	CHECK(u16[0] == 0x3010); // 【
	CHECK(u16[1] == u'R');
	CHECK(u16[2] == u'e');
	CHECK(u16[3] == u't');
	CHECK(u16[4] == u'r');
	CHECK(u16[5] == u'o');
	CHECK(u16[6] == u'm');
	CHECK(u16[7] == 0x5B9E); // 实
	CHECK(u16[8] == 0x6D4B); // 测
	CHECK(u16[9] == 0x3011); // 】
	CHECK(u16[10] == 0x9CB7); // 鲷
	CHECK(u16[11] == 0x9C7C); // 鱼
	CHECK(u16[12] == 0x70E7); // 烧
	CHECK(u16[13] == 0x00B7); // ·
	CHECK(u16[14] == 0x908B); // 邋
	CHECK(u16[15] == 0x9062); // 遢
	CHECK(u16[16] == 0x00B7); // ·
	CHECK(u16[17] == 0x9AA4); // 骤
	CHECK(retrom::utf16_to_utf8(u16) == anomaly);

	// Double-translation guard:
	CHECK(hook.is_translated_output(anomaly));
	CHECK(!hook.translate_utf8(anomaly, out));

	// 2. Shift-JIS script interception (NO CP932 re-encoding loss!):
	auto sjis_enc = Encoding::create("Shift_JIS");
	// こんにちは in SJIS: 82 B1 82 F1 82 C9 82 BF 82 CD
	std::string sjis_hello("\x82\xB1\x82\xF1\x82\xC9\x82\xBF\x82\xCD", 10);
	std::string decoded_utf8 = sjis_enc->toUtf8(sjis_hello);
	CHECK(hook.translate_utf8(decoded_utf8, out));
	CHECK(out == anomaly);

	// 3. Speaker + dialogue split (matches Super D.P.S format '爱丽丝 「你好。我是爱丽丝。')
	CHECK(hook.translate_utf8("\xE7\x88\xB1\xE4\xB8\xBD\xE4\xB8\x9D \xE3\x80\x8C\xE4\xBD\xA0\xE5\xA5\xBD\xE3\x80\x82\xE6\x88\x91\xE6\x98\xAF\xE7\x88\xB1\xE4\xB8\xBD\xE4\xB8\x9D\xE3\x80\x82", out));
	CHECK(out == "\xE7\x88\xB1\xE4\xB8\xBD\xE4\xB8\x9D\xE5\xAE\x9E\xE6\xB5\x8B \xE3\x80\x8C\xE6\xAC\xA2\xE8\xBF\x8E\xE3\x80\x82");

	// 4. Leading/trailing fullwidth space + ASCII space preservation & multi-line fallback
	CHECK(hook.translate_utf8("\xE3\x80\x80\xE4\xBB\x8E\xE5\xA4\xB4\xE5\xBC\x80\xE5\xA7\x8B  ", out));
	CHECK(out == "\xE3\x80\x80" + anomaly + "  ");

	CHECK(hook.translate_utf8("\xE4\xBB\x8E\xE5\xA4\xB4\xE5\xBC\x80\xE5\xA7\x8B\r\n\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF", out));
	CHECK(out == anomaly + "\n" + anomaly);
}

void test_font_sc_probe_and_wght_pinning() {
	// 1. Full SC synthetic TTF vs subset missing 鲷/邋/遢 vs bitmap-only SFNT
	std::vector<uint16_t> full_cps(std::begin(retrom::kScCoverageProbe), std::end(retrom::kScCoverageProbe));
	full_cps.push_back(0x3010); full_cps.push_back(0x3011); full_cps.push_back(0x00B7);
	full_cps.push_back(0x5B9E); full_cps.push_back(0x6D4B); full_cps.push_back(0x9C7C); full_cps.push_back(0x70E7);
	for (char c : std::string("Retrom")) full_cps.push_back(static_cast<uint16_t>(c));

	auto full_ttf = build_synthetic_ttf(full_cps, true);
	CHECK(retrom::font_bytes_is_scalable(full_ttf.data(), full_ttf.size(), 0));
	CHECK(retrom::font_bytes_regular_face_index(full_ttf.data(), full_ttf.size(), 0) == 0);

	std::vector<uint16_t> subset_cps;
	for (uint32_t cp : retrom::kScCoverageProbe) {
		if (cp == 0x9CB7 || cp == 0x908B || cp == 0x9062) continue; // omit 鲷/邋/遢
		subset_cps.push_back(static_cast<uint16_t>(cp));
	}
	CHECK(subset_cps.size() == 21);
	auto subset_ttf = build_synthetic_ttf(subset_cps, true);
	CHECK(retrom::font_bytes_is_scalable(subset_ttf.data(), subset_ttf.size(), 0));

	auto bitmap_sfnt = build_synthetic_ttf(full_cps, false);
	CHECK(!retrom::font_bytes_is_scalable(bitmap_sfnt.data(), bitmap_sfnt.size(), 0));

	// Font role selection matrix under font_priority=true vs false:
	CHECK(retrom::choose_font_roles(true, true, true, true, true) ==
	      retrom::FontRoleChoice::KeepGamePrimaryWithCjkFallback);
	CHECK(retrom::choose_font_roles(true, true, false, true, true) ==
	      retrom::FontRoleChoice::SwitchToCjkPrimary);
	CHECK(retrom::choose_font_roles(true, false, true, true, true) ==
	      retrom::FontRoleChoice::SwitchToCjkPrimary); // bitmap font overridden!
	CHECK(retrom::choose_font_roles(true, true, false, true, false) ==
	      retrom::FontRoleChoice::KeepGamePrimaryWithCjkFallback);
	CHECK(retrom::choose_font_roles(false, false, false, true, true) ==
	      retrom::FontRoleChoice::UseCjkOnly);

	// 2. Variable font wght=400.0 named-instance pinning!
	auto var_ttf = build_synthetic_variable_wght_ttf();
	CHECK(retrom::font_bytes_is_scalable(var_ttf.data(), var_ttf.size(), 0));
	long reg_idx = retrom::font_bytes_regular_face_index(var_ttf.data(), var_ttf.size(), 0);
	CHECK(reg_idx == (2L << 16)); // Instance 2 = wght 400.0

	// Wrap var_ttf inside a minimal TTC ('ttcf') container and verify face 0 resolves identically.
	std::vector<uint8_t> ttc;
	ttc.insert(ttc.end(), {'t', 't', 'c', 'f'});
	push_u32_be(ttc, 0x00010000u); // version 1.0
	push_u32_be(ttc, 1u); // numFonts = 1
	uint32_t font0_off = 16u;
	push_u32_be(ttc, font0_off);
	// Adjust table directory offsets inside embedded sfnt by +font0_off
	std::vector<uint8_t> shifted = var_ttf;
	uint16_t ntab = static_cast<uint16_t>((shifted[4] << 8) | shifted[5]);
	for (uint16_t i = 0; i < ntab; ++i) {
		uint8_t* e = shifted.data() + 12 + i * 16;
		uint32_t old_off = (e[8] << 24) | (e[9] << 16) | (e[10] << 8) | e[11];
		put32_be(e + 8, old_off + font0_off);
	}
	ttc.insert(ttc.end(), shifted.begin(), shifted.end());
	CHECK(retrom::font_bytes_is_scalable(ttc.data(), ttc.size(), 0));
	CHECK(retrom::font_bytes_regular_face_index(ttc.data(), ttc.size(), 0) == (2L << 16));

#ifdef HAVE_FREETYPE_TEST
	FT_Library ft_lib = nullptr;
	CHECK(FT_Init_FreeType(&ft_lib) == 0);

	auto probe_ft_mem = [&](const std::vector<uint8_t>& bytes, long face_idx) -> bool {
		FT_Face face = nullptr;
		CHECK(FT_New_Memory_Face(ft_lib, bytes.data(), static_cast<FT_Long>(bytes.size()), face_idx, &face) == 0);
		FT_Select_Charmap(face, FT_ENCODING_UNICODE);
		bool ok = retrom::probe_sc_coverage([&](uint32_t cp) {
			return FT_Get_Char_Index(face, static_cast<FT_ULong>(cp)) != 0;
		});
		FT_Done_Face(face);
		return ok;
	};

	// Full SC passes, subset missing 鲷/邋/遢 fails!
	CHECK(probe_ft_mem(full_ttf, 0));
	CHECK(!probe_ft_mem(subset_ttf, 0));

	// Real JP-only font bundled in resources/fonts/MTLc3m.ttf fails SC_COVERAGE_PROBE!
#ifdef SYSTEM3_TEST_FONT_PATH
	{
		std::ifstream ifs(SYSTEM3_TEST_FONT_PATH, std::ios::binary);
		CHECK(ifs.good());
		std::vector<uint8_t> jp_bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
		CHECK(!jp_bytes.empty());
		CHECK(retrom::font_bytes_is_scalable(jp_bytes.data(), jp_bytes.size(), 0));
		CHECK(retrom::font_bytes_regular_face_index(jp_bytes.data(), jp_bytes.size(), 0) == 0);
		CHECK(!probe_ft_mem(jp_bytes, 0));
	}
#endif

	// Verify variable font opened with face_index = reg_idx actually renders at wght=400.0 in FreeType!
	auto render_var_a = [&](long face_idx, unsigned int& out_w, size_t& out_ink, double& out_wght) {
		FT_Face face = nullptr;
		CHECK(FT_New_Memory_Face(ft_lib, var_ttf.data(), static_cast<FT_Long>(var_ttf.size()), face_idx, &face) == 0);
		FT_Fixed coord = 0;
		CHECK(FT_Get_Var_Design_Coordinates(face, 1, &coord) == 0);
		out_wght = static_cast<double>(coord) / 65536.0;
		CHECK(FT_Set_Char_Size(face, 0, 40 * 64, 0, 0) == 0);
		CHECK(FT_Load_Char(face, 'A', FT_LOAD_RENDER) == 0);
		out_w = face->glyph->bitmap.width;
		out_ink = 0;
		for (unsigned int y = 0; y < face->glyph->bitmap.rows; ++y) {
			for (unsigned int x = 0; x < face->glyph->bitmap.width; ++x) {
				if (face->glyph->bitmap.buffer[y * face->glyph->bitmap.pitch + x] > 0)
					out_ink++;
			}
		}
		FT_Done_Face(face);
	};

	unsigned int w_thin = 0, w_reg = 0;
	size_t ink_thin = 0, ink_reg = 0;
	double wght_thin = 0.0, wght_reg = 0.0;
	render_var_a(0, w_thin, ink_thin, wght_thin);
	render_var_a(reg_idx, w_reg, ink_reg, wght_reg);
	CHECK(std::fabs(wght_thin - 100.0) < 0.1);
	CHECK(std::fabs(wght_reg - 400.0) < 0.1);
	CHECK(w_reg > w_thin);
	CHECK(ink_reg > ink_thin);

	FT_Done_FreeType(ft_lib);
#endif
}

} // namespace

int main() {
	test_rtxtthk1_parse_and_validation();
	test_utf8_and_sjis_interception();
	test_font_sc_probe_and_wght_pinning();
	std::printf("ALL system3 retrom_text_hook_test PASSED!\n");
	return 0;
}
