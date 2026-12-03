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

#ifdef __EMSCRIPTEN__

#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>
#include <emscripten.h>
#include <emscripten/html5.h>
#include <emscripten/threading.h>

#include "retrom_host.h"
#include "retrom_wasmfs.h"

static _Atomic int32_t g_host_paused = 0;
static _Atomic int32_t g_host_shutdown = 0;
static _Atomic uint32_t g_frame_count = 0;

static _Atomic int32_t g_dialog_state = 0; /* 0=idle, 1=pending, 2=resolved, -1=aborted */
static _Atomic int32_t g_dialog_result = 0;

static _Atomic int32_t g_text_dialog_state = 0; /* 0=idle, 1=pending, 2=accepted, 3=cancelled, -1=aborted */
static char g_text_dialog_buf[1024];

static _Atomic uint32_t g_gamepad_live = 0;
static _Atomic uint32_t g_gamepad_latched = 0;
static uint32_t g_gamepad_prev = 0;

static _Atomic uint32_t g_dom_mouse_seq = 0;
static _Atomic uint32_t g_dom_mouse_xy = 0;
static uint32_t g_dom_mouse_seen = 0;

static _Atomic int32_t g_screenshot_state = 0; /* 0=idle, 1=requested, 2=ready, -1=failed */
static uint8_t *g_screenshot_rgba = NULL;
static int g_screenshot_w = 0;
static int g_screenshot_h = 0;

EMSCRIPTEN_KEEPALIVE
void retrom_set_paused(int paused)
{
	int32_t next = paused ? 1 : 0;
	atomic_store_explicit(&g_host_paused, next, memory_order_release);
	if (!next) {
		emscripten_futex_wake((volatile void *)&g_host_paused, INT_MAX);
	}
}

EMSCRIPTEN_KEEPALIVE
void retrom_request_shutdown(void)
{
	atomic_store_explicit(&g_host_shutdown, 1, memory_order_release);
	atomic_store_explicit(&g_host_paused, 0, memory_order_release);
	emscripten_futex_wake((volatile void *)&g_host_paused, INT_MAX);

	if (atomic_load_explicit(&g_dialog_state, memory_order_acquire) == 1) {
		atomic_store_explicit(&g_dialog_result, 0, memory_order_release);
		atomic_store_explicit(&g_dialog_state, -1, memory_order_release);
		emscripten_futex_wake((volatile void *)&g_dialog_state, INT_MAX);
	}

	if (atomic_load_explicit(&g_text_dialog_state, memory_order_acquire) == 1) {
		g_text_dialog_buf[0] = '\0';
		atomic_store_explicit(&g_text_dialog_state, -1, memory_order_release);
		emscripten_futex_wake((volatile void *)&g_text_dialog_state, INT_MAX);
	}

	retrom_content_abort();

	SDL_Event ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = SDL_QUIT;
	SDL_PushEvent(&ev);
}

bool retrom_is_paused(void)
{
	return atomic_load_explicit(&g_host_paused, memory_order_acquire) != 0;
}

bool retrom_is_shutting_down(void)
{
	return atomic_load_explicit(&g_host_shutdown, memory_order_acquire) != 0;
}

void retrom_fulfill_screenshot_if_requested(void)
{
	if (atomic_load_explicit(&g_screenshot_state, memory_order_acquire) != 1)
		return;

	free(g_screenshot_rgba);
	g_screenshot_rgba = NULL;
	g_screenshot_w = 0;
	g_screenshot_h = 0;

	retrom_capture_main_surface(&g_screenshot_rgba, &g_screenshot_w, &g_screenshot_h);
	if (g_screenshot_rgba && g_screenshot_w > 0 && g_screenshot_h > 0) {
		atomic_store_explicit(&g_screenshot_state, 2, memory_order_release);
	} else {
		atomic_store_explicit(&g_screenshot_state, -1, memory_order_release);
	}
}

