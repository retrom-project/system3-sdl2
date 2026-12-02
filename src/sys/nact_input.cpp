/*
	ALICE SOFT SYSTEM 3 for Win32

	[ NACT - input ]
*/

#ifdef _WIN32
#include <windows.h>
#undef ERROR
#endif
#include "nact.h"
#include "ags.h"
#include "texthook.h"
#include "debugger/debugger.h"
#ifdef __EMSCRIPTEN__
#include "retrom_host.h"
#endif

enum TouchState {
	TOUCH_NONE,
	TOUCH_LBUTTON,
	TOUCH_RBUTTON,
};

extern SDL_Window* g_window;
extern SDL_Renderer* g_renderer;
static int mousex, mousey, wheel;
static TouchState touch_state = TOUCH_NONE;
static uint8 latched_keys = 0;

namespace {

uint8 scancode_to_mask(SDL_Scancode sc)
{
	switch (sc) {
	case SDL_SCANCODE_UP:
	case SDL_SCANCODE_KP_8:
		return 0x01;
	case SDL_SCANCODE_DOWN:
	case SDL_SCANCODE_KP_2:
		return 0x02;
	case SDL_SCANCODE_LEFT:
	case SDL_SCANCODE_KP_4:
		return 0x04;
	case SDL_SCANCODE_RIGHT:
	case SDL_SCANCODE_KP_6:
		return 0x08;
	case SDL_SCANCODE_RETURN:
		return 0x10;
	case SDL_SCANCODE_SPACE:
		return 0x20;
	case SDL_SCANCODE_ESCAPE:
		return 0x40;
	case SDL_SCANCODE_TAB:
		return 0x80;
	default:
		return 0;
	}
}

uint8 gamepad_button_to_mask(int button)
{
	switch (button) {
	case sdl::GAMEPAD_BUTTON_DPAD_UP:
		return 0x01;
	case sdl::GAMEPAD_BUTTON_DPAD_DOWN:
		return 0x02;
	case sdl::GAMEPAD_BUTTON_DPAD_LEFT:
		return 0x04;
	case sdl::GAMEPAD_BUTTON_DPAD_RIGHT:
		return 0x08;
	case sdl::GAMEPAD_BUTTON_SOUTH:
		return 0x10;
	case sdl::GAMEPAD_BUTTON_EAST:
		return 0x20;
	case sdl::GAMEPAD_BUTTON_WEST:
		return 0x40;
	case sdl::GAMEPAD_BUTTON_NORTH:
		return 0x80;
	default:
		return 0;
	}
}

} // namespace

