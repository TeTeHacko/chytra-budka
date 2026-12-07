/* Pin map v2 rules, mirrored from the firmware for the pin map editor (#125).
 *
 * ONE place, reviewed by fw against firmware/main/pinmap.c (the source of
 * truth — where this file and pinmap.c disagree, pinmap.c wins; the design
 * text is firmware/PINMAP_V2.md §5). Every rule cites the function it copies.
 * When the board publishes a retained meta/pins (#127) rulesFromMeta() builds
 * the same rules from it and the tables below are only the fallback (HAND) for
 * boards that don't publish it yet (older firmware).
 *
 * The board refuses a set silently (ESP_ERR_INVALID_ARG, reason in its log
 * only), so the editor checks first and never sends a refused value. */

// ── kinds — pinmap.c KIND[] ─────────────────────────────────────────────────

export const K_IN = 0x01;
export const K_OUT = 0x02;
export const K_WAKE = 0x04; // a deep-sleep wake source
export const K_PWM = 0x08; // needs LEDC/I2S
export const K_ADC = 0x10; // needs an ADC pad
export const K_ADCPREF = 0x20; // ADC preferred, digital fallback
export const K_NATIVE = 0x40; // native pads only (buses, sonar, irq, PWM)
export const K_XP = 0x80; // expander pins only (chg_ce, #182)

export interface Kind {
  cap: number; // 0 = no channel; else ch in 1..cap
  flags: number;
  pair?: string; // the other half of a bus/UART pair
}

/** pinmap.c KIND[], in the firmware's order (none first). */
export const KINDS: Record<string, Kind> = {
  none: { cap: 0, flags: 0 },
  reed: { cap: 4, flags: K_IN | K_WAKE },
  pir: { cap: 4, flags: K_IN | K_WAKE },
  button: { cap: 0, flags: K_IN | K_WAKE },
  irq: { cap: 0, flags: K_IN | K_NATIVE },
  ir_led: { cap: 0, flags: K_OUT | K_PWM | K_NATIVE },
  buzzer: { cap: 0, flags: K_OUT | K_PWM | K_NATIVE },
  pcm: { cap: 0, flags: K_OUT | K_PWM | K_NATIVE },
  capture_led: { cap: 0, flags: K_OUT },
  i2c0_sda: { cap: 0, flags: K_NATIVE, pair: "i2c0_scl" },
  i2c0_scl: { cap: 0, flags: K_NATIVE, pair: "i2c0_sda" },
  i2c1_sda: { cap: 0, flags: K_NATIVE, pair: "i2c1_scl" },
  i2c1_scl: { cap: 0, flags: K_NATIVE, pair: "i2c1_sda" },
  uart_tx: { cap: 0, flags: K_NATIVE, pair: "uart_rx" },
  uart_rx: { cap: 0, flags: K_NATIVE, pair: "uart_tx" },
  mc_tx: { cap: 0, flags: K_NATIVE },
  sonar: { cap: 0, flags: K_NATIVE },
  soil: { cap: 4, flags: K_IN | K_ADC },
  level: { cap: 4, flags: K_IN | K_ADCPREF },
  pump: { cap: 4, flags: K_OUT },
  power: { cap: 8, flags: K_OUT },
  chg_ce: { cap: 0, flags: K_OUT | K_XP }, // rev4.4 BQ /CE gate (#182)
};

/** Every value a slot's function select offers: "none", bare kinds,
 *  "kind.N" for the repeatable ones (pm_format_fn's canonical form). */
export const fnOptions = (kinds: Record<string, Kind>): string[] => Object.entries(kinds).flatMap(([name, k]) =>
  k.cap ? Array.from({ length: k.cap }, (_, i) => `${name}.${i + 1}`) : [name]);
export const FN_OPTIONS: string[] = fnOptions(KINDS);

export interface Fn { kind: string; ch: number }

/** pinmap.c pm_parse_fn: "kind" | "kind.N"; a bare repeatable kind = ch 1.
 *  null = the board would refuse it as unparseable. */
export function parseFn(s: string | null | undefined, kinds: Record<string, Kind> = KINDS): Fn | null {
  const v = s ?? "none"; // no trim: pm_parse_fn refuses " pir.1" too
  const [name, ch, extra] = v.split(".");
  const k = kinds[name];
  if (!k || extra !== undefined) return null;
  if (ch === undefined) return { kind: name, ch: k.cap ? 1 : 0 };
  if (!/^[1-9]$/.test(ch) || !k.cap || Number(ch) > k.cap) return null;
  return { kind: name, ch: Number(ch) };
}

