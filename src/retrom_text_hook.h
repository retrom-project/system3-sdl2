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

#ifndef SYSTEM3_RETROM_TEXT_HOOK_H_
#define SYSTEM3_RETROM_TEXT_HOOK_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace retrom {

constexpr const char kTextHookMagic[8] = {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'};
constexpr uint32_t kTextHookVersion = 1u;
constexpr uint32_t kTextHookFlagFontPriority = 1u << 0;

class TextHookTable {
 public:
	bool load(const uint8_t* data, size_t size);
	bool load_file(const char* path);
	void clear();

	bool is_active() const { return active_; }
	bool font_priority() const { return active_ && font_priority_; }
	bool has_mappings() const {
		return active_ && (!speakers_.empty() || !by_id_.empty() || !by_text_.empty());
	}

	size_t speaker_count() const { return speakers_.size(); }
	size_t by_id_count() const { return by_id_.size(); }
	size_t by_text_count() const { return by_text_.size(); }

	bool resolve_by_id(std::string_view id, std::string& out) const;
	bool resolve_speaker(std::string_view speaker, std::string& out) const;
	bool translate_utf8(std::string_view input, std::string& out);
	bool is_translated_output(std::string_view input) const;

	static TextHookTable& global();

 private:
	bool active_ = false;
	bool font_priority_ = false;
	std::unordered_map<std::string, std::string> speakers_;
	std::unordered_map<std::string, std::string> by_id_;
	std::unordered_map<std::string, std::string> by_text_;
	std::unordered_set<std::string> translated_outputs_;
	size_t dynamic_recorded_ = 0;

	void record_static_output(const std::string& val);
	void record_dynamic_output(const std::string& val);
	bool find_exact_text(const std::string& key, std::string& out) const;
	bool resolve_speaker_core(const std::string& core, std::string& out) const;
	bool translate_internal(const std::string& input, std::string& out, bool allow_multiline);
};

std::u16string utf8_to_utf16(std::string_view utf8);
std::string utf16_to_utf8(std::u16string_view utf16);

} // namespace retrom

#endif // SYSTEM3_RETROM_TEXT_HOOK_H_