void NACT::handle_event(SDL_Event e)
{
	if (handle_platform_event(e))
		return;

	switch (e.type) {
	case sdl::EVENT_QUIT:
#ifdef __EMSCRIPTEN__
		if (retrom_is_shutting_down()) {
			quit(0);
			break;
		}
#endif
		show_quit_dialog();
		break;

#if SYSTEM3_SDL_VERSION == 2
	case SDL_KEYDOWN:
		if (!e.key.repeat) {
			latched_keys |= scancode_to_mask(sdl::GetKeyScancode(e.key));
		}
		break;

	case SDL_MOUSEBUTTONDOWN: {
		float render_x, render_y;
		sdl::RenderCoordinatesFromWindow(g_renderer, e.button.x, e.button.y,
			&render_x, &render_y);
		if (ags->window_width > 0 && ags->window_height > 0) {
			mousex = static_cast<int>(render_x * ags->screen_width / ags->window_width);
			mousey = static_cast<int>(render_y * ags->screen_height / ags->window_height);
		}
		if (e.button.button == SDL_BUTTON_LEFT)
			latched_keys |= 0x10;
		else if (e.button.button == SDL_BUTTON_RIGHT)
			latched_keys |= 0x20;
		break;
	}

	case SDL_CONTROLLERDEVICEADDED:
		if (!sdl_gamecontroller && SDL_IsGameController(e.cdevice.which)) {
			sdl_gamecontroller = SDL_GameControllerOpen(e.cdevice.which);
		}
		break;

	case SDL_CONTROLLERDEVICEREMOVED:
		if (sdl_gamecontroller &&
		    SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(sdl_gamecontroller)) == e.cdevice.which) {
			SDL_GameControllerClose(sdl_gamecontroller);
			sdl_gamecontroller = NULL;
		}
		break;

	case SDL_CONTROLLERBUTTONDOWN:
		latched_keys |= gamepad_button_to_mask(e.cbutton.button);
		break;
#else
	case SDL_EVENT_KEY_DOWN:
		if (!e.key.repeat) {
			latched_keys |= scancode_to_mask(sdl::GetKeyScancode(e.key));
		}
		break;

	case SDL_EVENT_MOUSE_BUTTON_DOWN: {
		float render_x, render_y;
		sdl::RenderCoordinatesFromWindow(g_renderer, e.button.x, e.button.y,
			&render_x, &render_y);
		if (ags->window_width > 0 && ags->window_height > 0) {
			mousex = static_cast<int>(render_x * ags->screen_width / ags->window_width);
			mousey = static_cast<int>(render_y * ags->screen_height / ags->window_height);
		}
		if (e.button.button == SDL_BUTTON_LEFT)
			latched_keys |= 0x10;
		else if (e.button.button == SDL_BUTTON_RIGHT)
			latched_keys |= 0x20;
		break;
	}
#endif

#ifdef __ANDROID__
	case sdl::EVENT_KEY_UP:
		if (sdl::GetKeyScancode(e.key) == SDL_SCANCODE_AC_BACK) {
			show_quit_dialog();
		}
		break;
#endif

	case sdl::EVENT_MOUSE_MOTION: {
		float render_x, render_y;
		sdl::RenderCoordinatesFromWindow(g_renderer, e.motion.x, e.motion.y,
			&render_x, &render_y);
		mousex = render_x * ags->screen_width / ags->window_width;
		mousey = render_y * ags->screen_height / ags->window_height;
		break;
	}

	case sdl::EVENT_MOUSE_WHEEL:
		wheel += e.wheel.y * (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1);
		break;

	case sdl::EVENT_FINGER_DOWN:
	case sdl::EVENT_FINGER_UP:
	case sdl::EVENT_FINGER_MOTION:
		mousex = e.tfinger.x * ags->screen_width;
		mousey = e.tfinger.y * ags->screen_height;
		switch (sdl::GetNumTouchFingers(sdl::GetTouchID(e.tfinger))) {
		case 0:
			touch_state = TOUCH_NONE;
			break;
		case 1:
			// A touch outside of the viewport (SDL clamps it to 0.0-1.0) is
			// a right-click.
			if (e.tfinger.x == 0.0f || e.tfinger.x == 1.0f ||
				e.tfinger.y == 0.0f || e.tfinger.y == 1.0f) {
				touch_state = TOUCH_RBUTTON;
				if (e.type == sdl::EVENT_FINGER_DOWN)
					latched_keys |= 0x20;
			} else {
				touch_state = TOUCH_LBUTTON;
				if (e.type == sdl::EVENT_FINGER_DOWN)
					latched_keys |= 0x10;
			}
			break;
		case 2:
			// Two-finger touch is a right-click.
			touch_state = TOUCH_RBUTTON;
			if (e.type == sdl::EVENT_FINGER_DOWN)
				latched_keys |= 0x20;
			break;
		}
		break;

	default:
#ifdef ENABLE_DEBUGGER
		if (e.type == sdl_custom_event_type) {
			switch (e.user.code) {
			case DEBUGGER_COMMAND:
				g_debugger->post_command(e.user.data1);
				break;
			}
		}
#endif
		break;
	}
}

void NACT::pump_events()
{
#ifdef __EMSCRIPTEN__
	uint32_t nx16 = 0, ny16 = 0;
	if (retrom_consume_dom_mouse_norm(&nx16, &ny16) && ags) {
		mousex = static_cast<int>((static_cast<uint64_t>(nx16) * static_cast<uint64_t>(ags->screen_width)) / 65535u);
		mousey = static_cast<int>((static_cast<uint64_t>(ny16) * static_cast<uint64_t>(ags->screen_height)) / 65535u);
	}
#endif
	SDL_Event e;
	while (SDL_PollEvent(&e)) {
		handle_event(std::move(e));
	}
}

void NACT::process_next_event()
{
	SDL_Event e;
	SDL_WaitEvent(&e);
	handle_event(std::move(e));
}

