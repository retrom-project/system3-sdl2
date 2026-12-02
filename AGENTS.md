# system3-sdl2 Retrom Fork Guide

This repository is the Retrom WebAssembly fork of `kichikuou/system3-sdl2` (GPL-2.0-or-later) for AliceSoft System 1-3 games.

## Branching & Provenance

- `master` mirrors `https://github.com/kichikuou/system3-sdl2` (do not commit Retrom patches onto `master`).
- `retrom/gf29b13658a2b` is the Retrom maintenance branch for upstream commit `f29b13658a2bcd4ba5b85f890a575bd36b1a5b72`.
- Feature and fix work runs on short-lived `feat/*` or `fix/*` branches.

## Architecture Boundaries

- Emscripten builds run `system3` on a dedicated pthread (`-pthread -sWASM_WORKERS=1 -sAUDIO_WORKLET=1 -sPROXY_TO_PTHREAD=1 -sOFFSCREEN_FRAMEBUFFER=1 -sWASMFS=1 -sUSE_SDL=2 -sUSE_SDL_TTF=2`).
- `/game` uses a custom case-insensitive read-only WASMFS backend (`src/retrom_wasmfs.cpp`) with a bounded 256 KiB block LRU (16 MiB cap) backed by Retrom's `SharedArrayBuffer` `SYNC_WORKER` Content I/O bridge. Game files are never copied into `MEMFS`.
- `/save` uses a custom case-insensitive writable tracking WASMFS backend (`src/retrom_wasmfs.cpp`) capturing all save writes, renames, and deletions for Retrom `GAME_SAVE` (`system3-save-files` v1).
- `/fonts/font.ttf` holds the bundled OFL-1.1 `NotoSansSC.ttf` fallback font, and `/resources/mda` embeds `resources/mda/*.MDA` via `--embed-file`.
- Audio runs in an Emscripten AudioWorklet (`src/emscripten/mako_retrom.cpp`) mixing `deps/ymfm` FM, memory-decoded MP3/OGG/WAV BGM tracks (`src/sys/music_decoder.cpp`), and pre-converted `AWAV`/`AMSE`/`AMUS` PCM sound effects with `emscripten_lock_busyspin_waitinf_acquire` and zero `Atomics.wait` in the AudioWorklet.
- Native browser `window.alert`, `window.confirm`, `window.prompt`, `SDL_ShowSimpleMessageBox`, and `SDL_ShowMessageBox` are strictly forbidden; all message boxes and `NACT::text_dialog()` route through custom in-page `<dialog>` modals in `platform/retrom/dialogs.mjs`.

## Candidate Build Interface

- Entrypoint: `.github/rpg-runtime/build-candidate.sh <absolute-empty-output-dir>`
- Invokes `tools/build_retrom_candidate.py` using pinned Emscripten 6.0.9, verifies zero native browser dialog calls in built JS, runs JS unit tests (`platform/retrom`), packages GPL-2.0 corresponding source (`system3-source.tar.gz`, deterministic mtime=0/uid=0/gid=0, excluding `.ttf` fonts) and licenses, and writes `retrom-core-candidate.json`.