/** pinmap.c pm_format_fn — the form the board echoes. */
export function formatFn(f: Fn, kinds: Record<string, Kind> = KINDS): string {
  return f.kind === "none" ? "none" : kinds[f.kind]?.cap ? `${f.kind}.${f.ch}` : f.kind;
}

// ── slots — pinmap.c NATIVE_GPIO[], pm_slot_traits() ────────────────────────

export const T_PWM = 0x01;
export const T_IN = 0x02;
export const T_ADC = 0x04;
export const T_WAKE = 0x08; // RTC GPIO
export const T_SD = 0x10; // the Sense microSD pins

/** d0..d7 = GPIO 1–6, 43, 44; d8..d10 = GPIO 7, 8, 9 (microSD). */
export const NATIVE_GPIO = [1, 2, 3, 4, 5, 6, 43, 44, 7, 8, 9];
export const XP_MAX = 4;
export const XP_PINS = 8;

export const NATIVE_SLOTS = NATIVE_GPIO.map((_, i) => `d${i}`);
export const xpSlots = (k: number) => Array.from({ length: XP_PINS }, (_, p) => `x${k}${p}`);

/** "x13" → 1, a native slot → 0 (pm_slot_xp). */
export function slotXp(slot: string): number {
  return slot[0] === "x" ? Number(slot[1]) : 0;
}

/** app_config.c: slots whose load is ON while the pin is released, per board
 *  (rev4: x17 radio 5 V, 100 k pull-up; garden: d10 LED enable). */
const RELEASED_ON: Record<string, string[]> = { rev4: ["x17"], "rev4.4": ["x17"], garden: ["d10"] };

/** pm_slot_traits(), hand copy. */
function handTraits(slot: string): number {
  if (slotXp(slot)) return T_IN;
  const s = Number(slot.slice(1));
  const g = NATIVE_GPIO[s];
  let t = T_PWM | T_IN;
  if (g >= 1 && g <= 10) t |= T_ADC; // ADC1
  if (g >= 0 && g <= 21) t |= T_WAKE; // RTC GPIO
  if (s >= 8) t |= T_SD;
  return t;
}

/** The rules a board is checked against: the hand-copied table (HAND) or what
 *  the board itself publishes in meta/pins (rulesFromMeta, #127). */
export interface XpRule { min: number; max: number; reserved: number[] }
export interface Rules {
  kinds: Record<string, Kind>;
  gpio: number[]; // native slot -> GPIO
  traits: (slot: string) => number;
  xp: Record<string, XpRule>;
  releasedOn: Record<string, string[]>;
  fromBoard: boolean;
}

export const HAND: Rules = {
  kinds: KINDS,
  gpio: NATIVE_GPIO,
  traits: handTraits,
  xp: {
    tca9534: { min: 0x20, max: 0x27, reserved: [] },
    pcf8574: { min: 0x20, max: 0x27, reserved: [] },
    pcf8574a: { min: 0x38, max: 0x3f, reserved: [0x3c] }, // 0x3C is the OLED
  },
  releasedOn: RELEASED_ON,
  fromBoard: false,
};

export const slotTraits = (slot: string, r: Rules = HAND): number => r.traits(slot);

// ── context the setter checks against — app_config.c pm ctx ────────────────

export const XP_TYPES = ["none", "tca9534", "pcf8574", "pcf8574a"] as const;
export type XpType = (typeof XP_TYPES)[number];

export interface Ctx {
  board: string; // auto | classic | rev4 | rev4.4 | garden
  sd_enabled: boolean;
  xp: Record<number, { type: XpType; addr: number; irq: boolean }>;
  inv: Record<string, boolean>; // pin_<slot>_inv
  rules?: Rules; // the board's own (meta/pins) — absent = HAND
}

/** The board's default xpK_addr (app_config.c XP_KNOBS). */
export const xpDefaultAddr = (k: number) => 0x1f + k;

/** pinmap.c released_on(): a PCF8574 pin powers up high → on unless inv. */
function releasedOn(c: Ctx, slot: string): boolean {
  const k = slotXp(slot);
  if (k && (c.xp[k]?.type === "pcf8574" || c.xp[k]?.type === "pcf8574a")) return !c.inv[slot];
  return ((c.rules ?? HAND).releasedOn[c.board] ?? []).includes(slot);
}

