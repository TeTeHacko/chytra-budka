import { test } from "node:test";
import assert from "node:assert/strict";
import { lockState } from "../src/lock.ts";

const NOW = Date.parse("2026-11-07T12:00:00Z");
const ago = (ms: number) => new Date(NOW - ms).toISOString();
const MIN = 60e3, H = 3600e3;

// #164: a dead holder must not block the pin editor forever
test("no lock / released lock", () => {
  assert.deepEqual(lockState(null, NOW), { live: false, stale: false });
  assert.deepEqual(lockState({ held: false }, NOW), { live: false, stale: false });
});
test("fresh heartbeat = live", () => {
  assert.deepEqual(lockState({ held: true, since: ago(5 * H), heartbeat: ago(2 * MIN) }, NOW), { live: true, stale: false });
});
test("a 5 h run that still beats stays held", () => {
  assert.equal(lockState({ held: true, since: ago(5 * H), heartbeat: ago(4 * MIN) }, NOW).live, true);
});
test("frozen heartbeat (20 min) = stale, no longer blocks", () => {
  assert.deepEqual(lockState({ held: true, since: ago(H), heartbeat: ago(20 * MIN) }, NOW), { live: false, stale: true });
});
test("older lock script without heartbeat falls back to since + 3 h", () => {
  assert.equal(lockState({ held: true, since: ago(2 * H) }, NOW).live, true);
  assert.equal(lockState({ held: true, since: ago(4 * H) }, NOW).stale, true);
});
