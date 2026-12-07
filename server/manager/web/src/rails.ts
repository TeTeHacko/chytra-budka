// Power rails for the Controls tab (#209): pure, so node --test covers it.
// Source: the board's retained state/power {"rails":[{ch,s,mode,on,lvl,refs,ovr}]}
// (any entity reading that topic carries it), the switch entity names
// "Power N — <what it feeds>", and the pin map's pin_<slot>_inv.
import type { ConfigItem, EntityPub } from "./types";

export interface Rail {
  ch: number;
  slot: string; // the pin that drives it (d3, x17 ...)
  inv: boolean; // that pin is inverted
  feeds: string; // "pir.1, oled" — what hangs on it; "" = unknown
  on: boolean;
  mode: string; // the board's rail mode (auto/on/off/...)
  ovr: "on" | "off" | "none"; // a manual override in force
}

const isOn = (v: string | null | undefined) => /^(on|true|1)$/i.test(v ?? "");

export function railsView(
  entities: Record<string, EntityPub>,
  config: Record<string, Pick<ConfigItem, "value">>,
): Rail[] {
  let raw: unknown = null;
  const feeds: Record<number, string> = {};
  for (const e of Object.values(entities)) {
    if (raw === null && e.state_topic?.endsWith("/state/power") && e.value) {
      try { raw = JSON.parse(e.value); } catch { /* not ours */ }
    }
    const m = /^power(\d+)$/.exec(e.object_id);
    if (m) feeds[Number(m[1])] = e.name.split(" — ")[1]?.trim() ?? "";
  }
  const list = (raw as { rails?: unknown } | null)?.rails;
  if (!Array.isArray(list)) return [];
  const out: Rail[] = [];
  for (const r of list as Record<string, unknown>[]) {
    if (!Number.isInteger(r.ch) || typeof r.s !== "string") continue;
    const ch = r.ch as number;
    out.push({
      ch, slot: r.s, inv: isOn(config[`pin_${r.s}_inv`]?.value), feeds: feeds[ch] ?? "",
      on: r.on === true, mode: typeof r.mode === "string" ? r.mode : "",
      ovr: r.ovr === "on" || r.ovr === "off" ? r.ovr : "none",
    });
  }
  return out.sort((a, b) => a.ch - b.ch);
}

/** The payload cmd/power takes. */
export const railPayload = (ch: number, op: "on" | "off" | "cycle") => JSON.stringify({ ch, op });

/** cycle = off, 2 s, back to the rail's MODE. On a mode-off rail (the 7-seg
 *  segments) "back to the mode" is off again, so it shows nothing and only ends
 *  an "on" override (fw, #209): offer it where it restarts something. */
// fw (#209): a cycle is off 2 s, then back to the state BEFORE it — so an off rail stays off.
export const canCycle = (r: Pick<Rail, "on">): boolean => r.on === true;
