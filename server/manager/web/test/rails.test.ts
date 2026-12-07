import { test } from "node:test";
import assert from "node:assert/strict";
import { railPayload, railsView } from "../src/rails.ts";
import type { EntityPub } from "../src/types.ts";

const ent = (object_id: string, name: string, state_topic: string, value: string | null): EntityPub => ({
  component: "switch", object_id, name, unit: null, device_class: null, entity_category: null,
  state_topic, value, attributes: null, last_seen: 1,
});
const STATE = JSON.stringify({ rails: [
  { ch: 2, s: "x17", mode: "auto", on: true, lvl: -1, refs: 1, ovr: "off" },
  { ch: 1, s: "d3", mode: "on", on: false, lvl: 0, refs: 0, ovr: "none" },
] });
const ents = {
  a: ent("power1", "Power 1 — pir.1, oled", "cb-x/state/power", STATE),
  b: ent("power2", "Power 2 — radio", "cb-x/state/power", STATE),
};

test("rails come from state/power, named by what they feed, in channel order", () => {
  const r = railsView(ents, { pin_x17_inv: { value: "on" } });
  assert.deepEqual(r.map((x) => [x.ch, x.slot, x.feeds, x.on, x.ovr, x.inv]), [
    [1, "d3", "pir.1, oled", false, "none", false],
    [2, "x17", "radio", true, "off", true],
  ]);
});

test("no state/power, or garbage, gives no rails (an older board)", () => {
  assert.deepEqual(railsView({}, {}), []);
  assert.deepEqual(railsView({ a: ent("power1", "Power 1", "cb-x/state/power", "nope") }, {}), []);
  assert.deepEqual(railsView({ a: ent("power1", "Power 1", "cb-x/state/power", '{"rails":[{"ch":"1"}]}') }, {}), []);
});

test("the command payload is the one cmd/power parses", () => {
  assert.deepEqual(JSON.parse(railPayload(3, "cycle")), { ch: 3, op: "cycle" });
});

import { canCycle } from "../src/rails.ts";
test("restart is offered only while the rail is on (an off rail stays off after a cycle)", () => {
  assert.equal(canCycle({ on: true }), true);
  assert.equal(canCycle({ on: false }), false);
});