bool retrom_check_pause_or_shutdown(void)
{
	if (atomic_load_explicit(&g_host_shutdown, memory_order_acquire))
		return true;

	while (atomic_load_explicit(&g_host_paused, memory_order_acquire) &&
	       !atomic_load_explicit(&g_host_shutdown, memory_order_acquire)) {
		retrom_fulfill_screenshot_if_requested();
		emscripten_futex_wait((volatile void *)&g_host_paused, 1, 25.0);
	}

	return atomic_load_explicit(&g_host_shutdown, memory_order_acquire) != 0;
}

void retrom_sleep_ms(int ms)
{
	if (ms <= 0) {
		retrom_check_pause_or_shutdown();
		return;
	}
	int remaining = ms;
	while (remaining > 0) {
		if (retrom_check_pause_or_shutdown())
			return;
		int slice = remaining > 16 ? 16 : remaining;
		SDL_Delay((Uint32)slice);
		remaining -= slice;
	}
}

EMSCRIPTEN_KEEPALIVE
void retrom_remove_event_listeners(void)
{
	emscripten_html5_remove_all_event_listeners();
}

void retrom_notify_exit(int code)
{
	retrom_save_flush_all();
	/* Remove all HTML5 event listeners on the main browser thread synchronously
	 * before the pthread exits so pending DOM events cannot proxy to a dead thread. */
	MAIN_THREAD_EM_ASM({
		if (typeof _retrom_remove_event_listeners === "function") {
			_retrom_remove_event_listeners();
		}
		if (Module.shell && Module.shell.on_exit) {
			Module.shell.on_exit($0);
		}
	}, code);
}

void retrom_notify_size(int width, int height)
{
	MAIN_THREAD_ASYNC_EM_ASM({
		if (Module.shell && Module.shell.on_size) {
			Module.shell.on_size($0, $1);
		}
	}, width, height);
}

void retrom_notify_ready(void)
{
	MAIN_THREAD_ASYNC_EM_ASM({
		if (Module.shell && Module.shell.on_ready) {
			Module.shell.on_ready();
		}
	});
}

void retrom_notify_error(const char *message_utf8)
{
	char *msg_copy = strdup(message_utf8 ? message_utf8 : "system3 error");
	if (!msg_copy)
		return;
	MAIN_THREAD_ASYNC_EM_ASM({
		const msg = UTF8ToString($0);
		_free($0);
		if (Module.shell && Module.shell.on_error) {
			Module.shell.on_error(msg);
		}
	}, msg_copy);
}

void retrom_on_frame_presented(void)
{
	uint32_t next = atomic_fetch_add_explicit(&g_frame_count, 1, memory_order_relaxed) + 1;
	if (next == 1) {
		retrom_notify_ready();
	}
	retrom_fulfill_screenshot_if_requested();
}

EMSCRIPTEN_KEEPALIVE
uint32_t retrom_get_frame_count(void)
{
	return atomic_load_explicit(&g_frame_count, memory_order_relaxed);
}

EMSCRIPTEN_KEEPALIVE
void retrom_set_gamepad_mask(uint32_t mask)
{
	uint32_t clean = mask & 0xffu;
	uint32_t rising = clean & ~g_gamepad_prev;
	g_gamepad_prev = clean;
	atomic_store_explicit(&g_gamepad_live, clean, memory_order_release);
	if (rising) {
		atomic_fetch_or_explicit(&g_gamepad_latched, rising, memory_order_acq_rel);
	}
}

uint32_t retrom_get_gamepad_live_mask(void)
{
	return atomic_load_explicit(&g_gamepad_live, memory_order_acquire);
}

uint32_t retrom_consume_gamepad_latched_mask(void)
{
	return atomic_exchange_explicit(&g_gamepad_latched, 0, memory_order_acq_rel);
}

EMSCRIPTEN_KEEPALIVE
void retrom_set_dom_mouse_norm(uint32_t nx16, uint32_t ny16)
{
	uint32_t packed = ((nx16 & 0xffffu) << 16) | (ny16 & 0xffffu);
	atomic_store_explicit(&g_dom_mouse_xy, packed, memory_order_relaxed);
	atomic_fetch_add_explicit(&g_dom_mouse_seq, 1, memory_order_release);
}