uint8 NACT::get_live_key()
{
	uint8 val = 0;

	pump_events();

	// キーボード＆マウス
	const auto* key = SDL_GetKeyboardState(NULL);
	Uint32 mouse = SDL_GetMouseState(NULL, NULL);

	if(key[SDL_SCANCODE_UP    ] || key[SDL_SCANCODE_KP_8 ] ) val |= 0x01;
	if(key[SDL_SCANCODE_DOWN  ] || key[SDL_SCANCODE_KP_2 ] ) val |= 0x02;
	if(key[SDL_SCANCODE_LEFT  ] || key[SDL_SCANCODE_KP_4 ] ) val |= 0x04;
	if(key[SDL_SCANCODE_RIGHT ] || key[SDL_SCANCODE_KP_6 ] ) val |= 0x08;
	if(key[SDL_SCANCODE_RETURN] || mouse & SDL_BUTTON_LMASK || touch_state == TOUCH_LBUTTON) val |= 0x10;
	if(key[SDL_SCANCODE_SPACE ] || mouse & SDL_BUTTON_RMASK || touch_state == TOUCH_RBUTTON) val |= 0x20;
	if(key[SDL_SCANCODE_ESCAPE]                            ) val |= 0x40;
	if(key[SDL_SCANCODE_TAB   ]                            ) val |= 0x80;

	// マウス移動で方向入力はサポートしない

	if(sdl_gamecontroller) {
		if(sdl::GetGamepadButton(sdl_gamecontroller, sdl::GAMEPAD_BUTTON_DPAD_UP) || sdl::GetGamepadAxis(sdl_gamecontroller, sdl::GAMEPAD_AXIS_LEFTY) <= -8000) val |= 0x01;
		if(sdl::GetGamepadButton(sdl_gamecontroller, sdl::GAMEPAD_BUTTON_DPAD_DOWN) || sdl::GetGamepadAxis(sdl_gamecontroller, sdl::GAMEPAD_AXIS_LEFTY) >= 8000) val |= 0x02;
		if(sdl::GetGamepadButton(sdl_gamecontroller, sdl::GAMEPAD_BUTTON_DPAD_LEFT) || sdl::GetGamepadAxis(sdl_gamecontroller, sdl::GAMEPAD_AXIS_LEFTX) <= -8000) val |= 0x04;
		if(sdl::GetGamepadButton(sdl_gamecontroller, sdl::GAMEPAD_BUTTON_DPAD_RIGHT) || sdl::GetGamepadAxis(sdl_gamecontroller, sdl::GAMEPAD_AXIS_LEFTX) >= 8000) val |= 0x08;
		if(sdl::GetGamepadButton(sdl_gamecontroller, sdl::GAMEPAD_BUTTON_SOUTH)) val |= 0x10;
		if(sdl::GetGamepadButton(sdl_gamecontroller, sdl::GAMEPAD_BUTTON_EAST)) val |= 0x20;
		if(sdl::GetGamepadButton(sdl_gamecontroller, sdl::GAMEPAD_BUTTON_WEST)) val |= 0x40;
		if(sdl::GetGamepadButton(sdl_gamecontroller, sdl::GAMEPAD_BUTTON_NORTH)) val |= 0x80;
	}

#ifdef __EMSCRIPTEN__
	val |= static_cast<uint8>(retrom_get_gamepad_live_mask());
#endif

	return val;
}

uint8 NACT::get_key(bool notify_texthook)
{
	if (notify_texthook)
		texthook_keywait();

	uint8 val = get_live_key();
	val |= latched_keys;
	latched_keys = 0;
#ifdef __EMSCRIPTEN__
	val |= static_cast<uint8>(retrom_consume_gamepad_latched_mask());
#endif
	return val;
}

void NACT::wait_key_release(uint8_t mask) {
	while (!terminate && (get_live_key() & mask))
		sys_sleep(16);
}

void NACT::get_cursor(int* x, int* y)
{
	pump_events();
	*x = mousex;
	*y = mousey;
}

void NACT::set_cursor(int x, int y)
{
	if (!mouse_move_enabled)
		return;
	sdl::RenderCoordinatesToWindow(g_renderer, g_window, &x, &y);
	SDL_WarpMouseInWindow(g_window, x, y);
}

int NACT::get_wheel()
{
	int val = wheel;
	wheel = 0;
	return val;
}

void NACT::show_quit_dialog()
{
#ifdef __EMSCRIPTEN__
	if (retrom_is_shutting_down()) {
		quit(0);
		return;
	}
	int buttonid = retrom_show_dialog(
		RETROM_DIALOG_QUIT_CANCEL,
		"System3",
		"Quit game?\nAny unsaved progress will be lost.");
	if (buttonid == 1) {
		quit(0);
	}
#else
	const SDL_MessageBoxButtonData buttons[] = {
		{ SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Quit" },
		{ SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel" },
	};
	const SDL_MessageBoxData messagebox_data = {
		SDL_MESSAGEBOX_INFORMATION,
		g_window,
		"System3",
		"Quit game?\nAny unsaved progress will be lost.",
		SDL_arraysize(buttons),
		buttons,
	};
	int buttonid = 0;
	if (!sdl::ShowMessageBox(&messagebox_data, &buttonid)) {
		WARNING("error displaying message box");
		buttonid = 1;
	}
	if (buttonid == 1) {
		quit(0);
	}
#endif
}

#ifdef __EMSCRIPTEN__
extern "C" {

EMSCRIPTEN_KEEPALIVE
void simulate_right_button(int pressed) {
	touch_state = pressed ? TOUCH_RBUTTON : TOUCH_NONE;
	if (pressed)
		latched_keys |= 0x20;
}

} // extern "C"
#endif
