import test from "node:test";
import assert from "node:assert/strict";
import {createPthreadIoInputGuard} from "./io-guard.mjs";

function makeFakeWindowAndCanvas() {
  const winListeners = new Map();
  const win = {
    addEventListener(type, fn, opts) {
      const key = `${type}:${Boolean(opts?.capture)}`;
      if (!winListeners.has(key)) winListeners.set(key, []);
      winListeners.get(key).push(fn);
    },
    removeEventListener(type, fn, opts) {
      const key = `${type}:${Boolean(opts?.capture)}`;
      const list = winListeners.get(key);
      if (list) winListeners.set(key, list.filter((f) => f !== fn));
    },
    dispatchCapture(type, event) {
      const evt = {
        type,
        stopped: false,
        defaultPrevented: false,
        stopImmediatePropagation() { this.stopped = true; },
        preventDefault() { this.defaultPrevented = true; },
        ...event,
      };
      const list = [...(winListeners.get(`${type}:true`) || [])];
      for (const fn of list) {
        fn(evt);
        if (evt.stopped) break;
      }
      return evt;
    },
  };
  const doc = {hidden: false, defaultView: win, addEventListener() {}, removeEventListener() {}};
  const canvas = {tagName: "CANVAS", ownerDocument: doc, contains: (t) => t === canvas};
  return {win, doc, canvas};
}

test("createPthreadIoInputGuard blocks stale canvas and keyboard inputs during I/O stalls while preserving pre-stall releases and HUD/dialog clicks", () => {
  const {win, doc, canvas} = makeFakeWindowAndCanvas();
  let ipcBusy = false;
  let now = 100;
  const guard = createPthreadIoInputGuard({
    canvas,
    win,
    doc,
    isIpcBusy: () => ipcBusy,
    getNow: () => now,
  });

  // Register a downstream SDL listener AFTER the guard (simulating createModule()).
  const sdlReceived = [];
  for (const type of ["mousedown", "mouseup", "mousemove", "wheel", "keydown", "keyup", "touchstart", "touchend"]) {
    win.addEventListener(type, (e) => sdlReceived.push(`${type}:${e.code || e.button || 0}`), {capture: true});
  }

  // Pre-stall held ControlLeft key and mouse button 0.
  win.dispatchCapture("keydown", {target: canvas, code: "ControlLeft"});
  win.dispatchCapture("mousedown", {target: canvas, button: 0});
  assert.deepEqual(sdlReceived, ["keydown:ControlLeft", "mousedown:0"]);
  sdlReceived.length = 0;

  // Start async content read (both pendingReads and ipcBusy active).
  const endRead = guard.beginRead();
  ipcBusy = true;
  assert.equal(guard.isBusy(), true);

  // Stale canvas clicks, moves, wheel, touch, and new keys must NOT reach SDL.
  win.dispatchCapture("mousemove", {target: canvas, button: 0});
  win.dispatchCapture("mousedown", {target: canvas, button: 2});
  win.dispatchCapture("mouseup", {target: canvas, button: 2});
  win.dispatchCapture("wheel", {target: canvas, deltaY: 120});
  win.dispatchCapture("touchstart", {target: canvas, changedTouches: [{identifier: 9}]});
  win.dispatchCapture("keydown", {target: canvas, code: "Enter"});
  win.dispatchCapture("keydown", {target: canvas, code: "Space"});
  assert.deepEqual(sdlReceived, []);
  assert.ok(guard.suppressedEvents() >= 7);

  // Clicking a non-canvas HUD button or typing inside an <input> must NOT be blocked.
  const hudButton = {tagName: "BUTTON", closest: () => ({})};
  const hudClick = win.dispatchCapture("mousedown", {target: hudButton, button: 0});
  assert.equal(hudClick.stopped, false);
  const dialogInput = {tagName: "INPUT", closest: () => ({})};
  const dialogKey = win.dispatchCapture("keydown", {target: dialogInput, code: "KeyA"});
  assert.equal(dialogKey.stopped, false);
  sdlReceived.length = 0;

  // Releasing pre-stall held ControlLeft and mouse button 0 during stall MUST pass through.
  win.dispatchCapture("keyup", {target: canvas, code: "ControlLeft"});
  win.dispatchCapture("mouseup", {target: canvas, button: 0});
  assert.deepEqual(sdlReceived, ["keyup:ControlLeft", "mouseup:0"]);
  sdlReceived.length = 0;

  // Complete a slow 500ms read -> enters brief post-stall cooldown, then clears.
  now += 500;
  ipcBusy = false;
  endRead();
  assert.equal(guard.totalStallMs(), 500);
  assert.equal(guard.isBusy(), true); // inside 32ms post-stall cooldown

  now += 40;
  assert.equal(guard.isBusy(), false);

  // Orphan releases for Space and touch 9 suppressed during stall remain dropped after recovery.
  win.dispatchCapture("keyup", {target: canvas, code: "Space"});
  win.dispatchCapture("touchend", {target: canvas, changedTouches: [{identifier: 9}]});
  assert.deepEqual(sdlReceived, []);

  // Legitimate post-stall click and Enter reach SDL normally.
  win.dispatchCapture("mousedown", {target: canvas, button: 0});
  win.dispatchCapture("mouseup", {target: canvas, button: 0});
  win.dispatchCapture("keydown", {target: canvas, code: "Enter"});
  win.dispatchCapture("keyup", {target: canvas, code: "Enter"});
  assert.deepEqual(sdlReceived, ["mousedown:0", "mouseup:0", "keydown:Enter", "keyup:Enter"]);

  guard.dispose();
});

test("filterGamepadMask drops new presses while busy but allows pre-stall releases", () => {
  const {win, doc, canvas} = makeFakeWindowAndCanvas();
  let ipcBusy = false;
  const guard = createPthreadIoInputGuard({canvas, win, doc, isIpcBusy: () => ipcBusy});

  assert.equal(guard.filterGamepadMask(0x40), 0x40); // Ctrl skip held before stall
  ipcBusy = true;
  assert.equal(guard.filterGamepadMask(0x50), 0x40); // New A-button (0x10) suppressed
  assert.equal(guard.filterGamepadMask(0x10), 0x00); // Release of pre-stall 0x40 honored, 0x10 still dropped
  ipcBusy = false;
  assert.equal(guard.filterGamepadMask(0x10), 0x10); // Post-stall press allowed

  guard.dispose();
});
