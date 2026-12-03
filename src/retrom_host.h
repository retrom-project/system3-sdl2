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

#ifndef SYSTEM3_RETROM_HOST_H
#define SYSTEM3_RETROM_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum retrom_dialog_kind {
	RETROM_DIALOG_INFO = 0,
	RETROM_DIALOG_OK_CANCEL = 1,
	RETROM_DIALOG_QUIT_CANCEL = 2,
	RETROM_DIALOG_ERROR = 3,
};

#ifdef __EMSCRIPTEN__

/* Lifecycle / pause / shutdown */
void retrom_set_paused(int paused);
void retrom_request_shutdown(void);
void retrom_remove_event_listeners(void);
bool retrom_is_paused(void);
bool retrom_is_shutting_down(void);
bool retrom_check_pause_or_shutdown(void);
void retrom_sleep_ms(int ms);
void retrom_notify_exit(int code);
void retrom_notify_size(int width, int height);
void retrom_notify_ready(void);
void retrom_notify_error(const char *message_utf8);

/* Frame counter */
void retrom_on_frame_presented(void);
uint32_t retrom_get_frame_count(void);

/* Standard Gamepad & synthetic mouse bridge (atomic, lock-free) */
void retrom_set_gamepad_mask(uint32_t mask);
uint32_t retrom_get_gamepad_live_mask(void);
uint32_t retrom_consume_gamepad_latched_mask(void);
void retrom_set_dom_mouse_norm(uint32_t nx16, uint32_t ny16);
bool retrom_consume_dom_mouse_norm(uint32_t *out_nx16, uint32_t *out_ny16);

/* Custom in-page dialogs (replaces all SDL_Show*MessageBox & window.alert/confirm/prompt) */
int retrom_show_dialog(enum retrom_dialog_kind kind, const char *title_utf8, const char *message_utf8);
void retrom_dialog_resolve(int result);
bool retrom_show_text_dialog(const char *title_utf8, const char *initial_utf8, int max_len,
                             char *out_utf8, size_t out_cap);
void retrom_text_dialog_resolve(int accepted, const char *value_utf8);

/* Screenshot capture on the game pthread (works both running and paused) */
void retrom_host_request_screenshot(void);
int retrom_host_get_screenshot_status(void);
uint8_t *retrom_host_get_screenshot_ptr(void);
int retrom_host_get_screenshot_width(void);
int retrom_host_get_screenshot_height(void);
void retrom_host_free_screenshot(void);
void retrom_fulfill_screenshot_if_requested(void);
void retrom_capture_main_surface(uint8_t **out_rgba, int *out_w, int *out_h);

#endif /* __EMSCRIPTEN__ */

#ifdef __cplusplus
}
#endif

#endif /* SYSTEM3_RETROM_HOST_H */
