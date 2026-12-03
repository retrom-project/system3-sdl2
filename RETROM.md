# Retrom browser maintenance

`master` mirrors upstream (`https://github.com/kichikuou/system3-sdl2`).
Browser changes are maintained on `retrom/gf29b13658a2b`, based on upstream
commit `f29b13658a2bcd4ba5b85f890a575bd36b1a5b72` (with `deps/ymfm` at
`10c72f79bea3e0ab66af32d4295519aa17e6ea0f`). Work branches use `feat/`, `fix/`,
or `build/` and merge into `retrom/gf29b13658a2b`, never into `master`.
`retrom-fork.json` defines the ABI (`system3-host-v1`) and immutable release
names. Native upstream workflows are retained as reference and disabled in the
Retrom fork; the `Retrom browser` workflow tests and releases the supported
browser integration.

## Architecture

- Emscripten builds run `system3` on a dedicated pthread with SDL2, AudioWorklet
  output (`deps/ymfm` FM + MP3/OGG/WAV BGM + PCM SFX), and WASMFS.
- `/game` mounts a case-insensitive read-only WASMFS backend with a bounded
  256 KiB block LRU backed by Retrom's `SharedArrayBuffer` `SYNC_WORKER`
  Content I/O bridge. Game files are never copied into `MEMFS`.
- `/save` mounts a writable tracking WASMFS backend for Retrom `GAME_SAVE`.
- Browser native `window.alert`/`confirm`/`prompt` and SDL message box dialogs
  are forbidden; dialogs and text input route to custom in-page `<dialog>`
  modals.

## Build and test

Use Emscripten SDK `6.0.9`, Node `24.15.0`, Python 3.11+, CMake, and Ninja.
`platform/retrom/package-lock.json` pins `esbuild` (`0.27.0`).

```sh
python3 -m unittest discover -s tools -p 'test_retrom_*.py'
npm ci --prefix platform/retrom
npm test --prefix platform/retrom
.github/rpg-runtime/build-candidate.sh /absolute/empty/output
```

The default fallback font is pinned OFL-1.1 Noto Sans SC (`NotoSansSC.ttf`)
fetched and SHA-256 verified during build.

## Release and corresponding source

After a reviewed PR passes `Retrom browser`, squash-merge into
`retrom/gf29b13658a2b` and create an annotated `retrom-core-gf29b13658a2b-rN`
tag on that branch. Never move an existing tag or replace its assets.

```sh
python3 tools/build_retrom_release.py /absolute/empty/output retrom-core-gf29b13658a2b-r1 --check
python3 tools/build_retrom_release.py /absolute/output --verify
```

`system3-source.tar.gz` provides the complete deterministic GPL-2.0-or-later
corresponding source archive (including `deps/ymfm`, build scripts, and
`.retrom-source.json`, excluding `.ttf`/`.otf`/`.sf2` binaries and `.git`).
Extract it and run `.github/rpg-runtime/build-candidate.sh /absolute/empty/out`
to rebuild and relink `system3.js`, `system3.wasm`, and `system3-bridge.mjs`.
