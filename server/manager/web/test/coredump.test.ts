import { test } from "node:test";
import assert from "node:assert/strict";
import { frameLabel } from "../src/coredump.ts";

test("an unnamed frame keeps its address, a named one its name", () => {
  assert.equal(frameLabel({ fn: "??", addr: "0x400559e0" }), "?? 0x400559e0");
  assert.equal(frameLabel({ fn: "??", addr: "" }), "??");
  assert.equal(frameLabel({ fn: "app_main", addr: "0x420172a2" }), "app_main");
});
