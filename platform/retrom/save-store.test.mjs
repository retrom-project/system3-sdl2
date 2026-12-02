import test from "node:test";
import assert from "node:assert/strict";
import {SaveStore, isProgressFile, savePath} from "./save-store.mjs";

test("savePath normalizes ASCII case and rejects traversal and control chars", () => {
  assert.equal(savePath("ASLEEP_A.DAT"), "asleep_a.dat");
  assert.equal(savePath("MSGSKIP.DAT"), "msgskip.dat");
  assert.equal(savePath("sub/PSLEEP.DAT"), "sub/psleep.dat");
  for (const bad of ["", "../a.dat", "a/../b.dat", "a\\b.dat", "C:a.dat", "/abs.dat", "a\x00b.dat"]) {
    assert.throws(() => savePath(bad), /SYSTEM3_SAVE_PATH_INVALID/);
  }
});

test("isProgressFile treats msgskip.dat as non-progress and real saves as progress", () => {
  assert.equal(isProgressFile("msgskip.dat", new Uint8Array(65540).fill(1)), false);
  assert.equal(isProgressFile("asleep_a.dat", new Uint8Array(9510).fill(2)), true);
  assert.equal(isProgressFile("asleep_b.dat", new Uint8Array(128).fill(3)), true);
  assert.equal(isProgressFile("asleep_a.dat", new Uint8Array(0)), false);
  assert.equal(isProgressFile("asleep.dat", new Uint8Array(512).fill(4)), true);
  assert.equal(isProgressFile("psleep.dat", new Uint8Array(1024).fill(5)), true);
  assert.equal(isProgressFile("slot1.sav", new Uint8Array(512).fill(6)), true);
  assert.equal(isProgressFile("slot1.asd", new Uint8Array(512).fill(7)), true);
  assert.equal(isProgressFile("tiny.dat", new Uint8Array(511).fill(8)), false);
  assert.equal(isProgressFile("notes.txt", new Uint8Array(2048).fill(9)), false);
});

test("SaveStore ignores MSGSKIP.DAT alone, tracks ASLEEP_*.DAT, and round-trips", () => {
  const scope = "b".repeat(64);
  const store = new SaveStore(scope);
  assert.deepEqual(store.status(), {progress: false, revision: "0", changed: false});

  // MSGSKIP.DAT alone does not mark progress
  const msgskip = new Uint8Array(65540).fill(0x55);
  store.write("MSGSKIP.DAT", msgskip);
  assert.equal(store.status().progress, false);
  assert.throws(() => store.export(), /SYSTEM3_NO_SAVE/);

  // ASLEEP_A.DAT marks progress & changed immediately
  const slotA = new Uint8Array(9510);
  slotA.set([0x53, 0x59, 0x53, 0x33, 0x01, 0x02, 0x03, 0x04]);
  store.write("ASLEEP_A.DAT", slotA);
  assert.equal(store.status().progress, true);
  assert.equal(store.status().changed, true);

  // Additional save file rides along and exports cleanly
  const asleep = new Uint8Array(1024).fill(0xab);
  store.write("ASLEEP.DAT", asleep);
  const exported = store.export();
  assert.equal(exported.snapshot.format, "system3-save-files");
  assert.equal(exported.snapshot.version, 1);
  assert.equal(exported.snapshot.scope, scope);
  assert.deepEqual(
    exported.snapshot.files.map(f => f.path),
    ["asleep.dat", "asleep_a.dat", "msgskip.dat"],
  );

  store.acknowledge(exported.revision);
  assert.equal(store.status().changed, false);

  const restored = new SaveStore(scope, exported.snapshot);
  assert.equal(restored.status().progress, true);
  assert.equal(restored.status().changed, false);
  assert.equal(restored.entries().length, 3);
  assert.deepEqual(
    restored.entries().find(e => e.path === "asleep_a.dat")?.bytes,
    slotA,
  );
  assert.deepEqual(
    restored.entries().find(e => e.path === "msgskip.dat")?.bytes,
    msgskip,
  );

  // Removing a file increments revision and updates entries
  restored.remove("ASLEEP.DAT");
  assert.equal(restored.entries().length, 2);
  assert.equal(restored.status(Date.now(), true).changed, true);
});
