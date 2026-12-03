#include <stdio.h>
#include <string.h>
#include "nact.h"
#include "encoding.h"
#include "msgskip.h"
#include "retrom_host.h"
#include <emscripten.h>

namespace {

enum CustomEventCode {
	SET_MESSAGESKIP_MODE,
	SET_MESSAGESKIP_FLAGS,
	SYNC_MESSAGESKIP_FILE,
};

Uint32 custom_event_type = static_cast<Uint32>(-1);

} // namespace

void NACT::text_dialog()
{
	if (tvar_index < 1 || tvar_index > MAX_STRVAR)
		return;

	char buf[512] = {};
	std::string oldstr = encoding->toUtf8(tvar[tvar_index - 1]);
	if (retrom_show_text_dialog("Text Input", oldstr.c_str(), tvar_maxlen, buf, sizeof(buf))) {
		tvar[tvar_index - 1] = encoding->fromUtf8(buf);
	}
}

void NACT::platform_initialize()
{
	mouse_move_enabled = false;
	if (custom_event_type == static_cast<Uint32>(-1)) {
		custom_event_type = SDL_RegisterEvents(1);
	}
}

void NACT::platform_finalize()
{
}

void NACT::trace(const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	vfprintf(stdout, format, ap);
	va_end(ap);
}

void NACT::set_skip_menu_state(bool enabled, bool checked)
{
	(void)enabled;
	(void)checked;
}

bool NACT::handle_platform_event(const SDL_Event& e)
{
	if (e.type != custom_event_type)
		return false;
	switch (e.user.code) {
	case SET_MESSAGESKIP_MODE:
		msgskip->activate(static_cast<bool>(e.user.data1));
		break;
	case SET_MESSAGESKIP_FLAGS:
		msgskip->set_flags(reinterpret_cast<uintptr_t>(e.user.data1),
						   reinterpret_cast<uintptr_t>(e.user.data2));
		break;
	case SYNC_MESSAGESKIP_FILE:
		msgskip->write_to_file();
		break;
	}
	return true;
}

extern "C" {

EMSCRIPTEN_KEEPALIVE
void msgskip_activate(int enable) {
	if (custom_event_type == static_cast<Uint32>(-1))
		return;
	SDL_Event event;
	memset(&event, 0, sizeof(event));
	event.type = custom_event_type;
	event.user.code = SET_MESSAGESKIP_MODE;
	event.user.data1 = reinterpret_cast<void*>(static_cast<uintptr_t>(enable));
	SDL_PushEvent(&event);
}

EMSCRIPTEN_KEEPALIVE
void msgskip_setFlags(unsigned flags, unsigned mask) {
	if (custom_event_type == static_cast<Uint32>(-1) || !SDL_WasInit(SDL_INIT_EVENTS))
		return;
	SDL_Event event;
	memset(&event, 0, sizeof(event));
	event.type = custom_event_type;
	event.user.code = SET_MESSAGESKIP_FLAGS;
	event.user.data1 = reinterpret_cast<void*>(static_cast<uintptr_t>(flags));
	event.user.data2 = reinterpret_cast<void*>(static_cast<uintptr_t>(mask));
	SDL_PushEvent(&event);
}

EMSCRIPTEN_KEEPALIVE
void msgskip_syncFile() {
	if (custom_event_type == static_cast<Uint32>(-1))
		return;
	SDL_Event event;
	memset(&event, 0, sizeof(event));
	event.type = custom_event_type;
	event.user.code = SYNC_MESSAGESKIP_FILE;
	SDL_PushEvent(&event);
}

} // extern "C"
