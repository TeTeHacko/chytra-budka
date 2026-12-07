// Human-readable rendering of the raw MQTT state values on the device page.
import { lang, t } from "./i18n";

// [cs, en]
const LABELS: Record<string, [string, string]> = {
  uptime_s: ["Doba běhu", "Uptime"],
  power: ["Napájecí větve", "Power rails"],  // state/power (#85)
  pins: ["Mapa pinů", "Pin map"],            // state/pins (#84)
  heap_free: ["Volná RAM", "Free RAM"],
  temp: ["Teplota", "Temperature"],
  humidity: ["Vlhkost", "Humidity"],
  temp_ext: ["Teplota venku", "Outdoor temperature"],
  humidity_ext: ["Vlhkost venku", "Outdoor humidity"],
  mcu_temp: ["Teplota čipu", "Chip temperature"],
  rssi: ["WiFi signál", "WiFi signal"],
  rms_dbfs: ["Hlasitost (RMS)", "Loudness (RMS)"],
  burst_count: ["Audio bursty", "Audio bursts"],
  chunks_sent: ["Odeslané audio bloky", "Audio chunks sent"],
  capture_count: ["Počet fotek", "Photos taken"],
  motion: ["Pohyb", "Motion"],
  motion_count: ["Počet pohybů", "Motion events"],
  reed: ["Víko", "Lid"],
  reed_count: ["Pohyby víka od startu", "Lid moves since boot"],
  streaming: ["Audio stream", "Audio stream"],
  audio_active: ["Audio", "Audio"],
  ambient_agc: ["Okolní světlo (AGC)", "Ambient light (AGC)"],
  reset_reason: ["Důvod posledního startu", "Last reset reason"],
  net: ["Síť", "Network"],
  enroll: ["Certifikát (enroll)", "Certificate (enroll)"],
  endpoint: ["Endpointy", "Endpoints"],
  wifi: ["WiFi", "WiFi"],
  soc: ["Baterie", "Battery"],
  v_bat: ["Napětí baterie", "Battery voltage"],
  crate: ["Nabíjení / vybíjení", "Charge / discharge rate"],
  distance_cm: ["Vzdálenost", "Distance"],
  soil_moist: ["Vlhkost půdy", "Soil moisture"],
  solar_v: ["Solár napětí", "Solar voltage"],
  solar_i: ["Solár proud", "Solar current"],
  solar_p: ["Solár výkon", "Solar power"],
  profile: ["Energetický profil", "Power profile"],
  ota: ["OTA", "OTA"],
};

const SUBKEY_LABELS: Record<string, [string, string]> = {
  tier: ["úroveň", "tier"],
  mqtt: ["MQTT", "MQTT"],
  auth: ["přihlášení", "auth"],
  ota: ["OTA", "OTA"],
  relay: ["audio relay", "audio relay"],
  enroll: ["enroll", "enroll"],
  candidate: ["čeká změna endpointů", "endpoint change pending"],
  eku_client: ["klientský cert", "client certificate"],
  cert_days: ["cert platí ještě", "certificate valid for"],
  ip: ["IP adresa", "IP address"],
  host: ["jméno", "host name"],
  https: ["HTTPS", "HTTPS"],
  status: ["stav", "status"],
  reason: ["důvod", "reason"],
};

const tr = (pair: [string, string] | undefined, fallback: string): string =>
  pair ? t(pair[0], pair[1]) : fallback;

const UNITS: Record<string, string> = {
  temp: "°C",
  temp_ext: "°C",
  mcu_temp: "°C",
  humidity: "%",
  humidity_ext: "%",
  rssi: "dBm",
  rms_dbfs: "dBFS",
  soc: "%",
  v_bat: "V",
  distance_cm: "cm",
  soil_moist: "%",
  solar_v: "V",
  solar_i: "A",
  solar_p: "W",
};

export function label(key: string): string {
  return tr(LABELS[key], key);
}

