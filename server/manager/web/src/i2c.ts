// I²C chips per bus (diag/i2c, #176): pure, so node --test covers it.
import type { I2c, I2cBus } from "./types";

export type Tr = (cs: string, en: string) => string;

export interface BusView {
  name: string; // "bus0"
  pins: string; // "SDA GPIO5 · SCL GPIO6" or "--"
  wired: boolean;
  chips: { id: string; name: string; addr: string; ok: boolean }[];
  extra: string[]; // acked addresses no listed chip claims (a chip found by the sweep only)
}

const hex = (a: string) => a.toUpperCase().replace(/^0X/, "");

/** One view per bus in the payload, in bus order. "Not wired" and "no chips
 *  found" stay distinct: a null bus is not wired, an empty one is wired but
 *  silent. Chips: the present ones first, then the absent, each by address. */
export function i2cView(i2c: I2c | null | undefined): BusView[] {
  if (!i2c) return [];
  const out: BusView[] = [];
  for (const name of Object.keys(i2c).filter((k) => /^bus\d+$/.test(k)).sort()) {
    const b: I2cBus | null | undefined = (i2c as Record<string, I2cBus | null | undefined>)[name];
    if (!b) { out.push({ name, pins: "--", wired: false, chips: [], extra: [] }); continue; }
    const chips = (b.chips ?? []).map((c) => ({ id: c.id, name: c.n, addr: hex(c.a), ok: !!c.ok }))
      .sort((x, y) => Number(y.ok) - Number(x.ok) || x.addr.localeCompare(y.addr));
    const claimed = new Set(chips.filter((c) => c.ok).map((c) => c.addr));
    out.push({
      name, wired: true, chips,
      pins: b.sda != null && b.scl != null ? `SDA GPIO${b.sda} · SCL GPIO${b.scl}` : "--",
      extra: (b.ack ?? []).map(hex).filter((a) => !claimed.has(a)),
    });
  }
  return out;
}

/** "reset=sw boot=12\nlines…" → the head line and the rest. */
export function splitLogPrev(text: string | null | undefined): { head: string; body: string } | null {
  if (!text) return null;
  const i = text.indexOf("\n");
  return i < 0 ? { head: text.trim(), body: "" } : { head: text.slice(0, i).trim(), body: text.slice(i + 1) };
}

/** The board-log pane's controls: before a fetch there is only "load"; once
 *  the text is shown the same button refreshes it and "hide" appears (a
 *  toggle, same pattern as Live / Back to the photo). */
export function logControls(log: string | null): { fetch: "load" | "refresh"; canHide: boolean } {
  return log === null ? { fetch: "load", canHide: false } : { fetch: "refresh", canHide: true };
}
