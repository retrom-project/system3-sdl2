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

#include "retrom_text_hook.h"

#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace retrom {

namespace {

constexpr size_t kMaxPayloadBytes = 64u * 1024u * 1024u;
constexpr uint32_t kMaxSectionEntries = 2000000u;
constexpr uint32_t kMaxStringBytes = 1048576u;
constexpr size_t kMaxRecordedOutputs = 65536u;

constexpr const char kFullwidthSpace[] = "\xE3\x80\x80"; // U+3000
constexpr size_t kFullwidthSpaceLen = 3u;
constexpr const char kLeftLenticular[] = "\xE3\x80\x90";  // 【
constexpr const char kRightLenticular[] = "\xE3\x80\x91"; // 】
constexpr size_t kLenticularLen = 3u;
constexpr const char kLeftCorner[] = "\xE3\x80\x8C";       // 「
constexpr const char kLeftDoubleCorner[] = "\xE3\x80\x8E"; // 『

inline uint32_t read_u32_le(const uint8_t* p) {
	return static_cast<uint32_t>(p[0]) |
	       (static_cast<uint32_t>(p[1]) << 8u) |
	       (static_cast<uint32_t>(p[2]) << 16u) |
	       (static_cast<uint32_t>(p[3]) << 24u);
}

bool is_valid_utf8(const uint8_t* data, size_t len) {
	size_t i = 0;
	while (i < len) {
		uint8_t c = data[i];
		if (c <= 0x7Fu) {
			i += 1;
		} else if (c >= 0xC2u && c <= 0xDFu) {
			if (i + 1 >= len || (data[i + 1] & 0xC0u) != 0x80u) return false;
			i += 2;
		} else if (c == 0xE0u) {
			if (i + 2 >= len || data[i + 1] < 0xA0u || data[i + 1] > 0xBFu ||
			    (data[i + 2] & 0xC0u) != 0x80u) return false;
			i += 3;
		} else if ((c >= 0xE1u && c <= 0xECu) || (c >= 0xEEu && c <= 0xEFu)) {
			if (i + 2 >= len || (data[i + 1] & 0xC0u) != 0x80u ||
			    (data[i + 2] & 0xC0u) != 0x80u) return false;
			i += 3;
		} else if (c == 0xEDu) {
			if (i + 2 >= len || data[i + 1] < 0x80u || data[i + 1] > 0x9Fu ||
			    (data[i + 2] & 0xC0u) != 0x80u) return false;
			i += 3;
		} else if (c == 0xF0u) {
			if (i + 3 >= len || data[i + 1] < 0x90u || data[i + 1] > 0xBFu ||
			    (data[i + 2] & 0xC0u) != 0x80u || (data[i + 3] & 0xC0u) != 0x80u) return false;
			i += 4;
		} else if (c >= 0xF1u && c <= 0xF3u) {
			if (i + 3 >= len || (data[i + 1] & 0xC0u) != 0x80u ||
			    (data[i + 2] & 0xC0u) != 0x80u || (data[i + 3] & 0xC0u) != 0x80u) return false;
			i += 4;
		} else if (c == 0xF4u) {
			if (i + 3 >= len || data[i + 1] < 0x80u || data[i + 1] > 0x8Fu ||
			    (data[i + 2] & 0xC0u) != 0x80u || (data[i + 3] & 0xC0u) != 0x80u) return false;
			i += 4;
		} else {
			return false;
		}
	}
	return true;
}

bool read_section(const uint8_t* data, size_t size, size_t& pos,
                  std::unordered_map<std::string, std::string>& out) {
	if (pos + 4u > size) return false;
	uint32_t count = read_u32_le(data + pos);
	pos += 4u;
	if (count > kMaxSectionEntries) return false;
	out.clear();
	out.reserve(count);
	for (uint32_t i = 0; i < count; ++i) {
		if (pos + 4u > size) return false;
		uint32_t key_len = read_u32_le(data + pos);
		pos += 4u;
		if (key_len > kMaxStringBytes || pos + key_len + 4u > size) return false;
		if (!is_valid_utf8(data + pos, key_len)) return false;
		std::string key(reinterpret_cast<const char*>(data + pos), key_len);
		pos += key_len;

		uint32_t val_len = read_u32_le(data + pos);
		pos += 4u;
		if (val_len > kMaxStringBytes || pos + val_len > size) return false;
		if (!is_valid_utf8(data + pos, val_len)) return false;
		std::string val(reinterpret_cast<const char*>(data + pos), val_len);
		pos += val_len;

		out[std::move(key)] = std::move(val);
	}
	return true;
}

inline bool is_ascii_ws(char c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline bool starts_with(const std::string& s, const char* prefix, size_t len) {
	return s.size() >= len && s.compare(0, len, prefix, len) == 0;
}

inline bool ends_with(const std::string& s, const char* suffix, size_t len) {
	return s.size() >= len && s.compare(s.size() - len, len, suffix, len) == 0;
}

void split_whitespace(const std::string& s, std::string& prefix,
                      std::string& core, std::string& suffix) {
	size_t start = 0;
	while (start < s.size()) {
		if (is_ascii_ws(s[start])) {
			++start;
		} else if (s.size() - start >= kFullwidthSpaceLen &&
		           s.compare(start, kFullwidthSpaceLen, kFullwidthSpace, kFullwidthSpaceLen) == 0) {
			start += kFullwidthSpaceLen;
		} else {
			break;
		}
	}
	size_t end = s.size();
	while (end > start) {
		if (is_ascii_ws(s[end - 1])) {
			--end;
		} else if (end - start >= kFullwidthSpaceLen &&
		           s.compare(end - kFullwidthSpaceLen, kFullwidthSpaceLen, kFullwidthSpace, kFullwidthSpaceLen) == 0) {
			end -= kFullwidthSpaceLen;
		} else {
			break;
		}
	}
	prefix.assign(s, 0, start);
	core.assign(s, start, end - start);
	suffix.assign(s, end, s.size() - end);
}

std::string normalize_newlines(const std::string& s) {
	std::string out;
	out.reserve(s.size());
	for (size_t i = 0; i < s.size(); ++i) {
		if (s[i] == '\r') {
			if (i + 1 < s.size() && s[i + 1] == '\n') {
				++i;
			}
			out.push_back('\n');
		} else {
			out.push_back(s[i]);
		}
	}
	return out;
}

bool unwrap_lenticular(const std::string& s, std::string& inner) {
	if (s.size() <= kLenticularLen * 2u) return false;
	if (!starts_with(s, kLeftLenticular, kLenticularLen) ||
	    !ends_with(s, kRightLenticular, kLenticularLen)) {
		return false;
	}
	std::string cand = s.substr(kLenticularLen, s.size() - kLenticularLen * 2u);
	if (cand.empty() || cand.find(kRightLenticular) != std::string::npos) {
		return false;
	}
	inner = std::move(cand);
	return true;
}

std::string wrap_lenticular_if_needed(const std::string& s) {
	std::string inner;
	if (unwrap_lenticular(s, inner)) return s;
	std::string out;
	out.reserve(kLenticularLen * 2u + s.size());
	out.append(kLeftLenticular, kLenticularLen);
	out.append(s);
	out.append(kRightLenticular, kLenticularLen);
	return out;
}

} // namespace

TextHookTable& TextHookTable::global() {
	static TextHookTable instance;
	return instance;
}

void TextHookTable::clear() {
	active_ = false;
	font_priority_ = false;
	speakers_.clear();
	by_id_.clear();
	by_text_.clear();
	translated_outputs_.clear();
	dynamic_recorded_ = 0;
}

void TextHookTable::record_static_output(const std::string& val) {
	if (val.empty()) return;
	translated_outputs_.insert(val);
	std::string pre, core, suf;
	split_whitespace(val, pre, core, suf);
	if (!core.empty() && core != val) {
		translated_outputs_.insert(core);
	}
}

void TextHookTable::record_dynamic_output(const std::string& val) {
	if (val.empty() || dynamic_recorded_ >= kMaxRecordedOutputs) return;
	if (translated_outputs_.insert(val).second) {
		++dynamic_recorded_;
	}
}

bool TextHookTable::is_translated_output(std::string_view input) const {
	if (!active_ || input.empty()) return false;
	std::string s(input);
	if (translated_outputs_.find(s) != translated_outputs_.end()) return true;
	std::string pre, core, suf;
	split_whitespace(s, pre, core, suf);
	return !core.empty() && translated_outputs_.find(core) != translated_outputs_.end();
}

bool TextHookTable::load(const uint8_t* data, size_t size) {
	clear();
	if (!data || size < 28u || size > kMaxPayloadBytes) return false;
	if (std::memcmp(data, kTextHookMagic, 8u) != 0) return false;
	uint32_t version = read_u32_le(data + 8u);
	if (version != kTextHookVersion) return false;
	uint32_t flags = read_u32_le(data + 12u);

	std::unordered_map<std::string, std::string> parsed_speakers;
	std::unordered_map<std::string, std::string> parsed_by_id;
	std::unordered_map<std::string, std::string> parsed_by_text;
	size_t pos = 16u;
	if (!read_section(data, size, pos, parsed_speakers)) return false;
	if (!read_section(data, size, pos, parsed_by_id)) return false;
	if (!read_section(data, size, pos, parsed_by_text)) return false;
	if (pos != size) return false;

	speakers_ = std::move(parsed_speakers);
	by_id_ = std::move(parsed_by_id);
	by_text_ = std::move(parsed_by_text);
	font_priority_ = (flags & kTextHookFlagFontPriority) != 0u;
	active_ = true;

	for (const auto& kv : speakers_) {
		if (!kv.second.empty() && kv.second != kv.first) {
			record_static_output(kv.second);
			record_static_output(wrap_lenticular_if_needed(kv.second));
		}
	}
	for (const auto& kv : by_id_) {
		if (!kv.second.empty() && kv.second != kv.first) {
			record_static_output(kv.second);
		}
	}
	for (const auto& kv : by_text_) {
		if (!kv.second.empty() && kv.second != kv.first) {
			record_static_output(kv.second);
		}
	}
	return true;
}

bool TextHookTable::load_file(const char* path) {
	if (!path || !*path) return false;
	FILE* fp = std::fopen(path, "rb");
	if (!fp) return false;
	if (std::fseek(fp, 0, SEEK_END) != 0) {
		std::fclose(fp);
		return false;
	}
	long sz = std::ftell(fp);
	if (sz <= 0 || static_cast<size_t>(sz) > kMaxPayloadBytes) {
		std::fclose(fp);
		return false;
	}
	std::fseek(fp, 0, SEEK_SET);
	std::vector<uint8_t> buf(static_cast<size_t>(sz));
	size_t got = std::fread(buf.data(), 1, buf.size(), fp);
	std::fclose(fp);
	if (got != buf.size()) return false;
	return load(buf.data(), buf.size());
}

bool TextHookTable::find_exact_text(const std::string& key, std::string& out) const {
	if (key.empty() || by_text_.empty()) return false;
	auto it = by_text_.find(key);
	if (it != by_text_.end() && !it->second.empty()) {
		out = it->second;
		return true;
	}
	return false;
}

bool TextHookTable::resolve_by_id(std::string_view id, std::string& out) const {
	if (!active_ || id.empty() || by_id_.empty()) return false;
	auto it = by_id_.find(std::string(id));
	if (it != by_id_.end() && !it->second.empty()) {
		out = it->second;
		return true;
	}
	return false;
}

bool TextHookTable::resolve_speaker_core(const std::string& core, std::string& out) const {
	if (core.empty()) return false;
	std::string inner;
	if (unwrap_lenticular(core, inner)) {
		if (find_exact_text(core, out)) return true;
		auto it = speakers_.find(inner);
		if (it != speakers_.end() && !it->second.empty()) {
			out = wrap_lenticular_if_needed(it->second);
			return true;
		}
		auto it_full = speakers_.find(core);
		if (it_full != speakers_.end() && !it_full->second.empty()) {
			out = wrap_lenticular_if_needed(it_full->second);
			return true;
		}
		return false;
	}
	auto it = speakers_.find(core);
	if (it != speakers_.end() && !it->second.empty()) {
		out = it->second;
		return true;
	}
	return false;
}

bool TextHookTable::resolve_speaker(std::string_view speaker, std::string& out) const {
	if (!active_ || speaker.empty()) return false;
	std::string pre, core, suf;
	split_whitespace(std::string(speaker), pre, core, suf);
	std::string mapped;
	if (!resolve_speaker_core(core, mapped)) return false;
	out = pre + mapped + suf;
	return true;
}

bool TextHookTable::translate_utf8(std::string_view input, std::string& out) {
	if (!active_ || input.empty()) return false;
	return translate_internal(std::string(input), out, true);
}

bool TextHookTable::translate_internal(const std::string& input, std::string& out, bool allow_multiline) {
	if (!active_ || input.empty() || is_translated_output(input)) return false;

	if (find_exact_text(input, out) && out != input) {
		record_dynamic_output(out);
		return true;
	}

	std::string norm = normalize_newlines(input);
	if (norm != input && find_exact_text(norm, out) && out != input) {
		record_dynamic_output(out);
		return true;
	}

	std::string pre, core, suf;
	split_whitespace(input, pre, core, suf);
	if (core.empty() || is_translated_output(core)) return false;

	std::string mapped;
	if (find_exact_text(core, mapped) && mapped != core) {
		out = pre + mapped + suf;
		record_dynamic_output(out);
		return true;
	}

	std::string norm_core = normalize_newlines(core);
	if (norm_core != core && find_exact_text(norm_core, mapped) && mapped != norm_core) {
		out = pre + mapped + suf;
		record_dynamic_output(out);
		return true;
	}

	if (resolve_speaker_core(core, mapped) && mapped != core) {
		out = pre + mapped + suf;
		record_dynamic_output(out);
		return true;
	}

	// Leading 【Speaker】 + body split.
	if (starts_with(core, kLeftLenticular, kLenticularLen)) {
		size_t close_pos = core.find(kRightLenticular, kLenticularLen);
		if (close_pos != std::string::npos && close_pos + kLenticularLen < core.size()) {
			std::string tag = core.substr(0, close_pos + kLenticularLen);
			if (tag.find('\n') == std::string::npos) {
				std::string rest = core.substr(close_pos + kLenticularLen);
				std::string tag_out = tag;
				std::string rest_out = rest;
				bool tag_changed = resolve_speaker_core(tag, tag_out) && tag_out != tag;
				bool rest_changed = translate_internal(rest, rest_out, allow_multiline) && rest_out != rest;
				if (tag_changed || rest_changed) {
					out = pre + tag_out + rest_out + suf;
					record_dynamic_output(out);
					return true;
				}
			}
		}
	}

	// Speaker + optional spaces + 「Body」 or 『Body』 split (same line).
	size_t quote_pos = core.find(kLeftCorner);
	size_t dquote_pos = core.find(kLeftDoubleCorner);
	if (dquote_pos != std::string::npos && (quote_pos == std::string::npos || dquote_pos < quote_pos)) {
		quote_pos = dquote_pos;
	}
	if (quote_pos != std::string::npos && quote_pos > 0) {
		std::string spk_part = core.substr(0, quote_pos);
		std::string body_part = core.substr(quote_pos);
		if (spk_part.find('\n') == std::string::npos) {
			std::string spk_pre, spk_core, spk_suf;
			split_whitespace(spk_part, spk_pre, spk_core, spk_suf);
			if (!spk_core.empty()) {
				std::string spk_mapped = spk_core;
				bool spk_changed = resolve_speaker_core(spk_core, spk_mapped) && spk_mapped != spk_core;
				std::string body_mapped = body_part;
				bool body_changed = translate_internal(body_part, body_mapped, allow_multiline) && body_mapped != body_part;
				if (spk_changed || body_changed) {
					out = pre + spk_pre + spk_mapped + spk_suf + body_mapped + suf;
					record_dynamic_output(out);
					return true;
				}
			}
		}
	}

	// Multi-line fallback: translate each line independently preserving '\n'.
	if (allow_multiline && norm_core.find('\n') != std::string::npos) {
		std::string rebuilt;
		bool any_changed = false;
		size_t line_start = 0;
		while (line_start <= norm_core.size()) {
			size_t nl = norm_core.find('\n', line_start);
			std::string line = (nl == std::string::npos)
				? norm_core.substr(line_start)
				: norm_core.substr(line_start, nl - line_start);
			std::string line_out;
			if (translate_internal(line, line_out, false)) {
				rebuilt.append(line_out);
				any_changed = true;
			} else {
				rebuilt.append(line);
			}
			if (nl == std::string::npos) break;
			rebuilt.push_back('\n');
			line_start = nl + 1u;
		}
		if (any_changed) {
			out = pre + rebuilt + suf;
			record_dynamic_output(out);
			return true;
		}
	}

	return false;
}

std::u16string utf8_to_utf16(std::string_view utf8) {
	std::u16string out;
	out.reserve(utf8.size());
	const auto* s = reinterpret_cast<const uint8_t*>(utf8.data());
	size_t n = utf8.size();
	size_t i = 0;
	while (i < n) {
		uint32_t cp = 0;
		uint8_t c = s[i];
		if (c <= 0x7Fu) {
			cp = c;
			i += 1;
		} else if ((c & 0xE0u) == 0xC0u && i + 1 < n) {
			cp = ((c & 0x1Fu) << 6u) | (s[i + 1] & 0x3Fu);
			i += 2;
		} else if ((c & 0xF0u) == 0xE0u && i + 2 < n) {
			cp = ((c & 0x0Fu) << 12u) | ((s[i + 1] & 0x3Fu) << 6u) | (s[i + 2] & 0x3Fu);
			i += 3;
		} else if ((c & 0xF8u) == 0xF0u && i + 3 < n) {
			cp = ((c & 0x07u) << 18u) | ((s[i + 1] & 0x3Fu) << 12u) |
			     ((s[i + 2] & 0x3Fu) << 6u) | (s[i + 3] & 0x3Fu);
			i += 4;
		} else {
			cp = 0xFFFDu;
			i += 1;
		}
		if (cp <= 0xFFFFu) {
			out.push_back(static_cast<char16_t>(cp));
		} else {
			// System3 AGS renders BMP char16_t; map non-BMP cleanly to replacement char.
			out.push_back(static_cast<char16_t>(0xFFFDu));
		}
	}
	return out;
}

std::string utf16_to_utf8(std::u16string_view utf16) {
	std::string out;
	out.reserve(utf16.size() * 3u);
	for (char16_t ch : utf16) {
		uint32_t cp = static_cast<uint32_t>(ch);
		if (cp <= 0x7Fu) {
			out.push_back(static_cast<char>(cp));
		} else if (cp <= 0x7FFu) {
			out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		} else {
			out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
	}
	return out;
}

} // namespace retrom