/** The UI's own label for a state key, or null when it has none.
 *  Multi-instance kinds (#139): `<key>_<N>` is instance N of `<key>` and reads
 *  "<label> N"; the plain key is instance 1 and reads "<label> 1" only when a
 *  `<key>_<N>` sibling exists (`keys` = every state key of the device). */
export function knownLabel(key: string, keys?: Iterable<string>): string | null {
  if (LABELS[key]) {
    const all = keys ? new Set(keys) : null;
    const multi = all && [...all].some((k) => k.startsWith(`${key}_`) && /^\d+$/.test(k.slice(key.length + 1)));
    return multi ? `${tr(LABELS[key], key)} 1` : tr(LABELS[key], key);
  }
  const m = key.match(/^(.+)_(\d+)$/);
  return m && LABELS[m[1]] ? `${tr(LABELS[m[1]], m[1])} ${m[2]}` : null;
}

export function fmtDuration(totalS: number): string {
  if (!Number.isFinite(totalS) || totalS < 0) return "—";
  const d = Math.floor(totalS / 86400);
  const h = Math.floor((totalS % 86400) / 3600);
  const m = Math.floor((totalS % 3600) / 60);
  const s = Math.floor(totalS % 60);
  if (d) return `${d} ${t("d", "d")} ${h} h ${m} min`;
  if (h) return `${h} h ${m} min`;
  if (m) return `${m} min ${s} s`;
  return `${s} s`;
}

function fmtBytes(n: number): string {
  if (n >= 1024 * 1024) return `${(n / 1024 / 1024).toFixed(1)} MB`;
  if (n >= 1024) return `${(n / 1024).toFixed(0)} kB`;
  return `${n} B`;
}

function fmtScalar(v: unknown): string {
  if (v === true) return t("ano", "yes");
  if (v === false) return t("ne", "no");
  if (v === null || v === undefined || v === "") return "—";
  if (Array.isArray(v) && v.length === 0) return "—";
  // nested arrays/objects: compact JSON, never "[object Object]" (#103)
  if (typeof v === "object") return JSON.stringify(v);
  return String(v);
}

/** One pin map v2 slot of state/pins (pins.c) → "mc_tx · inv · power 1 …". */
function fmtPinSlot(x: Record<string, unknown>): string {
  const parts = [String(x.fn ?? "?")];
  if (x.inv) parts.push(t("invertovaný", "inverted"));
  if (x.pwr) parts.push(`${t("napájení", "power")} ${String(x.pwr)}`);
  if (x.ok === false) parts.push(t("⚠ nedostupný", "⚠ unavailable"));
  if (x.w) parts.push(`${t("varování", "warning")} 0x${Number(x.w).toString(16)}`);
  return parts.join(" · ");
}

const isPinSlot = (x: unknown): x is Record<string, unknown> =>
  typeof x === "object" && x !== null && typeof (x as Record<string, unknown>).s === "string" &&
  "fn" in (x as Record<string, unknown>);

/** One rail of state/power (pin map v2 power.N, #85 / PINMAP_V2 §6.5) →
 *  ["power 1 (d5)", "on · demand · held 2 · forced off"]. */
const isRail = (x: unknown): x is Record<string, unknown> =>
  typeof x === "object" && x !== null && typeof (x as Record<string, unknown>).ch === "number" &&
  "mode" in (x as Record<string, unknown>);

function fmtRail(r: Record<string, unknown>): [string, string] {
  const parts = [r.on ? t("zapnuto", "on") : t("vypnuto", "off"), String(r.mode ?? "?")];
  if (typeof r.refs === "number" && r.refs > 0) parts.push(`${t("drží", "held")} ${r.refs}`);
  if (r.ovr === "on") parts.push(t("vynuceně zapnuto", "forced on"));
  if (r.ovr === "off") parts.push(t("vynuceně vypnuto", "forced off"));
  return [`${t("napájení", "power")} ${String(r.ch)}${r.s ? ` (${String(r.s)})` : ""}`, parts.join(" · ")];
}