bool retrom_consume_dom_mouse_norm(uint32_t *out_nx16, uint32_t *out_ny16)
{
	uint32_t seq = atomic_load_explicit(&g_dom_mouse_seq, memory_order_acquire);
	if (seq == g_dom_mouse_seen)
		return false;
	g_dom_mouse_seen = seq;
	uint32_t packed = atomic_load_explicit(&g_dom_mouse_xy, memory_order_relaxed);
	if (out_nx16)
		*out_nx16 = (packed >> 16) & 0xffffu;
	if (out_ny16)
		*out_ny16 = packed & 0xffffu;
	return true;
}

EMSCRIPTEN_KEEPALIVE
void retrom_dialog_resolve(int result)
{
	atomic_store_explicit(&g_dialog_result, (int32_t)result, memory_order_release);
	atomic_store_explicit(&g_dialog_state, 2, memory_order_release);
	emscripten_futex_wake((volatile void *)&g_dialog_state, INT_MAX);
}

int retrom_show_dialog(enum retrom_dialog_kind kind, const char *title_utf8, const char *message_utf8)
{
	if (retrom_is_shutting_down())
		return 0;

	char *title_copy = strdup(title_utf8 ? title_utf8 : "system3");
	char *msg_copy = strdup(message_utf8 ? message_utf8 : "");

	atomic_store_explicit(&g_dialog_result, 0, memory_order_release);
	atomic_store_explicit(&g_dialog_state, 1, memory_order_release);

	MAIN_THREAD_ASYNC_EM_ASM({
		const title = UTF8ToString($1);
		const msg = UTF8ToString($2);
		_free($1);
		_free($2);
		if (Module.shell && Module.shell.show_dialog) {
			Module.shell.show_dialog($0, title, msg);
		} else {
			_retrom_dialog_resolve(0);
		}
	}, (int)kind, title_copy, msg_copy);

	while (atomic_load_explicit(&g_dialog_state, memory_order_acquire) == 1 &&
	       !atomic_load_explicit(&g_host_shutdown, memory_order_acquire)) {
		emscripten_futex_wait((volatile void *)&g_dialog_state, 1, 50.0);
	}

	int result = (int)atomic_load_explicit(&g_dialog_result, memory_order_acquire);
	atomic_store_explicit(&g_dialog_state, 0, memory_order_release);
	return result;
}

EMSCRIPTEN_KEEPALIVE
void retrom_text_dialog_resolve(int accepted, const char *value_utf8)
{
	if (accepted && value_utf8) {
		size_t len = strlen(value_utf8);
		if (len >= sizeof(g_text_dialog_buf)) {
			len = sizeof(g_text_dialog_buf) - 1;
		}
		memcpy(g_text_dialog_buf, value_utf8, len);
		g_text_dialog_buf[len] = '\0';
		atomic_store_explicit(&g_text_dialog_state, 2, memory_order_release);
	} else {
		g_text_dialog_buf[0] = '\0';
		atomic_store_explicit(&g_text_dialog_state, 3, memory_order_release);
	}
	emscripten_futex_wake((volatile void *)&g_text_dialog_state, INT_MAX);
}

bool retrom_show_text_dialog(const char *title_utf8, const char *initial_utf8, int max_len,
                             char *out_utf8, size_t out_cap)
{
	if (retrom_is_shutting_down() || !out_utf8 || out_cap == 0)
		return false;

	char *title_copy = strdup(title_utf8 ? title_utf8 : "Text Input");
	char *init_copy = strdup(initial_utf8 ? initial_utf8 : "");

	g_text_dialog_buf[0] = '\0';
	atomic_store_explicit(&g_text_dialog_state, 1, memory_order_release);

	MAIN_THREAD_ASYNC_EM_ASM({
		const title = UTF8ToString($0);
		const initial = UTF8ToString($1);
		_free($0);
		_free($1);
		if (Module.shell && Module.shell.show_text_dialog) {
			Module.shell.show_text_dialog(title, initial, $2 | 0);
		} else {
			_retrom_text_dialog_resolve(0, 0);
		}
	}, title_copy, init_copy, max_len);

	while (atomic_load_explicit(&g_text_dialog_state, memory_order_acquire) == 1 &&
	       !atomic_load_explicit(&g_host_shutdown, memory_order_acquire)) {
		emscripten_futex_wait((volatile void *)&g_text_dialog_state, 1, 50.0);
	}

	int32_t final_state = atomic_load_explicit(&g_text_dialog_state, memory_order_acquire);
	bool accepted = (final_state == 2);
	if (accepted) {
		size_t len = strlen(g_text_dialog_buf);
		if (len >= out_cap) {
			len = out_cap - 1;
		}
		memcpy(out_utf8, g_text_dialog_buf, len);
		out_utf8[len] = '\0';
	}
	atomic_store_explicit(&g_text_dialog_state, 0, memory_order_release);
	return accepted;
}

