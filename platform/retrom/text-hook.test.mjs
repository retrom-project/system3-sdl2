import assert from "node:assert/strict";
import test from "node:test";
import {normalizeTextHook} from "./text-hook.mjs";

test("normalizeTextHook accepts null, undefined, and empty buffers as disabled", () => {
  assert.equal(normalizeTextHook(null), null);
  assert.equal(normalizeTextHook(undefined), null);
  assert.equal(normalizeTextHook(new Uint8Array(0)), null);
  assert.equal(normalizeTextHook(new ArrayBuffer(0)), null);
});

test("normalizeTextHook clones ArrayBuffer and ArrayBufferView slices cleanly", () => {
  const magic = new TextEncoder().encode("RTXTTHK1");
  const fromU8 = normalizeTextHook(magic);
  assert.ok(fromU8 instanceof Uint8Array);
  assert.deepEqual([...fromU8], [...magic]);
  magic[0] = 0;
  assert.equal(fromU8[0], 0x52);

  const backed = new Uint8Array([0x01, 0x52, 0x54, 0x58, 0x54, 0x54, 0x48, 0x4B, 0x31, 0xFF]);
  const sub = new DataView(backed.buffer, 1, 8);
  const fromView = normalizeTextHook(sub);
  assert.equal(new TextDecoder().decode(fromView), "RTXTTHK1");

  const fromBuf = normalizeTextHook(fromView.buffer);
  assert.equal(new TextDecoder().decode(fromBuf), "RTXTTHK1");
});

test("normalizeTextHook rejects invalid types with SYSTEM3_TEXT_HOOK_INVALID", () => {
  for (const bad of ["RTXTTHK1", 42, {}, [], false]) {
    assert.throws(() => normalizeTextHook(bad), /SYSTEM3_TEXT_HOOK_INVALID/);
  }
});
