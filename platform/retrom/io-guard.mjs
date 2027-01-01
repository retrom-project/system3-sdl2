// Retrom additions: GPL-2.0-or-later.
// Capture-phase DOM input isolation while the Emscripten pthread blocks on on-demand Content I/O.

export const STALL_COOLDOWN_THRESHOLD_MS = 100;
export const POST_STALL_COOLDOWN_MS = 32;

function isCanvasTarget(canvas, target) {
  if (!canvas || !target) return false;
  if (target === canvas) return true;
  return typeof canvas.contains === "function" && canvas.contains(target);
}

function isInteractiveNonGameTarget(canvas, target) {
  if (!target || target === canvas) return false;
  const tag = typeof target.tagName === "string" ? target.tagName.toUpperCase() : "";
  if (tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT" || tag === "BUTTON" || tag === "DIALOG") {
    return true;
  }
  if (target.isContentEditable) return true;
  if (typeof target.closest === "function" && target.closest("dialog, input, textarea, select, button, [contenteditable]")) {
    return true;
  }
  return false;
}

export function createPthreadIoInputGuard({
  canvas,
  win = canvas?.ownerDocument?.defaultView || globalThis,
  doc = canvas?.ownerDocument || (typeof document !== "undefined" ? document : null),
  isIpcBusy = () => false,
  getNow = () => (typeof performance !== "undefined" && typeof performance.now === "function" ? performance.now() : Date.now()),
  cooldownThresholdMs = STALL_COOLDOWN_THRESHOLD_MS,
  postStallCooldownMs = POST_STALL_COOLDOWN_MS,
} = {}) {
  let pendingReads = 0;
  let stallStart = 0;
  let cooldownUntil = 0;
  let totalStallMs = 0;
  let suppressedEvents = 0;
  let lastGamepadMask = 0;

  const pressedMouseButtons = new Set();
  const suppressedMouseButtons = new Set();
  const pressedPointers = new Set();
  const suppressedPointers = new Set();
  const activeTouches = new Set();
  const suppressedTouches = new Set();
  const pressedKeys = new Set();
  const suppressedKeys = new Set();
  const bindings = [];

  const now = () => {
    const value = getNow();
    return Number.isFinite(value) ? value : 0;
  };

  const isBusy = () => pendingReads > 0 || Boolean(isIpcBusy()) || now() < cooldownUntil;

  const beginRead = () => {
    if (pendingReads === 0) stallStart = now();
    pendingReads += 1;
    let finished = false;
    return () => {
      if (finished) return;
      finished = true;
      if (pendingReads === 0) return;
      pendingReads -= 1;
      if (pendingReads === 0) {
        const end = now();
        const elapsed = Math.max(0, end - stallStart);
        totalStallMs += elapsed;
        if (elapsed >= cooldownThresholdMs && postStallCooldownMs > 0) {
          cooldownUntil = Math.max(cooldownUntil, end + postStallCooldownMs);
        }
      }
    };
  };

  const blockEvent = (event) => {
    suppressedEvents += 1;
    event.stopImmediatePropagation?.();
    event.preventDefault?.();
  };

  const listen = (target, type, handler, options) => {
    if (!target || typeof target.addEventListener !== "function") return;
    target.addEventListener(type, handler, options);
    bindings.push(() => target.removeEventListener(type, handler, options));
  };

  const resetTracking = () => {
    pressedMouseButtons.clear();
    suppressedMouseButtons.clear();
    pressedPointers.clear();
    suppressedPointers.clear();
    activeTouches.clear();
    suppressedTouches.clear();
    pressedKeys.clear();
    suppressedKeys.clear();
    lastGamepadMask = 0;
  };

  const onMouseDown = (event) => {
    if (!isCanvasTarget(canvas, event.target)) return;
    const btn = event.button ?? 0;
    if (isBusy()) {
      if (!pressedMouseButtons.has(btn)) suppressedMouseButtons.add(btn);
      blockEvent(event);
      return;
    }
    suppressedMouseButtons.delete(btn);
    pressedMouseButtons.add(btn);
  };

  const onMouseUp = (event) => {
    const btn = event.button ?? 0;
    if (suppressedMouseButtons.delete(btn)) {
      blockEvent(event);
      return;
    }
    const wasPressed = pressedMouseButtons.delete(btn);
    if (isBusy() && !wasPressed && isCanvasTarget(canvas, event.target)) {
      blockEvent(event);
    }
  };

  const onPointerDown = (event) => {
    if (!isCanvasTarget(canvas, event.target)) return;
    const id = event.pointerId ?? event.button ?? 0;
    if (isBusy()) {
      if (!pressedPointers.has(id)) suppressedPointers.add(id);
      blockEvent(event);
      return;
    }
    suppressedPointers.delete(id);
    pressedPointers.add(id);
  };

  const onPointerUp = (event) => {
    const id = event.pointerId ?? event.button ?? 0;
    if (suppressedPointers.delete(id)) {
      blockEvent(event);
      return;
    }
    const wasPressed = pressedPointers.delete(id);
    if (isBusy() && !wasPressed && isCanvasTarget(canvas, event.target)) {
      blockEvent(event);
    }
  };

  const onCanvasPassiveMoveOrClick = (event) => {
    if (!isCanvasTarget(canvas, event.target)) return;
    if (isBusy()) blockEvent(event);
  };

  const onTouchStart = (event) => {
    if (!isCanvasTarget(canvas, event.target)) return;
    const touches = event.changedTouches ? Array.from(event.changedTouches) : [{identifier: 0}];
    if (isBusy()) {
      for (const touch of touches) {
        if (!activeTouches.has(touch.identifier)) suppressedTouches.add(touch.identifier);
      }
      blockEvent(event);
      return;
    }
    for (const touch of touches) {
      suppressedTouches.delete(touch.identifier);
      activeTouches.add(touch.identifier);
    }
  };

  const onTouchMove = (event) => {
    if (!isCanvasTarget(canvas, event.target)) return;
    if (isBusy()) blockEvent(event);
  };

  const onTouchEnd = (event) => {
    const touches = event.changedTouches ? Array.from(event.changedTouches) : [{identifier: 0}];
    let allSuppressed = touches.length > 0;
    let anyPreStall = false;
    for (const touch of touches) {
      if (suppressedTouches.delete(touch.identifier)) {
        continue;
      }
      allSuppressed = false;
      if (activeTouches.delete(touch.identifier)) {
        anyPreStall = true;
      }
    }
    if (allSuppressed || (isBusy() && !anyPreStall && isCanvasTarget(canvas, event.target))) {
      blockEvent(event);
    }
  };

  const keyId = (event) => event.code || event.key || "";

  const onKeyDown = (event) => {
    if (isInteractiveNonGameTarget(canvas, event.target)) return;
    const id = keyId(event);
    if (!id) return;
    if (isBusy()) {
      if (!pressedKeys.has(id)) suppressedKeys.add(id);
      blockEvent(event);
      return;
    }
    suppressedKeys.delete(id);
    pressedKeys.add(id);
  };

  const onKeyPress = (event) => {
    if (isInteractiveNonGameTarget(canvas, event.target)) return;
    const id = keyId(event);
    if (isBusy() || (id && suppressedKeys.has(id))) {
      blockEvent(event);
    }
  };

  const onKeyUp = (event) => {
    if (isInteractiveNonGameTarget(canvas, event.target)) return;
    const id = keyId(event);
    if (!id) return;
    if (suppressedKeys.delete(id)) {
      blockEvent(event);
      return;
    }
    const wasPressed = pressedKeys.delete(id);
    if (isBusy() && !wasPressed) {
      blockEvent(event);
    }
  };

  const onBlur = () => {
    resetTracking();
  };

  const onVisibilityChange = () => {
    if (doc?.hidden) resetTracking();
  };

  // Register capture-phase listeners on window BEFORE Emscripten attaches its own SDL2 listeners.
  listen(win, "mousedown", onMouseDown, {capture: true});
  listen(win, "mouseup", onMouseUp, {capture: true});
  listen(win, "mousemove", onCanvasPassiveMoveOrClick, {capture: true});
  listen(win, "click", onCanvasPassiveMoveOrClick, {capture: true});
  listen(win, "dblclick", onCanvasPassiveMoveOrClick, {capture: true});
  listen(win, "pointerdown", onPointerDown, {capture: true});
  listen(win, "pointerup", onPointerUp, {capture: true});
  listen(win, "pointercancel", onPointerUp, {capture: true});
  listen(win, "pointermove", onCanvasPassiveMoveOrClick, {capture: true});
  listen(win, "wheel", onCanvasPassiveMoveOrClick, {capture: true, passive: false});
  listen(win, "touchstart", onTouchStart, {capture: true, passive: false});
  listen(win, "touchmove", onTouchMove, {capture: true, passive: false});
  listen(win, "touchend", onTouchEnd, {capture: true, passive: false});
  listen(win, "touchcancel", onTouchEnd, {capture: true, passive: false});
  listen(win, "keydown", onKeyDown, {capture: true});
  listen(win, "keypress", onKeyPress, {capture: true});
  listen(win, "keyup", onKeyUp, {capture: true});
  listen(win, "blur", onBlur);
  listen(doc, "visibilitychange", onVisibilityChange);

  return {
    isBusy,
    beginRead,
    filterGamepadMask(mask) {
      const clean = mask | 0;
      if (isBusy()) {
        // Keep only releases of buttons already held prior to the I/O stall.
        lastGamepadMask &= clean;
        return lastGamepadMask;
      }
      lastGamepadMask = clean;
      return clean;
    },
    totalStallMs: () => totalStallMs,
    suppressedEvents: () => suppressedEvents,
    reset() {
      pendingReads = 0;
      cooldownUntil = 0;
      resetTracking();
    },
    dispose() {
      pendingReads = 0;
      cooldownUntil = 0;
      resetTracking();
      for (const remove of bindings.splice(0)) remove();
    },
  };
}
