#if SYSTEM3_SDL_VERSION == 3
#include <SDL3/SDL_main.h>
#endif
#include <string>
#include "common.h"
#include "config.h"
#include "fileio.h"
#include "retrom_text_hook.h"
#include "texthook.h"
#include "nact.h"
#include "debugger/debugger.h"
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#include "retrom_host.h"
#include "retrom_wasmfs.h"
#endif
#ifdef __SWITCH__
#include <switch.h>
#endif

SDL_Window* g_window;
SDL_Renderer* g_renderer;
std::unique_ptr<NACT> g_nact;

namespace {

SDL_Window* create_window(const Config& config, const GameId& game_id)
{
	std::string title = "System3-sdl2 " SYSTEM3_VERSION;
	if (game_id.title) {
		title += ": ";
		title += game_id.title;
	}

	SDL_Init(SDL_INIT_VIDEO);
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
#if SYSTEM3_SDL_VERSION == 2
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
#endif
#ifdef __EMSCRIPTEN__
	SDL_SetHint(SDL_HINT_EMSCRIPTEN_ASYNCIFY, "0");
	SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
#endif

#ifdef __ANDROID__
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
	SDL_WindowFlags flags = SDL_WINDOW_FULLSCREEN;
#elif defined(__EMSCRIPTEN__)
	SDL_WindowFlags flags = static_cast<SDL_WindowFlags>(0);
#else
	SDL_WindowFlags flags = config.fullscreen ?
		sdl::WINDOW_FULLSCREEN : SDL_WINDOW_RESIZABLE;
#endif

#ifdef __EMSCRIPTEN__
	const char *window_title = NULL;  // Don't let SDL change document.title
#else
	const char *window_title = title.c_str();
#endif
	return sdl::CreateWindow(window_title, 640, 400, flags);
}

} // namespace

uint32_t sdl_custom_event_type;

int main(int argc, char *argv[])
{
#ifdef __EMSCRIPTEN__
	retrom_wasmfs_init();
#endif
#ifdef __SWITCH__
	romfsInit();
#endif
	Config config(argc, argv);
	if (config.print_version) {
		puts(SYSTEM3_VERSION);
		return 0;
	}
	GameId game_id(config);

	if (!config.save_dir.empty()) {
		std::string path = config.save_dir;
		if (path[path.size() - 1] == '@') {
			path.pop_back();
			if (game_id.name) {
				path += game_id.name;
#ifdef WIN32
				mkdir(path.c_str());
#else
				mkdir(path.c_str(), 0777);
#endif
			}
		}
		FILEIO::set_savedir(path);
	}

	g_window = create_window(config, game_id);
	g_renderer = sdl::CreateRenderer(g_window);
	sdl_custom_event_type = SDL_RegisterEvents(1);

	if (!config.texthook_pack.empty()) {
		if (!retrom::TextHookTable::global().load_file(config.texthook_pack.c_str())) {
			WARNING("Failed to load RTXTTHK1 translation pack %s", config.texthook_pack.c_str());
		}
	}

	// system3 初期化
	g_nact.reset(NACT::create(config, game_id));

#ifdef __EMSCRIPTEN__
	// Prevent SDL from calling emscripten_exit_fullscreen on visibilitychange
	// or showing native beforeunload prompts on host shutdown.
	emscripten_set_visibilitychange_callback(NULL, 0, NULL);
	emscripten_set_beforeunload_callback(NULL, NULL);
#endif

	texthook_set_mode(config.texthook_mode);
	texthook_set_suppression_list(config.texthook_suppressions.c_str());

#ifdef ENABLE_DEBUGGER
	if (config.debugger_mode != DebuggerMode::DISABLED) {
		std::string symbols_path = std::string(NACT::get_scenario_filename(game_id)) + ".symbols";
		g_debugger = std::make_unique<debugger::Debugger>(symbols_path.c_str(), config.debugger_mode);
		g_debugger->init();
	}
#endif

	int exit_code = 0;
	while (g_nact) {
		exit_code = g_nact->mainloop();
		g_nact.reset();
#ifdef __EMSCRIPTEN__
		if (retrom_is_shutting_down())
			break;
#endif
		if (exit_code == NACT_RESTART)
			g_nact.reset(NACT::create(config, game_id));
	}

#ifdef __EMSCRIPTEN__
	if (!retrom_is_shutting_down()) {
		SDL_DestroyRenderer(g_renderer);
		SDL_DestroyWindow(g_window);
		SDL_Quit();
	}
#else
	SDL_DestroyRenderer(g_renderer);
	SDL_DestroyWindow(g_window);
	SDL_Quit();
#endif

#ifdef __EMSCRIPTEN__
	retrom_notify_exit(exit_code);
#endif

#ifdef __SWITCH__
	romfsExit();
#endif

    return exit_code;
}

[[noreturn]] void sys_error(const char* format, ...) {
	char buf[512];
	va_list args;
	va_start(args, format);
	vsnprintf(buf, sizeof buf, format, args);
	va_end(args);
	SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Fatal Error: %s", buf);
#ifdef __EMSCRIPTEN__
	if (retrom_get_frame_count() > 0 && !retrom_is_shutting_down()) {
		retrom_show_dialog(RETROM_DIALOG_ERROR, "system3", buf);
	}
	retrom_notify_error(buf);
	retrom_notify_exit(1);
#else
	SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "system3", buf, g_window);
#endif
	exit(1);
}

void sys_warning(const char* format, ...)
{
	va_list args;
	va_start(args, format);
#ifdef ENABLE_DEBUGGER
	if (g_debugger && g_debugger->console_vprintf(format, args))
		return;
#endif
	char buf[1024];
	vsnprintf(buf, sizeof buf, format, args);
	SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", buf);
}

#ifdef __EMSCRIPTEN__

extern "C"
EMSCRIPTEN_KEEPALIVE
void sys_restart()
{
	if (g_nact)
		g_nact->quit(NACT_RESTART);
}

#endif