// ── warnings — pinmap.h PM_W_* (stable values: the state/pins contract) ────

export const W = {
  WAKE_ON_XP: 0x0001,
  POLLED: 0x0002,
  NEEDS_PULLUP: 0x0004,
  LEVEL_DIGITAL: 0x0008,
  BOOT_GLITCH: 0x0010,
  RELEASED_ON: 0x0020,
  DUPLICATE: 0x0100, // boot: also ok=false
  HALF_PAIR: 0x0200,
  DANGLING_PWR: 0x0400,
  PUMP_MAX_ON: 0x0800, // top-level map_warn only
  UNGUARDED: 0x1000,
} as const;

/** [bit, cs, en] — labels for the editor and the live state/pins column. */
export const WARN_TEXT: [number, string, string][] = [
  [W.WAKE_ON_XP, "na expandéru nevzbudí z hibernace", "on an expander: won't wake hibernate"],
  [W.POLLED, "vstup expandéru bez xpK_irq — jen polling", "expander input without xpK_irq: polled"],
  [W.NEEDS_PULLUP, "TCA9534: potřebuje vnější pull-up", "TCA9534: needs an external pull-up"],
  [W.LEVEL_DIGITAL, "bez ADC — čte se jako plovák (digitálně)", "no ADC: read as a float switch"],
  [W.BOOT_GLITCH, "d6/d7 cuknou při bootu (UART0)", "d6/d7 toggle at boot (UART0)"],
  [W.RELEASED_ON, "napájení na pinu, který je v klidu ZAPNUTÝ", "power on a pin that is ON while released"],
  [W.DUPLICATE, "stejná funkce už je na dřívějším slotu — tento se nepoužije",
   "same function on an earlier slot: this one is unused"],
  [W.HALF_PAIR, "chybí druhá polovina páru (SDA/SCL, TX/RX)", "the other half of the pair is missing"],
  [W.DANGLING_PWR, "napájecí větev není namapovaná (power.N)", "supply rail not mapped (power.N)"],
  [W.PUMP_MAX_ON, "pump_max_on > 1", "pump_max_on > 1"],
  [W.UNGUARDED, "čerpadlo bez hladinového čidla (level.N / level.1)", "pump without a level sensor (level.N / level.1)"],
];

// ── per-slot check — pinmap.c pm_check_set() ───────────────────────────────

/** Warnings of the live column that the check column does not already show
 *  (#194): the same text must not appear twice in one row. */
export function liveOnlyWarn(check: number, live: number): number {
  return live & ~check;
}

export interface Check { refuse: string | null; warn: number }

/** refuse = the board's own reason string (pinmap.c refuse()). */
export function checkSet(c: Ctx, slot: string, f: Fn): Check {
  const r: Check = { refuse: null, warn: 0 };
  const no = (why: string): Check => ({ refuse: why, warn: 0 });
  if (f.kind === "none") return r;
  const rules = c.rules ?? HAND;
  const kd = rules.kinds[f.kind];
  if (!kd) return no("unknown function");
  if ((kd.cap === 0) !== (f.ch === 0) || f.ch > kd.cap) return no("bad channel");
  const fl = kd.flags;
  const t = rules.traits(slot);
  const k = slotXp(slot);
  if (k) {
    const xp = c.xp[k];
    if (!xp || xp.type === "none") return no("expander not configured");
    if (fl & K_NATIVE) return no("native pads only (bus, PWM, sonar, irq)");
    if (fl & K_ADC) return no("needs an ADC pad");
    if (fl & K_WAKE) r.warn |= W.WAKE_ON_XP;
    if (fl & K_IN) {
      if (!xp.irq) r.warn |= W.POLLED;
      if (xp.type === "tca9534" && (f.kind === "reed" || f.kind === "button")) r.warn |= W.NEEDS_PULLUP;
    }
    if (f.kind === "level") r.warn |= W.LEVEL_DIGITAL;
  } else {
    if (fl & K_XP) return no("expander pins only");
    if (t & T_SD && c.sd_enabled) return no("microSD pin while sd_enabled");
    if (fl & K_WAKE && !(t & T_WAKE)) return no("wake source needs an RTC pad");
    if (fl & K_ADC && !(t & T_ADC)) return no("needs an ADC pad");
    if (fl & K_ADCPREF && !(t & T_ADC)) r.warn |= W.LEVEL_DIGITAL;
    if ((f.kind === "pump" || f.kind === "power") && (slot === "d6" || slot === "d7")) r.warn |= W.BOOT_GLITCH;
  }
  if (f.kind === "pump" && releasedOn(c, slot))
    return no("pump on a pin that is ON while released (PCF8574 needs inv)");
  if (f.kind === "chg_ce" && releasedOn(c, slot)) return no("charger /CE on a pin that is ON while released");
  if (f.kind === "power" && releasedOn(c, slot)) r.warn |= W.RELEASED_ON;
  return r;
}

