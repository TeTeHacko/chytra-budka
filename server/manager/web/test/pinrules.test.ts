import { test } from "node:test";
import assert from "node:assert/strict";
import { checkSet, formatFn, liveOnlyWarn, parseFn, type Ctx } from "../src/pinRules.ts";

// #164: the editor mirrors the board's own rules (pinmap.c); a drift sends a
// config the board refuses, or hides a refusal the board would give.
const ctx = (over: Partial<Ctx> = {}): Ctx => ({ board: "rev4", sd_enabled: false, xp: {}, inv: {}, ...over });

test("parseFn / formatFn follow pm_parse_fn / pm_format_fn", () => {
  assert.deepEqual(parseFn(undefined), { kind: "none", ch: 0 });
  assert.equal(parseFn("nonsense"), null);
  assert.equal(parseFn("none.2"), null); // a non-repeatable kind takes no channel
  assert.equal(parseFn(" none"), null); // no trim, like the board
  for (const s of ["none", "i2c0_sda", "button.1"]) {
    const f = parseFn(s);
    if (f) assert.equal(formatFn(f), s);
  }
});

test("a function on an unconfigured expander slot is refused with the board's reason", () => {
  const f = parseFn("i2c0_sda");
  assert.ok(f);
  assert.equal(checkSet(ctx(), "x10", f).refuse, "expander not configured");
});

test("clearing a slot (none) is always allowed", () => {
  const f = parseFn("none");
  assert.ok(f);
  assert.deepEqual(checkSet(ctx(), "d0", f), { refuse: null, warn: 0 });
});

test("microSD pins are refused while sd_enabled", () => {
  const f = parseFn("i2c0_sda");
  assert.ok(f);
  // d8 / d9 / d10 are the Sense microSD pads (T_SD)
  const refusals = ["d8", "d9", "d10"].map((s) => checkSet(ctx({ sd_enabled: true }), s, f).refuse);
  assert.ok(refusals.some((r) => r === "microSD pin while sd_enabled"), String(refusals));
  assert.equal(checkSet(ctx({ sd_enabled: false }), "d8", f).refuse !== "microSD pin while sd_enabled", true);
});

// #194: the "power on a pin that is ON while released" text was drawn in the
// check column AND again in the live column of the same row.
test("a warning the check column shows is not repeated in the live column", () => {
  const W_REL = 0x0100;
  assert.equal(liveOnlyWarn(W_REL, W_REL), 0);          // same warning → once
  assert.equal(liveOnlyWarn(0, W_REL), W_REL);          // only live has it → still shown
  assert.equal(liveOnlyWarn(W_REL, W_REL | 0x0002), 0x0002); // only the extra one remains
});

import { pinRowVisible } from "../src/pinRules.ts";
test("pins 'only used' hides just the untouched, unmapped slots", () => {
  assert.equal(pinRowVisible(false, false, false, false), true);
  assert.equal(pinRowVisible(true, false, false, false), false);
  assert.equal(pinRowVisible(true, true, false, false), true);
  assert.equal(pinRowVisible(true, false, true, false), true); // being edited
  assert.equal(pinRowVisible(true, false, false, true), true); // refused
});

// ── meta/pins (#127) ──────────────────────────────────────────────────────
import { readFileSync } from "node:fs";
import { checkXp, fnOptions, HAND, rulesFromMeta, type Rules } from "../src/pinRules.ts";

// the firmware's own pm_meta_json() output (fw 1244072, built natively)
const META = JSON.parse(readFileSync(new URL("./fixtures/meta_pins_v1.json", import.meta.url), "utf8"));

