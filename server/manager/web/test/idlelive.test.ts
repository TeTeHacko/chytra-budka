import { test } from "node:test";
import assert from "node:assert/strict";
import { stopLiveWhenHidden, type VisDoc } from "../src/idleLive.ts";

function fakeDoc() {
  let f = () => {};
  const d: VisDoc & { flip(h: boolean): void } = {
    hidden: false,
    addEventListener: (_t, fn) => { f = fn; },
    removeEventListener: () => {},
    flip(h) { d.hidden = h; f(); },
  };
  return d;
}

test("live stops after the tab was hidden long enough", async () => {
  const d = fakeDoc(); let stopped = 0;
  stopLiveWhenHidden(d, () => stopped++, 20);
  d.flip(true);
  await new Promise((r) => setTimeout(r, 40));
  assert.equal(stopped, 1);
});

test("coming back in time keeps live running", async () => {
  const d = fakeDoc(); let stopped = 0;
  stopLiveWhenHidden(d, () => stopped++, 30);
  d.flip(true);
  await new Promise((r) => setTimeout(r, 10));
  d.flip(false);
  await new Promise((r) => setTimeout(r, 50));
  assert.equal(stopped, 0);
});