/** One value → either a plain string or a list of [label, value] sub-rows
 *  (JSON objects such as state/net). */
export function humanize(key: string, raw: string): string | [string, string][] {
  const v0 = raw.trim();
  if (v0.startsWith("{")) {
    try {
      const obj = JSON.parse(v0) as Record<string, unknown>;
      // state/pins: one sub-row per mapped slot instead of a JSON array (#103)
      return Object.entries(obj).flatMap(([k, x]): [string, string][] => {
        if (Array.isArray(x) && x.length > 0 && x.every(isPinSlot))
          return x.map((sl) => [String(sl.s), fmtPinSlot(sl)]);
        if (Array.isArray(x) && x.length > 0 && x.every(isRail))
          return x.map(fmtRail);
        if (k === "cert_days" && typeof x === "number")
          return [[tr(SUBKEY_LABELS[k], k), x < 0 ? t("žádný cert", "no certificate") : `${x} ${t("dní", "days")}`]];
        return [[tr(SUBKEY_LABELS[k], k), fmtScalar(x)]];
      });
    } catch {
      /* not JSON after all */
    }
  }
  const v = v0;
  const n = Number(v);
  if (key === "uptime_s" && Number.isFinite(n)) return fmtDuration(n);
  if (key === "heap_free" && Number.isFinite(n)) return fmtBytes(n);
  if (v === "ON") return t("zapnuto", "on");
  if (v === "OFF") return t("vypnuto", "off");
  if (key === "reed" && v === "OPEN") return t("otevřené", "open");
  if (key === "reed" && v === "CLOSED") return t("zavřené", "closed");
  const unit = UNITS[key];
  return unit ? `${v} ${unit}` : v;
}

/** Epoch seconds → "před 5 min" / "5 min ago". */
export function fmtAgo(epochS: number): string {
  const d = Date.now() / 1000 - epochS;
  return d < 5 ? t("právě teď", "just now")
    : lang.value === "cs" ? `před ${fmtDuration(d)}` : `${fmtDuration(d)} ago`;
}

const pad2 = (n: number) => String(n).padStart(2, "0");

/** Date → "YYYY-MM-DD" (local). One date format in both UIs: ISO, whatever
 *  the browser locale — as on the board and in the photo captions (#90). */
export function isoDay(d: Date): string {
  return `${d.getFullYear()}-${pad2(d.getMonth() + 1)}-${pad2(d.getDate())}`;
}

/** Epoch seconds → local 24 h "HH:MM", with the ISO date when not today. */
export function fmtClock(epochS: number): string {
  const d = new Date(epochS * 1000);
  const hm = `${pad2(d.getHours())}:${pad2(d.getMinutes())}`;
  return d.toDateString() === new Date().toDateString() ? hm : `${isoDay(d)} ${hm}`;
}

/** Sleeping board → "wakes ~HH:MM", or "due HH:MM" once that time has
 *  passed (it never says "wakes" about the past, #90); "" when unknown. */
export function fmtWake(nextWakeS: number | null, dsAt: number | null): string {
  const at = wakeAt(nextWakeS, dsAt);
  if (!at) return "";
  return at > Date.now() / 1000
    ? `${t("probudí se ~", "wakes ~")}${fmtClock(at)}`
    : `${t("měla se probudit v", "was due at")} ${fmtClock(at)}`;
}

/** Sleeping board → estimated wake time (null when unknown). */
export function wakeAt(nextWakeS: number | null, dsAt: number | null): number | null {
  return nextWakeS != null && nextWakeS > 0 && dsAt ? dsAt + nextWakeS : null;
}

/** Local wall-clock "YYYY-MM-DDTHH:MM:SS" → "YYYY-MM-DD HH:MM:SS". */
export function fmtLocal(iso: string): string {
  const m = iso.match(/^(\d{4}-\d{2}-\d{2})T(\d{2}:\d{2}:\d{2})/);
  return m ? `${m[1]} ${m[2]}` : iso;
}
