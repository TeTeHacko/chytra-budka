import { test } from "node:test";
import assert from "node:assert/strict";
import { photoCaption, photoMetaLine } from "../src/caption.ts";

const lp = { cap: "2026-11-08 22:41:25 · pir · -47 dBm · 997 hPa · AGC 32" };

test("a photo with a caption shows the strip while live is off", () => {
  assert.equal(photoCaption(false, lp), lp.cap);
});
test("live on hides it (the live strip replaces it), and closing live brings it back", () => {
  assert.equal(photoCaption(true, lp), null);
  assert.equal(photoCaption(false, lp), lp.cap);
});
test("no photo, or one without a caption, shows no strip", () => {
  assert.equal(photoCaption(false, null), null);
  assert.equal(photoCaption(false, undefined), null);
  assert.equal(photoCaption(false, { cap: null }), null);
  assert.equal(photoCaption(false, { cap: "" }), null);
});

test("lightbox line: the board's caption when there is one, else the manager's facts", () => {
  const base = { device_id: "cb-0a1b2c", taken_local: "8. 11. 22:41", trigger: "pir", seq: 3, size: 2048 };
  assert.equal(photoMetaLine({ ...base, cap: "2026-11-08 22:41:25 · pir · -47 dBm" }),
               "cb-0a1b2c · 2026-11-08 22:41:25 · pir · -47 dBm · 2 kB");
  assert.equal(photoMetaLine({ ...base, cap: null }), "cb-0a1b2c · 8. 11. 22:41 · pir · seq 3 · 2 kB");
});
