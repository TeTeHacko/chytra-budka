// Power view helpers (#167, #168): pure, so node --test covers them.
import type { Charger } from "./types";

export type Tr = (cs: string, en: string) => string;

export const POWER_KEYS = new Set(["soc", "v_bat", "crate", "solar_v", "solar_i", "solar_p"]);

/** The "Power supply" row for a board that publishes no power value at all:
 *  says why. null = nothing to say (data exists, board offline, or the board
 *  preset is unknown). */
export function powerNote(
  board: string | undefined, status: string, charger: Charger | null | undefined,
  keys: Iterable<string>, t: Tr,
): [string, string] | null {
  if (!board || status === "offline" || charger) return null;
  for (const k of keys) if (POWER_KEYS.has(k)) return null;
  return [t("Napájení", "Power supply"),
    board === "classic"
      ? t("bez telemetrie nabíječe: board=classic", "no charger telemetry: board=classic")
      : t(`bez telemetrie napájení (board=${board})`, `no power telemetry published (board=${board})`)];
}

const CHG_STATE: Record<string, [string, string]> = {
  idle: ["nenabíjí", "idle"], trickle: ["kapkové", "trickle"], precharge: ["přednabíjení", "pre-charge"],
  fast: ["rychlé nabíjení", "fast charge"], taper: ["dobíjení (taper)", "taper"],
  topoff: ["dobíjení (top-off)", "top-off"], done: ["nabito", "done"],
};

/** Rows of the charger block from diag/charger. A null value is "no valid ADC
 *  reading": "--", never 0; adc_ok=false blanks every number. */
export function chargerRows(c: Charger, t: Tr): [string, string][] {
  const ok = c.adc_ok !== false;
  const num = (v: number | null | undefined, unit: string, digits = 0) =>
    ok && v != null ? `${digits ? v.toFixed(digits) : Math.round(v)} ${unit}` : "--";
  const pair = (a: string, b: string) => (a === "--" && b === "--" ? "--" : `${a} · ${b}`);
  const src = c.input === "J1" ? t("J1 (vstup)", "J1 (input)") : c.input === "none" ? t("žádný", "none") : "--";
  const cs = c.chg ? (CHG_STATE[c.chg] ?? [c.chg, c.chg]) : null;
  const chg = cs ? t(cs[0], cs[1]) : "--";
  const fault = (c.fault0 ?? 0) !== 0 || (c.fault1 ?? 0) !== 0;
  const rows: [string, string][] = [
    [t("Zdroj", "Source"), src],
    [t("Vstup", "Input"), pair(num(c.vbus_mv, "mV"), num(c.ibus_ma, "mA"))],
    [t("Systém", "System"), num(c.vsys_mv, "mV")],
    [t("Baterie", "Battery"), c.bat_present === false ? t("není", "none")
      : pair(num(c.vbat_mv, "mV"), num(c.ibat_ma, "mA"))],
    [t("Nabíjení", "Charging"), chg],
    [t("Teplota čipu", "Die temperature"), num(c.tdie_c, "°C", 1)],
  ];
  if (fault) rows.push([t("Chyba", "Fault"),
    `⚠ 0x${(c.fault0 ?? 0).toString(16)} / 0x${(c.fault1 ?? 0).toString(16)}`]);
  return rows;
}