test("the board's meta/pins gives the same rules as the hand table", () => {
  const r = rulesFromMeta(META) as Rules;
  assert.ok(r && r.fromBoard);
  assert.deepEqual(Object.keys(r.kinds).sort(), Object.keys(HAND.kinds).sort());
  assert.deepEqual(r.gpio, HAND.gpio);
  assert.deepEqual(r.releasedOn, HAND.releasedOn);
  assert.deepEqual(r.xp, HAND.xp);
  for (const [n, k] of Object.entries(HAND.kinds)) assert.deepEqual(r.kinds[n], k, n);
  const slots = [...HAND.gpio.map((_, i) => `d${i}`), "x10", "x47"];
  for (const s of slots) assert.equal(r.traits(s), HAND.traits(s), s);
  // and every function on every slot, every board, checks identically
  for (const board of ["auto", "classic", "rev4", "rev4.4", "garden"])
    for (const sd of [false, true])
      for (const o of fnOptions(HAND.kinds))
        for (const s of slots) {
          const ctx = (rules: Rules): Ctx => ({
            board, sd_enabled: sd, inv: {}, rules,
            xp: { 1: { type: "pcf8574", addr: 0x20, irq: false }, 2: { type: "tca9534", addr: 0x21, irq: true },
                  3: { type: "none", addr: 0x22, irq: false }, 4: { type: "none", addr: 0x23, irq: false } },
          });
          assert.deepEqual(checkSet(ctx(r), s, parseFn(o, r.kinds)!), checkSet(ctx(HAND), s, parseFn(o)!), `${board} ${sd} ${o} ${s}`);
        }
});

test("the expander address rules come from the board", () => {
  const wide = structuredClone(META);
  wide.xp.pcf8574.max = 0x2f;
  const r = rulesFromMeta(wide) as Rules;
  const ctx = (rules: Rules): Ctx => ({ board: "auto", sd_enabled: false, inv: {}, rules,
    xp: { 1: { type: "pcf8574", addr: 0x2a, irq: false } } });
  assert.equal(checkXp(ctx(r), 1), null);
  assert.match(checkXp(ctx(HAND), 1) as string, /0x20..0x27/);
  assert.equal(checkXp({ ...ctx(HAND), xp: { 1: { type: "pcf8574a", addr: 0x3c, irq: false } } }, 1), "0x3C is the OLED");
});

test("unusable meta/pins falls back (null) instead of throwing", () => {
  assert.equal(rulesFromMeta(null), null);
  assert.equal(rulesFromMeta({}), null);
  assert.equal(rulesFromMeta({ ...META, v: 2 }), null); // another format version
  const flag = structuredClone(META); flag.kinds[0].f.push("teleport");
  assert.equal(rulesFromMeta(flag), null);
  const bit = structuredClone(META); bit.warn = { "3": "polled" }; // our POLLED is 2
  assert.equal(rulesFromMeta(bit), null);
  const slot = structuredClone(META); slot.slots[0].s = "d9";
  assert.equal(rulesFromMeta(slot), null);
});

test("chg_ce (rev4.4 /CE gate) is expander-only and never on a pin that is ON while released (#182)", () => {
  const xp = { 1: { type: "tca9534" as const, addr: 0x20, irq: false } };
  const c = ctx({ board: "rev4.4", xp });
  assert.equal(checkSet(c, "d3", { kind: "chg_ce", ch: 0 }).refuse, "expander pins only");
  assert.equal(checkSet(c, "x16", { kind: "chg_ce", ch: 0 }).refuse, null);
  const pcf = ctx({ board: "rev4.4", xp: { 1: { type: "pcf8574" as const, addr: 0x20, irq: false } },
    rules: { ...HAND, releasedOn: { "rev4.4": ["x16"] } } });
  assert.equal(checkSet(pcf, "x16", { kind: "chg_ce", ch: 0 }).refuse, "charger /CE on a pin that is ON while released");
  assert.deepEqual(parseFn("chg_ce"), { kind: "chg_ce", ch: 0 });
  assert.equal(parseFn("chg_ce.1"), null);
});

import { parkedSlots } from "../src/pinRules.ts";
test("state/pins park mask → the parked slot names (fw #226)", () => {
  assert.deepEqual(parkedSlots(1, 0b101), ["x10", "x12"]);
  assert.deepEqual(parkedSlots(2, 63), ["x20", "x21", "x22", "x23", "x24", "x25"]);
  assert.deepEqual(parkedSlots(1, 0), []);
  assert.deepEqual(parkedSlots(1, undefined), []);
});