// ── expanders — pinmap.c pm_check_xp() ─────────────────────────────────────

export function checkXp(c: Ctx, k: number): string | null {
  const x = c.xp[k];
  if (!x || x.type === "none") return null;
  const a = x.addr;
  const rule = (c.rules ?? HAND).xp[x.type];
  if (rule) {
    const hex = (n: number) => `0x${n.toString(16).toUpperCase()}`;
    if (!(a >= rule.min && a <= rule.max)) return `${x.type.toUpperCase()} address must be ${hex(rule.min)}..${hex(rule.max)}`;
    if (rule.reserved.includes(a)) return a === 0x3c ? "0x3C is the OLED" : `${hex(a)} is reserved`;
  }
  for (let j = 1; j <= XP_MAX; j++)
    if (j !== k && c.xp[j] && c.xp[j].type !== "none" && c.xp[j].addr === a)
      return "another expander has this address";
  return null;
}

// ── the whole map — pinmap.c pm_resolve() ──────────────────────────────────

export interface SlotResult extends Check { available: boolean }

/** Slots in the firmware's slot order (d0..d10, x10..x47); `fn` and `pwr`
 *  per slot. The first slot of a duplicate (kind, ch) wins, the rest warn —
 *  warn only: swapping soil.1/soil.2 takes two sets and must not be refused
 *  halfway (PINMAP_V2 §5). */
export function resolve(c: Ctx, slots: string[], fn: Record<string, Fn>,
                        pwr: Record<string, number>): Record<string, SlotResult> {
  const out: Record<string, SlotResult> = {};
  const seen = new Set<string>();
  const key = (f: Fn) => `${f.kind}.${f.ch}`;
  for (const s of slots) {
    const f = fn[s];
    if (!f || f.kind === "none") continue;
    const ck = checkSet(c, s, f);
    out[s] = { ...ck, available: false };
    if (ck.refuse) continue;
    if (seen.has(key(f))) { out[s].warn |= W.DUPLICATE; continue; }
    seen.add(key(f));
    out[s].available = true;
  }
  for (const s of slots) {
    if (!out[s]?.available) continue;
    const f = fn[s];
    const pair = (c.rules ?? HAND).kinds[f.kind]?.pair;
    if (pair && !seen.has(`${pair}.0`)) out[s].warn |= W.HALF_PAIR;
    if (f.kind === "pump" && !seen.has(`level.${f.ch}`) && !seen.has("level.1")) out[s].warn |= W.UNGUARDED;
  }
  for (const s of slots) {
    const rail = pwr[s] ?? 0;
    const f = fn[s];
    if (rail && f && f.kind !== "none" && (rail > 8 || !seen.has(`power.${rail}`)))
      (out[s] ??= { refuse: null, warn: 0, available: false }).warn |= W.DANGLING_PWR;
  }
  return out;
}

// ── apply order — fw (#125), mirrored in the manager's _BATCH_PHASES ──────

/** The setter checks each pin against the current board/xp/sd/inv cache, so
 *  those go first; the server sorts the batch the same way. */
export const APPLY_ORDER: RegExp[] = [
  /^board$/,
  /^xp(\d+_(type|addr|irq)|_poll_ms)$/,
  /^sd_enabled$/,
  /^pin_[dx]\d+_inv$/,
  /^pin_[dx]\d+$/,
  /^pin_[dx]\d+_pwr$/,
];
export const applyPhase = (key: string) => {
  const i = APPLY_ORDER.findIndex((rx) => rx.test(key));
  return i < 0 ? APPLY_ORDER.length : i;
};

/** Pins filter (#199): "only used" keeps mapped slots plus anything being edited
 *  or refused, so a change can never vanish from under the user. */
