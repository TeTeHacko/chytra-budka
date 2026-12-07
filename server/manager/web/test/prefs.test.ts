import { test } from "node:test";
import assert from "node:assert/strict";
import { readPref, writePref } from "../src/prefs.ts";

const mem = () => {
  const m = new Map<string, string>();
  return { getItem: (k: string) => m.get(k) ?? null, setItem: (k: string, v: string) => void m.set(k, v) };
};
const broken = {
  getItem: () => { throw new Error("blocked"); },
  setItem: () => { throw new Error("blocked"); },
};

test("a stored value is returned only if it is allowed", () => {
  const s = mem();
  writePref("k", "b", s);
  assert.equal(readPref("k", ["a", "b"] as const, "a", s), "b");
  writePref("k", "zzz", s);
  assert.equal(readPref("k", ["a", "b"] as const, "a", s), "a");
});

test("blocked or missing storage falls back and never throws", () => {
  assert.equal(readPref("k", ["a", "b"] as const, "a", broken), "a");
  assert.doesNotThrow(() => writePref("k", "b", broken));
  assert.equal(readPref("k", ["a", "b"] as const, "b", null), "b");
  assert.doesNotThrow(() => writePref("k", "b", null));
});

import { readdirSync, readFileSync, statSync } from "node:fs";
import { join } from "node:path";
test("prefs.ts is the only module that touches localStorage", () => {
  const root = new URL("../src", import.meta.url).pathname;
  const walk = (d: string): string[] => readdirSync(d).flatMap((f) => {
    const p = join(d, f);
    return statSync(p).isDirectory() ? walk(p) : [p];
  });
  const offenders = walk(root).filter((f) => /\.tsx?$/.test(f) && !f.endsWith("prefs.ts")
    && /localStorage|sessionStorage/.test(readFileSync(f, "utf8").replace(/\/\/.*$/gm, "")));
  assert.deepEqual(offenders, []);
});
