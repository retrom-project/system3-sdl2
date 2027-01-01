// Retrom additions: GPL-2.0-or-later.
// system3-host-v1 bridge connecting Retrom mountFileSaveCore to the Emscripten pthread WASM core.

import {openAudio} from "./audio.mjs";
import {createDialogController} from "./dialogs.mjs";
import {createPthreadIoInputGuard} from "./io-guard.mjs";
import {SaveStore} from "./save-store.mjs";
import {normalizeTextHook} from "./text-hook.mjs";

export const abi = "system3-host-v1";

function rgbaToPngBlob(doc, rgba, width, height) {
  const off = doc.createElement("canvas");
  off.width = width;
  off.height = height;
  const ctx = off.getContext("2d");
  if (!ctx) return Promise.reject(new Error("PLAYER_SCREENSHOT_UNAVAILABLE"));
  const imageData = new ImageData(new Uint8ClampedArray(rgba), width, height);
  ctx.putImageData(imageData, 0, 0);
  return new Promise((resolve, reject) => {
    off.toBlob(
      blob => (blob && blob.size > 0 ? resolve(blob) : reject(new Error("PLAYER_SCREENSHOT_UNAVAILABLE"))),
      "image/png",
    );
  });
}

function readStandardGamepadMask() {
  const nav = globalThis.navigator;
  if (!nav || typeof nav.getGamepads !== "function") return 0;
  let pads;
  try {
    pads = nav.getGamepads();
  } catch {
    return 0;
  }
  if (!pads) return 0;

  let mask = 0;
  for (let i = 0; i < pads.length; i++) {
    const pad = pads[i];
    if (!pad || pad.connected === false) continue;
    const btns = pad.buttons || [];
    const axes = pad.axes || [];
    const pressed = (idx) => {
      const b = btns[idx];
      return Boolean(b && (b.pressed || b.value > 0.5));
    };
    const ax0 = Number(axes[0] || 0);
    const ax1 = Number(axes[1] || 0);

    if (pressed(12) || ax1 <= -0.25) mask |= 0x01; // Up
    if (pressed(13) || ax1 >= 0.25) mask |= 0x02;  // Down
    if (pressed(14) || ax0 <= -0.25) mask |= 0x04; // Left
    if (pressed(15) || ax0 >= 0.25) mask |= 0x08;  // Right
    if (pressed(0) || pressed(9)) mask |= 0x10;    // South (A) / Start -> Confirm
    if (pressed(1)) mask |= 0x20;                  // East (B) -> Cancel/Space
    if (pressed(2) || pressed(8)) mask |= 0x40;    // West (X) / Select -> Escape
    if (pressed(3)) mask |= 0x80;                  // North (Y) -> Tab
  }
  return mask;
}