EMSCRIPTEN_KEEPALIVE
void retrom_host_request_screenshot(void)
{
	atomic_store_explicit(&g_screenshot_state, 1, memory_order_release);
}

EMSCRIPTEN_KEEPALIVE
int retrom_host_get_screenshot_status(void)
{
	return (int)atomic_load_explicit(&g_screenshot_state, memory_order_acquire);
}

EMSCRIPTEN_KEEPALIVE
uint8_t *retrom_host_get_screenshot_ptr(void)
{
	return g_screenshot_rgba;
}

EMSCRIPTEN_KEEPALIVE
int retrom_host_get_screenshot_width(void)
{
	return g_screenshot_w;
}

EMSCRIPTEN_KEEPALIVE
int retrom_host_get_screenshot_height(void)
{
	return g_screenshot_h;
}

EMSCRIPTEN_KEEPALIVE
void retrom_host_free_screenshot(void)
{
	if (atomic_load_explicit(&g_screenshot_state, memory_order_acquire) != 1) {
		free(g_screenshot_rgba);
		g_screenshot_rgba = NULL;
		g_screenshot_w = 0;
		g_screenshot_h = 0;
		atomic_store_explicit(&g_screenshot_state, 0, memory_order_release);
	}
}

/* Override SDL2's SDL_assert.c so Emscripten's stock libSDL2.a never pulls in
 * SDL_PromptAssertion (which invokes native window.prompt()). */
static SDL_assert_state SDLCALL retrom_default_assertion_handler(const SDL_assert_data *data, void *userdata)
{
	(void)userdata;
	if (data) {
		SDL_LogError(SDL_LOG_CATEGORY_ASSERT, "SDL assertion ignored: %s (%s:%d %s)",
		             data->condition ? data->condition : "",
		             data->filename ? data->filename : "",
		             data->linenum,
		             data->function ? data->function : "");
	}
	return SDL_ASSERTION_IGNORE;
}

static SDL_AssertionHandler g_retrom_assert_handler = retrom_default_assertion_handler;
static void *g_retrom_assert_userdata = NULL;

SDL_assert_state SDL_ReportAssertion(SDL_assert_data *data, const char *func, const char *file, int line)
{
	if (data) {
		if (!data->function) data->function = func;
		if (!data->filename) data->filename = file;
		if (!data->linenum) data->linenum = line;
		data->trigger_count++;
		if (data->always_ignore) {
			return SDL_ASSERTION_ALWAYS_IGNORE;
		}
	}
	return g_retrom_assert_handler(data, g_retrom_assert_userdata);
}

void SDL_AssertionsQuit(void)
{
}

void SDL_SetAssertionHandler(SDL_AssertionHandler handler, void *userdata)
{
	g_retrom_assert_handler = handler ? handler : retrom_default_assertion_handler;
	g_retrom_assert_userdata = handler ? userdata : NULL;
}

SDL_AssertionHandler SDL_GetDefaultAssertionHandler(void)
{
	return retrom_default_assertion_handler;
}

SDL_AssertionHandler SDL_GetAssertionHandler(void **userdata)
{
	if (userdata) {
		*userdata = g_retrom_assert_userdata;
	}
	return g_retrom_assert_handler;
}

const SDL_assert_data *SDL_GetAssertionReport(void)
{
	return NULL;
}

void SDL_ResetAssertionReport(void)
{
}

#endif /* __EMSCRIPTEN__ */
