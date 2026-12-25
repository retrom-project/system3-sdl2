// Retrom additions: GPL-2.0-or-later.
// Validates and normalizes optional RTXTTHK1 translation hook payloads for system3-host-v1.

export function normalizeTextHook(raw) {
  if (raw == null) return null;
  if (raw instanceof ArrayBuffer || Object.prototype.toString.call(raw) === "[object ArrayBuffer]") {
    if (raw.byteLength === 0) return null;
    return new Uint8Array(raw).slice();
  }
  if (ArrayBuffer.isView(raw)) {
    if (raw.byteLength === 0) return null;
    return new Uint8Array(raw.buffer, raw.byteOffset, raw.byteLength).slice();
  }
  throw new Error("SYSTEM3_TEXT_HOOK_INVALID");
}
