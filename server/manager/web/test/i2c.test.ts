import { test } from "node:test";
import assert from "node:assert/strict";
import { i2cView, logControls, splitLogPrev } from "../src/i2c.ts";

// fw's real bench payload (#176), shortened
const payload = {
  bus0: { sda: 5, scl: 6, ack: ["3C", "40", "44", "77"],
    chips: [
      { id: "shtin", a: "46", n: "SHT40 inside", ok: false },
      { id: "sht0", a: "44", n: "SHT41 outside", ok: true },
      { id: "ina", a: "40", n: "INA226 (solar)", ok: true },
      { id: "oled", a: "3C", n: "SSD1306 OLED", ok: true },
    ] },
  bus1: null,
};

test("present chips first by address, absent after", () => {
  const [b0] = i2cView(payload);
  assert.deepEqual(b0.chips.map((c) => c.id), ["oled", "ina", "sht0", "shtin"]);
  assert.equal(b0.pins, "SDA GPIO5 · SCL GPIO6");
});
test("a null bus is 'not wired', in bus order", () => {
  const v = i2cView(payload);
  assert.deepEqual(v.map((b) => [b.name, b.wired]), [["bus0", true], ["bus1", false]]);
  assert.equal(v[1].pins, "--");
});
test("acked addresses no listed chip claims are shown (0x77 here)", () => {
  assert.deepEqual(i2cView(payload)[0].extra, ["77"]);
});
test("wired but silent bus stays distinct from unwired", () => {
  const [b] = i2cView({ bus0: { sda: 5, scl: 6, ack: [], chips: [] } });
  assert.equal(b.wired, true);
  assert.deepEqual(b.chips, []);
});
test("no payload / lower-case and 0x-prefixed addresses", () => {
  assert.deepEqual(i2cView(null), []);
  const [b] = i2cView({ bus0: { ack: ["0x3c"], chips: [{ id: "oled", a: "0x3c", n: "OLED", ok: true }] } });
  assert.equal(b.chips[0].addr, "3C");
  assert.deepEqual(b.extra, []);
  assert.equal(b.pins, "--");
});
test("log_prev splits into head and lines", () => {
  assert.deepEqual(splitLogPrev("reset=task_wdt boot=12\nW wifi: x\nE y"), { head: "reset=task_wdt boot=12", body: "W wifi: x\nE y" });
  assert.deepEqual(splitLogPrev("reset=sw boot=3"), { head: "reset=sw boot=3", body: "" });
  assert.equal(splitLogPrev(""), null);
  assert.equal(splitLogPrev(null), null);
});

// fw's full bench payload (classic board): two slots share 0x6B (the same BQ25798)
const bench = { bus0: { sda: 5, scl: 6, ack: ["3C", "40", "44", "77"], chips: [
  { id: "shtin", a: "46", n: "SHT40 inside", ok: false }, { id: "spl", a: "76", n: "SPL07 (board)", ok: false },
  { id: "sht0", a: "44", n: "SHT41 outside", ok: true }, { id: "bmp", a: "77", n: "BMP3/280 inside", ok: true },
  { id: "bat", a: "36", n: "Battery (bus0)", ok: false }, { id: "ina", a: "40", n: "INA226 (solar)", ok: true },
  { id: "chg", a: "6B", n: "BQ25798 input", ok: false }, { id: "cbat", a: "6B", n: "BQ25798 battery", ok: false },
  { id: "oled", a: "3C", n: "SSD1306 OLED", ok: true }], }, bus1: null };

test("real classic-board payload: 4 present, 5 absent (two on 0x6B), nothing unclaimed", () => {
  const [b0, b1] = i2cView(bench);
  assert.deepEqual(b0.chips.filter((c) => c.ok).map((c) => c.id), ["oled", "ina", "sht0", "bmp"]);
  assert.equal(b0.chips.filter((c) => !c.ok).length, 5);
  assert.equal(new Set(b0.chips.map((c) => c.id)).size, b0.chips.length); // unique React keys
  assert.deepEqual(b0.extra, []);
  assert.equal(b1.wired, false);
});

// the board-log pane can be hidden again (owner bug): fetched text → refresh + hide, hiding → load only
test("log pane: hide appears once the log is shown and goes with it", () => {
  assert.deepEqual(logControls(null), { fetch: "load", canHide: false });
  assert.deepEqual(logControls("boot ok\n"), { fetch: "refresh", canHide: true });
  assert.equal(logControls("").canHide, true); // an empty log is still a shown pane
});
