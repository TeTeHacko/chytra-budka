import { test } from "node:test";
import assert from "node:assert/strict";
import { chargerRows, powerNote } from "../src/power.ts";

const t = (_cs: string, en: string) => en; // English only; the logic is what is under test
const val = (rows: [string, string][], k: string) => rows.find(([n]) => n === k)?.[1];

// #167: a board with no power value says why
test("classic board without power values: names the preset", () => {
  assert.deepEqual(powerNote("classic", "online", null, ["rssi", "heap_free"], t),
    ["Power supply", "no charger telemetry: board=classic"]);
});
test("other presets get the generic note", () => {
  assert.equal(powerNote("rev4", "online", null, [], t)?.[1], "no power telemetry published (board=rev4)");
});
test("no note when any power key exists, the board is offline, or diag/charger is there", () => {
  assert.equal(powerNote("classic", "online", null, ["soc"], t), null);
  assert.equal(powerNote("classic", "offline", null, [], t), null);
  assert.equal(powerNote("rev4", "online", { adc_ok: true }, [], t), null);
  assert.equal(powerNote(undefined, "online", null, [], t), null);
});

// #168: null / adc_ok=false is "--", never 0
const full = {
  input: "J1", pg: true, chg: "fast", bat_present: true, fault0: 0, fault1: 0, adc_ok: true,
  vbus_mv: 12010, ibus_ma: 340, vbat_mv: 4012, ibat_ma: -120, vsys_mv: 11900, tdie_c: 31.26,
};
test("charger rows show real values", () => {
  const r = chargerRows(full, t);
  assert.equal(val(r, "Source"), "J1 (input)");
  assert.equal(val(r, "Input"), "12010 mV · 340 mA");
  assert.equal(val(r, "Battery"), "4012 mV · -120 mA");
  assert.equal(val(r, "Die temperature"), "31.3 °C");
  assert.equal(val(r, "Charging"), "fast charge");
  assert.equal(val(r, "Fault"), undefined);
});
test("null values are '--', never 0", () => {
  const r = chargerRows({ ...full, vbus_mv: null, ibus_ma: null, vsys_mv: null, tdie_c: null }, t);
  assert.equal(val(r, "Input"), "--");
  assert.equal(val(r, "System"), "--");
  assert.equal(val(r, "Die temperature"), "--");
  assert.equal(val(r, "Battery"), "4012 mV · -120 mA");
});
test("one null of a pair keeps the other", () => {
  assert.equal(val(chargerRows({ ...full, ibus_ma: null }, t), "Input"), "12010 mV · --");
});
test("adc_ok=false blanks every number even when values are present", () => {
  const r = chargerRows({ ...full, adc_ok: false }, t);
  for (const k of ["Input", "System", "Battery", "Die temperature"]) assert.equal(val(r, k), "--", k);
  assert.equal(val(r, "Source"), "J1 (input)");
});
test("zero is a real reading when the ADC is valid", () => {
  assert.equal(val(chargerRows({ ...full, ibus_ma: 0 }, t), "Input"), "12010 mV · 0 mA");
});
test("no cell and faults", () => {
  const r = chargerRows({ ...full, bat_present: false, fault0: 4, fault1: 0 }, t);
  assert.equal(val(r, "Battery"), "none");
  assert.equal(val(r, "Fault"), "⚠ 0x4 / 0x0");
});
