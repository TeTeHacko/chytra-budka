import { test } from "node:test";
import assert from "node:assert/strict";
import { defaultValue, description, differsFromDefault, isDefault } from "../src/knobDefault.ts";

test("no def (older firmware) → no default, so no reset button", () => {
  assert.equal(defaultValue("number", { }), null);
  assert.equal(defaultValue("number", null), null);
});
test("def is turned into the string the PUT takes", () => {
  assert.equal(defaultValue("number", { def: 30 }), "30");
  assert.equal(defaultValue("bool", { def: true }), "ON");
  assert.equal(defaultValue("bool", { def: 0 }), "OFF");
  assert.equal(defaultValue("select", { def: "auto" }), "auto");
  assert.equal(defaultValue("number", { def: 0 }), "0"); // 0 is a default, not "missing"
});
test("at default → reset disabled; numbers compare as numbers", () => {
  assert.ok(isDefault("number", "30.0", "30"));
  assert.ok(!isDefault("number", "31", "30"));
  assert.ok(isDefault("bool", "on", "ON"));
  assert.ok(!isDefault("text", null, "x"));
});
test("description follows the language, falls back to the other", () => {
  const m = { dcs: "cs text", den: "en text" };
  assert.equal(description(m, "cs"), "cs text");
  assert.equal(description(m, "en"), "en text");
  assert.equal(description({ den: "only en" }, "cs"), "only en");
  assert.equal(description({}, "cs"), null);
});

// fw (#187): wiring knobs (w:true) never carry a def → no reset button
test("wiring knob (w:true, no def) has no default", () => {
  assert.equal(defaultValue("text", { w: true } as never), null);
});
// fw (#187): the echo prints floats as -45.00, def is the JSON number -45
test("float echo -45.00 equals def -45", () => {
  assert.equal(defaultValue("number", { def: -45 }), "-45");
  assert.ok(isDefault("number", "-45.00", "-45"));
});

test("only-changed filter: needs a def and a value that differs", () => {
  assert.ok(differsFromDefault("number", "31", { def: 30 }));
  assert.ok(!differsFromDefault("number", "30.0", { def: 30 }));
  assert.ok(!differsFromDefault("number", "-45", { def: -45 }));
  assert.ok(!differsFromDefault("number", "-45.00", { def: -45 })); // float wire form
  assert.ok(differsFromDefault("number", "-44.5", { def: -45 }));
  assert.ok(differsFromDefault("bool", "OFF", { def: true }));
  assert.ok(!differsFromDefault("bool", "on", { def: true }));
  assert.ok(differsFromDefault("select", "eco", { def: "auto" }));
  assert.ok(!differsFromDefault("select", "auto", { def: "auto" }));
  assert.ok(!differsFromDefault("number", "5", {}));        // no def → never listed
  assert.ok(!differsFromDefault("number", "5", null));
  assert.ok(!differsFromDefault("number", null, { def: 1 })); // unknown value
});