export function pinRowVisible(usedOnly: boolean, mapped: boolean, changed: boolean, refused: boolean): boolean {
  return !usedOnly || mapped || changed || refused;
}

// ── rules from the board's retained meta/pins (#127) ────────────────────────

const FLAG_BITS: Record<string, number> = {
  in: K_IN, out: K_OUT, wake: K_WAKE, pwm: K_PWM, adc: K_ADC, adcpref: K_ADCPREF, native: K_NATIVE, xp: K_XP,
};
const TRAIT_BITS: Record<string, number> = { pwm: T_PWM, in: T_IN, adc: T_ADC, wake: T_WAKE, sd: T_SD };
/** meta/pins `warn` names -> this file's W bits. A board whose numbers differ
 *  from ours speaks another contract: its meta is not used. */
const WARN_NAMES: Record<string, number> = {
  wake_on_xp: W.WAKE_ON_XP, polled: W.POLLED, needs_pullup: W.NEEDS_PULLUP, level_digital: W.LEVEL_DIGITAL,
  boot_glitch: W.BOOT_GLITCH, released_on: W.RELEASED_ON, duplicate: W.DUPLICATE, half_pair: W.HALF_PAIR,
  dangling_pwr: W.DANGLING_PWR, pump_max_on: W.PUMP_MAX_ON, unguarded: W.UNGUARDED,
};

const bits = (names: unknown, table: Record<string, number>): number | null => {
  if (!Array.isArray(names)) return null;
  let v = 0;
  for (const n of names) {
    if (typeof n !== "string" || !(n in table)) return null; // an unknown flag: not our format
    v |= table[n];
  }
  return v;
};

/** Rules from a board's meta/pins JSON (format v1); null = unusable (absent,
 *  malformed, another version or contract) -> the caller keeps HAND. */
export function rulesFromMeta(m: unknown): Rules | null {
  try {
    const j = m as Record<string, any> | null;
    if (!j || j.v !== 1 || !Array.isArray(j.kinds) || !Array.isArray(j.slots)) return null;
    const kinds: Record<string, Kind> = { none: { cap: 0, flags: 0 } };
    for (const k of j.kinds) {
      const flags = bits(k.f, FLAG_BITS);
      if (typeof k.n !== "string" || !Number.isInteger(k.cap) || flags === null) return null;
      kinds[k.n] = { cap: k.cap, flags, ...(typeof k.pair === "string" ? { pair: k.pair } : {}) };
    }
    const gpio: number[] = [];
    const nativeTraits: number[] = [];
    j.slots.forEach((s: any, i: number) => {
      const tr = bits(s.t, TRAIT_BITS);
      if (s.s !== `d${i}` || !Number.isInteger(s.gpio) || tr === null) throw new Error("slot");
      gpio.push(s.gpio);
      nativeTraits.push(tr);
    });
    const xt = bits(j.xslot?.t, TRAIT_BITS);
    if (xt === null) return null;
    // "warn" is {"<bit>":"name"}: check it the right way round
    for (const [bit, name] of Object.entries(j.warn ?? {})) {
      if (typeof name === "string" && name in WARN_NAMES && WARN_NAMES[name] !== Number(bit)) return null;
    }
    const xp: Record<string, XpRule> = {};
    for (const [type, r] of Object.entries(j.xp ?? {}) as [string, any][]) {
      if (!Number.isInteger(r.min) || !Number.isInteger(r.max) || !Array.isArray(r.reserved)) return null;
      xp[type] = { min: r.min, max: r.max, reserved: r.reserved.map(Number) };
    }
    const releasedOn: Record<string, string[]> = {};
    for (const [board, slots] of Object.entries(j.released_on ?? {}) as [string, any][]) {
      if (!Array.isArray(slots)) return null;
      releasedOn[board] = slots.map(String);
    }
    return {
      kinds, gpio,
      traits: (slot) => (slotXp(slot) ? xt : nativeTraits[Number(slot.slice(1))] ?? 0),
      xp, releasedOn, fromBoard: true,
    };
  } catch {
    return null;
  }
}

/** state/pins xp "park" (fw #226): the expander pins with no function, which the
 *  board drives LOW as outputs — as slot names, "x1p" for expander k. */
export const parkedSlots = (k: number, park: number | undefined): string[] =>
  Array.from({ length: 8 }, (_, p) => p).filter((p) => ((park ?? 0) >> p) & 1).map((p) => `x${k}${p}`);
