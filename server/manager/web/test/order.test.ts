import { test } from "node:test";
import assert from "node:assert/strict";
import { moved, reinserted, sorted, withOrder } from "../src/order.ts";

const d = (device_id: string, over: object = {}) =>
  ({ device_id, name: null, status: "online" as const, last_seen: null, sort_order: null, ...over });
const ids = (l: { device_id: string }[]) => l.map((x) => x.device_id);

test("custom: placed boards by position, a new board is appended", () => {
  const l = [d("cb-a", { sort_order: 1 }), d("cb-b", { sort_order: 0 }), d("cb-new")];
  assert.deepEqual(ids(sorted(l, "custom")), ["cb-b", "cb-a", "cb-new"]);
});
test("custom: a removed board simply is not in the list; the rest keep their order", () => {
  const l = [d("cb-a", { sort_order: 2 }), d("cb-c", { sort_order: 0 })]; // cb-b (1) is gone
  assert.deepEqual(ids(sorted(l, "custom")), ["cb-c", "cb-a"]);
});
test("moved: swaps with the neighbour, no-op at the ends and for an unknown id", () => {
  const o = ["a", "b", "c"];
  assert.deepEqual(moved(o, "b", -1), ["b", "a", "c"]);
  assert.deepEqual(moved(o, "b", 1), ["a", "c", "b"]);
  assert.deepEqual(moved(o, "a", -1), o);
  assert.deepEqual(moved(o, "c", 1), o);
  assert.deepEqual(moved(o, "x", 1), o);
  assert.deepEqual(o, ["a", "b", "c"]); // not mutated
});
test("withOrder places the listed boards and leaves the others unplaced", () => {
  const l = withOrder([d("cb-a"), d("cb-b"), d("cb-c")], ["cb-c", "cb-a"]);
  assert.deepEqual(ids(sorted(l, "custom")), ["cb-c", "cb-a", "cb-b"]);
});
test("name sort ignores case and falls back to the id", () => {
  const l = [d("cb-1", { name: "zebra" }), d("cb-2", { name: "Alpha" }), d("cb-3")];
  assert.deepEqual(ids(sorted(l, "name")), ["cb-2", "cb-3", "cb-1"]); // "alpha", "cb-3", "zebra"
});
test("online first, then name; offline last", () => {
  const l = [d("cb-1", { status: "offline" }), d("cb-2", { status: "sleeping" }), d("cb-3", { status: "online" })];
  assert.deepEqual(ids(sorted(l, "online")), ["cb-3", "cb-2", "cb-1"]);
});
test("activity: most recent first, never seen last", () => {
  const l = [d("cb-1", { last_seen: 100 }), d("cb-2"), d("cb-3", { last_seen: 200 })];
  assert.deepEqual(ids(sorted(l, "activity")), ["cb-3", "cb-1", "cb-2"]);
});

test("drag and drop: the dragged board takes the target's place, the rest shift", () => {
  const o = ["a", "b", "c", "d"];
  assert.deepEqual(reinserted(o, "a", "c"), ["b", "c", "a", "d"]); // dragged forward
  assert.deepEqual(reinserted(o, "d", "b"), ["a", "d", "b", "c"]); // dragged back
  assert.deepEqual(reinserted(o, "b", "b"), o);                    // dropped on itself
  assert.deepEqual(reinserted(o, "x", "b"), o);                    // unknown ids change nothing
  assert.deepEqual(reinserted(o, "a", "x"), o);
  assert.deepEqual(o, ["a", "b", "c", "d"]);                       // not mutated
});
