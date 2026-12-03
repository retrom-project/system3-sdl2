// Retrom additions: GPL-2.0-or-later.
// Disable Emscripten's default WASMFS stdin reader (which calls window.prompt).
mergeInto(LibraryManager.library, {
  _wasmfs_stdin_get_char__deps: [],
  _wasmfs_stdin_get_char: () => -1,
});
