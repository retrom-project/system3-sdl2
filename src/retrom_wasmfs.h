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

#ifndef SYSTEM3_RETROM_WASMFS_H
#define SYSTEM3_RETROM_WASMFS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __EMSCRIPTEN__

/* Called from JS before main() runs on the worker pthread */
void *retrom_content_init_shared(void);
void *retrom_content_data_ptr(void);
void retrom_content_add_file(const char *rel_path, uint32_t size_lo, uint32_t size_hi);
void retrom_save_seed_file(const char *rel_path, const uint8_t *data, uint32_t len);
void retrom_set_font_bytes(const uint8_t *data, uint32_t len);
void retrom_set_cjk_font_bytes(const uint8_t *data, uint32_t len);
void retrom_set_text_hook_bytes(const uint8_t *data, uint32_t len);

/* Called from worker pthread */
void retrom_wasmfs_init(void);
void retrom_save_flush_all(void);
void retrom_content_abort(void);
const char *retrom_get_cjk_font_path(void);

#endif /* __EMSCRIPTEN__ */

#ifdef __cplusplus
}
#endif

#endif /* SYSTEM3_RETROM_WASMFS_H */
