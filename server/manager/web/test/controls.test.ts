import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";

// #199 controls rule: a two-state toggle is a checkbox / segmented radio, never
// a text button whose label flips between "show" and "hide".
const src = readFileSync(new URL("../src/views/device.tsx", import.meta.url), "utf8");

test("no show/hide toggle is built from a text button", () => {
  assert.doesNotMatch(src, /<button[^>]*>[^<]*(Skrýt log|Hide log|Zpět na fotku|Back to the photo)/);
});

test("the photo/live picker and the log toggle are real form controls", () => {
  assert.match(src, /role="radiogroup"/);
  assert.match(src, /type="checkbox" checked=\{log !== null\}/);
});