export async function create(options) {
  const {
    canvas,
    files,
    readFile,
    identity,
    restore = null,
    wasmURL,
    emscriptenJsURL,
    fontURL,
    textHook = null,
    onExit,
    onFailure,
  } = options;

  if (!globalThis.crossOriginIsolated || typeof SharedArrayBuffer !== "function") {
    throw new Error("SYSTEM3_ISOLATION_REQUIRED");
  }
  if (!wasmURL || !emscriptenJsURL || !fontURL) {
    throw new Error("SYSTEM3_CORE_ASSETS_MISSING");
  }
  const textHookBytes = normalizeTextHook(textHook);

  const doc = canvas.ownerDocument || document;
  canvas.id = "canvas";
  canvas.tabIndex = 0;
  canvas.style.outline = "none";
  const focusCanvas = () => {
    try { canvas.focus({preventScroll: true}); } catch {}
  };
  const suppressContextMenu = (e) => e.preventDefault();
  canvas.addEventListener("contextmenu", suppressContextMenu);

  const store = new SaveStore(identity, restore);
  const audio = openAudio(doc, canvas);
  const fontResp = await fetch(fontURL);
  if (!fontResp.ok) {
    await audio.close();
    throw new Error("SYSTEM3_FONT_LOAD_FAILED");
  }
  const fontBytes = new Uint8Array(await fontResp.arrayBuffer());

  let mod = null;
  let ipcPtr = 0;
  let dataPtr = 0;
  let stopped = false;
  let paused = false;
  let exitReported = false;
  let closing = null;
  let gamepadRaf = 0;
  let readyResolve = null;
  let readyReject = null;
  const readyPromise = new Promise((resolve, reject) => {
    readyResolve = resolve;
    readyReject = reject;
  });

  const dialogs = createDialogController(
    doc,
    (value) => {
      if (mod && typeof mod._retrom_dialog_resolve === "function") {
        mod._retrom_dialog_resolve(value | 0);
      }
    },
    (accepted, value) => {
      if (!mod || typeof mod._retrom_text_dialog_resolve !== "function") return;
      if (accepted && typeof value === "string") {
        const ptr = mod.stringToNewUTF8(value);
        mod._retrom_text_dialog_resolve(1, ptr);
        mod._free(ptr);
      } else {
        mod._retrom_text_dialog_resolve(0, 0);
      }
    },
  );

  const ioGuard = createPthreadIoInputGuard({
    canvas,
    doc,
    isIpcBusy: () => Boolean(!stopped && mod && ipcPtr && Atomics.load(mod.HEAP32, ipcPtr >> 2) === 1),
  });

  // Capture synthetic or direct mousedown coordinates so SDL always has accurate pointer position.
  const onCanvasMouseDown = (event) => {
    focusCanvas();
    if (stopped || !mod || ioGuard.isBusy() || typeof mod._retrom_set_dom_mouse_norm !== "function") return;
    const rect = canvas.getBoundingClientRect();
    if (!rect || rect.width <= 0 || rect.height <= 0) return;
    const nx = Math.max(0, Math.min(1, (event.clientX - rect.left) / rect.width));
    const ny = Math.max(0, Math.min(1, (event.clientY - rect.top) / rect.height));
    mod._retrom_set_dom_mouse_norm(Math.round(nx * 65535), Math.round(ny * 65535));
  };
  canvas.addEventListener("mousedown", onCanvasMouseDown, {capture: true, passive: true});

  const pollGamepad = () => {
    gamepadRaf = 0;
    if (stopped) return;
    if (mod && !paused && typeof mod._retrom_set_gamepad_mask === "function") {
      mod._retrom_set_gamepad_mask(ioGuard.filterGamepadMask(readStandardGamepadMask()));
    }
    if (typeof globalThis.requestAnimationFrame === "function") {
      gamepadRaf = globalThis.requestAnimationFrame(pollGamepad);
    }
  };

  const reportFailure = (error) => {
    const err = error instanceof Error ? error : new Error(String(error));
    if (readyReject) {
      const reject = readyReject;
      readyResolve = null;
      readyReject = null;
      reject(err);
    } else if (!stopped) {
      onFailure?.(err);
      void close().catch(() => {});
    }
  };

  const finishContentRead = (stateVal, bytesRead) => {
    if (!mod || !ipcPtr) return;
    const base = ipcPtr >> 2;
    mod.HEAP32[base + 5] = bytesRead | 0;
    Atomics.store(mod.HEAP32, base, stateVal | 0);
    Atomics.notify(mod.HEAP32, base);
  };

  const handleContentRead = () => {
    if (stopped || !mod || !ipcPtr || !dataPtr) {
      finishContentRead(-2, 0);
      return;
    }
    const base = ipcPtr >> 2;
    const fileId = mod.HEAP32[base + 1];
    const offsetLo = mod.HEAP32[base + 2] >>> 0;
    const offsetHi = mod.HEAP32[base + 3] >>> 0;
    const length = mod.HEAP32[base + 4] >>> 0;
    const offset = offsetHi * 4294967296 + offsetLo;
    const entry = files[fileId];
    if (!entry || length === 0 || offset + length > entry.sizeBytes) {
      finishContentRead(-1, 0);
      return;
    }
    try {
      const result = readFile(entry.path, offset, length);
      if (result instanceof Uint8Array) {
        mod.HEAPU8.set(result, dataPtr);
        finishContentRead(2, result.byteLength);
        return;
      }
      const endRead = ioGuard.beginRead();
      Promise.resolve(result).then(
        (bytes) => {
          if (stopped || !mod) {
            finishContentRead(-2, 0);
            endRead();
            return;
          }
          mod.HEAPU8.set(bytes, dataPtr);
          finishContentRead(2, bytes.byteLength);
          endRead();
        },
        () => {
          finishContentRead(-1, 0);
          endRead();
        },
      );
    } catch {
      finishContentRead(-1, 0);
    }
  };

  const close = () => (closing ??= (async () => {
    stopped = true;
    ioGuard.dispose();
    if (gamepadRaf && typeof globalThis.cancelAnimationFrame === "function") {
      globalThis.cancelAnimationFrame(gamepadRaf);
      gamepadRaf = 0;
    }
    canvas.removeEventListener("mousedown", onCanvasMouseDown, {capture: true});
    canvas.removeEventListener("contextmenu", suppressContextMenu);
    dialogs.dispose();
    if (mod) {
      try {
        if (typeof mod._retrom_remove_event_listeners === "function") {
          mod._retrom_remove_event_listeners();
        }
      } catch {}
      try {
        if (typeof mod._retrom_request_shutdown === "function") {
          mod._retrom_request_shutdown();
        }
      } catch {}
      if (ipcPtr) {
        try {
          finishContentRead(-2, 0);
        } catch {}
      }
      await new Promise(r => setTimeout(r, 80));
      try {
        mod.PThread?.terminateAllThreads?.();
      } catch {}
    }
    await audio.close();
  })());

  const shell = {
    get_audio_dest_node: () => audio.getDestNode(),
    on_content_read: handleContentRead,
    on_save_write: (path, bytes) => {
      if (stopped) return;
      try {
        store.write(path, bytes);
      } catch (error) {
        reportFailure(error);
      }
    },
    on_save_remove: (path) => {
      if (stopped) return;
      try {
        store.remove(path);
      } catch (error) {
        reportFailure(error);
      }
    },
    show_dialog: (kind, title, message) => {
      if (stopped) {
        mod?._retrom_dialog_resolve?.(0);
        return;
      }
      dialogs.show(kind, title, message);
    },
    show_text_dialog: (title, initial, maxLen) => {
      if (stopped) {
        mod?._retrom_text_dialog_resolve?.(0, 0);
        return;
      }
      dialogs.showTextInput(title, initial, maxLen);
    },
    on_size: (width, height) => {
      if (width > 0 && height > 0) {
        canvas.style.aspectRatio = `${width} / ${height}`;
      }
    },
    on_ready: () => {
      if (readyResolve) {
        const resolve = readyResolve;
        readyResolve = null;
        readyReject = null;
        resolve();
      }
    },
    on_exit: () => {
      if (stopped || exitReported) return;
      exitReported = true;
      onExit?.();
    },
    on_error: (msg) => {
      const cleaned = String(msg || "system3 error").trim();
      reportFailure(new Error(cleaned || "SYSTEM3_RUNTIME_ERROR"));
    },
  };

  try {
    const factoryMod = await import(/* @vite-ignore */ emscriptenJsURL);
    const createModule = factoryMod.default;
    if (typeof createModule !== "function") {
      throw new Error("SYSTEM3_FACTORY_INVALID");
    }

    const moduleConfig = {
      arguments: ["-gamedir", "/game", "-savedir", "/save"],
      canvas,
      shell,
      mainScriptUrlOrBlob: emscriptenJsURL,
      locateFile: (path) => {
        if (path.endsWith(".wasm")) return wasmURL;
        if (path.endsWith(".js")) return emscriptenJsURL;
        return path;
      },
      print: () => {},
      printErr: (text) => {
        if (text && !/^\s*$/.test(text)) {
          console.warn("[system3]", text);
        }
      },
      onAbort: (reason) => {
        reportFailure(new Error(`SYSTEM3_ABORT: ${String(reason)}`));
      },
      onRuntimeInitialized: () => {
        mod = moduleConfig;
        ipcPtr = mod._retrom_content_init_shared();
        dataPtr = mod._retrom_content_data_ptr();

        for (const file of files) {
          const pathPtr = mod.stringToNewUTF8(file.path);
          const sizeLo = file.sizeBytes >>> 0;
          const sizeHi = Math.floor(file.sizeBytes / 4294967296) >>> 0;
          mod._retrom_content_add_file(pathPtr, sizeLo, sizeHi);
          mod._free(pathPtr);
        }

        const fontPtr = mod._malloc(fontBytes.byteLength);
        mod.HEAPU8.set(fontBytes, fontPtr);
        mod._retrom_set_font_bytes(fontPtr, fontBytes.byteLength);
        mod._free(fontPtr);

        if (textHookBytes && textHookBytes.byteLength > 0 && typeof mod._retrom_set_text_hook_bytes === "function") {
          const hookPtr = mod._malloc(textHookBytes.byteLength);
          mod.HEAPU8.set(textHookBytes, hookPtr);
          mod._retrom_set_text_hook_bytes(hookPtr, textHookBytes.byteLength);
          mod._free(hookPtr);
        }

        for (const entry of store.entries()) {
          const pathPtr = mod.stringToNewUTF8(entry.path);
          const len = entry.bytes.byteLength;
          const bufPtr = len > 0 ? mod._malloc(len) : 0;
          if (len > 0) {
            mod.HEAPU8.set(entry.bytes, bufPtr);
          }
          mod._retrom_save_seed_file(pathPtr, bufPtr, len);
          mod._free(pathPtr);
          if (bufPtr) mod._free(bufPtr);
        }
      },
    };

    mod = await createModule(moduleConfig);
    await Promise.race([
      readyPromise,
      new Promise((_, reject) =>
        setTimeout(() => reject(new Error("SYSTEM3_STARTUP_TIMEOUT")), 60_000),
      ),
    ]);
    focusCanvas();
    pollGamepad();
  } catch (error) {
    await close();
    throw error;
  }

  const screenshot = async () => {
    if (!stopped && mod && typeof mod._retrom_host_request_screenshot === "function") {
      mod._retrom_host_request_screenshot();
      const deadline = performance.now() + 1500;
      while (performance.now() < deadline && !stopped) {
        const st = mod._retrom_host_get_screenshot_status();
        if (st === 2) {
          const ptr = mod._retrom_host_get_screenshot_ptr();
          const w = mod._retrom_host_get_screenshot_width();
          const h = mod._retrom_host_get_screenshot_height();
          const copy = ptr && w > 0 && h > 0 ? mod.HEAPU8.slice(ptr, ptr + w * h * 4) : null;
          mod._retrom_host_free_screenshot();
          if (copy) {
            return await rgbaToPngBlob(doc, copy, w, h);
          }
          break;
        }
        if (st === -1) {
          mod._retrom_host_free_screenshot();
          break;
        }
        await new Promise(r => setTimeout(r, 8));
      }
    }
    return await new Promise((resolve, reject) =>
      canvas.toBlob(
        blob => (blob?.size ? resolve(blob) : reject(new Error("PLAYER_SCREENSHOT_UNAVAILABLE"))),
        "image/png",
      ),
    );
  };

  return {
    frames: () => (mod && !stopped ? (mod._retrom_get_frame_count() >>> 0) : 0),
    status: () => store.status(),
    acknowledge: (rev) => store.acknowledge(rev),
    export: async () => store.export(),
    pause: async () => {
      paused = true;
      if (mod && !stopped) {
        mod._retrom_set_paused(1);
        mod._retrom_set_gamepad_mask?.(0);
      }
      await audio.pause();
    },
    resume: async () => {
      paused = false;
      await audio.resume();
      if (mod && !stopped) mod._retrom_set_paused(0);
    },
    volume: (value) => audio.setVolume(value),
    screenshot,
    close,
  };
}

globalThis.retromSystem3 = Object.freeze({abi, create});
