// Per-knob default + description from <id>/meta/cfg/<key> (#187).
// `def` is the board's default; older firmware has none → no reset button.

export interface DefMeta {
  def?: string | number | boolean | null;
  dcs?: string;
  den?: string;
}

/** The default as the string the config PUT takes, or null when unknown. */
export function defaultValue(type: string, meta: DefMeta | null): string | null {
  const d = meta?.def;
  if (d === undefined || d === null) return null;
  if (type === "bool") {
    if (typeof d === "boolean") return d ? "ON" : "OFF";
    const s = String(d).toUpperCase();
    return s === "1" || s === "TRUE" ? "ON" : s === "0" || s === "FALSE" ? "OFF" : s;
  }
  return String(d);
}

/** True when the current value already is the default (numbers compared as numbers). */
export function isDefault(type: string, value: string | null, def: string): boolean {
  if (value === null) return false;
  if (type === "number") {
    const a = Number(value), b = Number(def);
    return Number.isFinite(a) && Number.isFinite(b) ? a === b : value === def;
  }
  if (type === "bool") return value.toUpperCase() === def.toUpperCase();
  return value === def;
}

export function description(meta: DefMeta | null, lang: string): string | null {
  return (lang === "cs" ? meta?.dcs : meta?.den) || meta?.den || meta?.dcs || null;
}

/** "Only changed" filter (#187): true when the knob has a default AND the
 *  current value differs from it. No `def` (older firmware, wiring knobs) →
 *  never shown under the filter. */
export function differsFromDefault(type: string, value: string | null, meta: DefMeta | null): boolean {
  const def = defaultValue(type, meta);
  if (def === null || value === null) return false;
  return !isDefault(type, value, def);
}
