import { frameLabel } from "../coredump";
import { signal } from "@preact/signals";
import { useEffect, useRef, useState } from "preact/hooks";
import { api, ApiError } from "../api";
import { deviceCrumb, photoBump, showToast } from "../store";
import { fmtAgo, fmtClock, fmtLocal, fmtWake, humanize, knownLabel, label } from "../human";
import { lang, locale, t } from "../i18n";
import { photoCaption, photoMetaLine } from "../caption";
import { defaultValue, description, differsFromDefault, isDefault } from "../knobDefault";
import type { Charger, ConfigItem, DeviceDetail, EnrollPending, KnobGroup, PhotoRow } from "../types";
import { ConfirmButton } from "./confirm";
import { PinEditor } from "./pins";
import { chargerRows, powerNote } from "../power";
import { PREF, readPref, writePref } from "../prefs";
import { CheckFilter, ClearFilters, FilterBar } from "./filterbar";
import { canCycle, railPayload, railsView } from "../rails";
import { stopLiveWhenHidden } from "../idleLive";
import { i2cView, logControls, splitLogPrev } from "../i2c";
import { PhotoBrowser } from "./photobrowser";
import { Notes } from "./melodies";
import { BoardLink, LocalLinks, LoginForm, Presence, Profile, StatusDot, StatusPill, hideUntilLoaded, rssiBars } from "./grid";

type Tab = "overview" | "controls" | "config" | "pins" | "photos";
const TABS: Tab[] = ["overview", "controls", "config", "pins", "photos"];

export function DeviceView({ id }: { id: string }) {
  const [dev, setDev] = useState<DeviceDetail | null>(null);
  const [missing, setMissing] = useState(false);
  const [tab, setTabState] = useState<Tab>(() => readPref<Tab>(PREF.tab, TABS, "overview"));
  const setTab = (tb: Tab) => { setTabState(tb); writePref(PREF.tab, tb); }; // the last tab is remembered
  const [liveOn, setLiveOn] = useState(false); // live plays in the photo's box (#188)
  useEffect(() => (liveOn ? stopLiveWhenHidden(document, () => setLiveOn(false)) : undefined), [liveOn]);

  // A transient error keeps the last good state; only a 404 says "gone".
  const load = () =>
    api.get<DeviceDetail>(`/api/devices/${id}`)
      .then((d) => { setDev(d); setMissing(false); })
      .catch((e) => {
        if (e instanceof ApiError && e.status === 404) { setDev(null); setMissing(true); }
      });

  useEffect(() => {
    setDev(null);
    setMissing(false);
    setLiveOn(false);
    load();
    const t = setInterval(load, 5000);
    return () => clearInterval(t);
  }, [id]);

  useEffect(() => {
    deviceCrumb.value = { id, name: dev && dev.device_id === id ? dev.name || "" : "" };
    return () => { deviceCrumb.value = null; };
  }, [id, dev?.name, dev?.device_id]);

  if (missing)
    return (
      <p class="muted center">
        {t(`Zařízení ${id} manager nezná (smazané, nebo se ještě neozvalo).`,
           `The manager does not know ${id} (removed, or not heard from yet).`)}{" "}
        <a href="#/">{t("← zpět", "← back")}</a>
      </p>
    );
  if (!dev || dev.device_id !== id) return <p class="muted center">{t("Načítám", "Loading")} {id}…</p>;
  const bump = photoBump.value[id] ?? 0;

  return (
    <div class="device">
      <div class="device-head">
        <div class="hero">
          <div class="frame thumb big">
            {liveOn ? (
              <>
                <LiveFrame id={id} />
                <LiveStatus id={id} />
              </>
            ) : (
              <>
                <img
                  src={`/api/devices/${id}/photo/latest?b=${bump}`}
                  {...hideUntilLoaded}
                  alt=""
                />
                {photoCaption(liveOn, dev.latest_photo) && <div class="cap">{photoCaption(liveOn, dev.latest_photo)}</div>}
              </>
            )}
          </div>
        </div>
        <div class="side">
          <h1>
            <StatusDot status={dev.status} /> {dev.name || id}
            {dev.name && <span class="muted"> {id}</span>}
          </h1>
          <div class="statline">
            <StatusPill d={dev} />
            {dev.soc && <span>🔋 {Math.round(parseFloat(dev.soc))} %</span>}
            {dev.rssi && <span>📶 {rssiBars(dev.rssi)} ({dev.rssi} dBm)</span>}
            {dev.fw_version && <span class="muted">fw {dev.fw_version}</span>}
            <Presence d={dev} />
            <Profile p={dev.profile} />
          </div>
          <LocalLinks id={id} url={dev.local_url} ipUrl={dev.local_ip_url} full />
          <NameEditor id={id} name={dev.name} onSaved={load} />
          <div class="actions hero-actions">
            <button disabled={dev.status !== "online"} onClick={() => sendCommand(id, "photo")}>
              📷 {t("Vyfotit", "Take a photo")}
            </button>
            <div class="seg" role="radiogroup" aria-label={t("Zobrazení", "View")}>
              <label class={!liveOn ? "on" : ""}>
                <input type="radio" name="view" checked={!liveOn} onChange={() => setLiveOn(false)} />
                🖼 {t("Fotka", "Photo")}
              </label>
              <label class={liveOn ? "on" : ""}>
                <input type="radio" name="view" checked={liveOn} disabled={dev.status !== "online" && !liveOn}
                  onChange={() => setLiveOn(true)} />
                📺 {t("Živě", "Live")}
              </label>
            </div>
          </div>
          {dev.status !== "online" && <p class="hint">{t("budka je offline", "the board is offline")}</p>}
        </div>
      </div>

      {dev.enroll_pending && <EnrollBanner p={dev.enroll_pending} onDone={load} />}
      {(dev.auth === "default" || dev.auth === "off") && (
        <div class="banner err">
          ⚠ {dev.auth === "off"
            ? t("Web budky nemá žádný login", "The board's web UI has no login")
            : t("Web budky má slabé heslo („cb“)", "The board's web UI has a weak password (\"cb\")")}{" "}
          — {t("kdokoli na síti uvidí stream, mikrofon i nastavení.",
               "anyone on the network can see the stream, the microphone and the settings.")}{" "}
          {dev.web_login_auto && dev.status === "online"
            ? <>{t("Manager mu login nastaví sám během pár sekund; když to nejde, nastav ho v záložce",
                   "The manager sets one by itself within seconds; if that does not happen, set it under")}{" "}
                <button class="link" onClick={() => setTab("controls")}>{t("Ovládání", "Controls")}</button>.</>
            : <>{t("Nastav login v záložce", "Set a login under")}{" "}
                <button class="link" onClick={() => setTab("controls")}>{t("Ovládání", "Controls")}</button>
                {dev.web_login_auto && t(" (nebo ho manager nastaví sám, až bude budka online).",
                                         " (or the manager sets one itself once the board is online).")}</>}
        </div>
      )}

      {/* ARIA tabs (#105): one tab stop, ← → Home End move between tabs */}
      <div class="tabs" role="tablist" aria-label={t("Sekce zařízení", "Device sections")}
           onKeyDown={(e: KeyboardEvent) => {
             const i = TABS.indexOf(tab);
             const j = e.key === "ArrowRight" ? (i + 1) % TABS.length
               : e.key === "ArrowLeft" ? (i - 1 + TABS.length) % TABS.length
               : e.key === "Home" ? 0 : e.key === "End" ? TABS.length - 1 : -1;
             if (j < 0) return;
             e.preventDefault();
             setTab(TABS[j]);
             document.getElementById(`tab-${TABS[j]}`)?.focus();
           }}>
        {TABS.map((tb) => (
          <button id={`tab-${tb}`} role="tab" aria-selected={tab === tb} aria-controls="tabpanel"
                  aria-label={tb === "config" ? t("Konfigurace", "Configuration") : undefined}
                  tabIndex={tab === tb ? 0 : -1} class={tab === tb ? "active" : ""} onClick={() => setTab(tb)}>
            {/* a phone shows the short label so the four fit one row (#108 P3);
                the button keeps the full name for screen readers */}
            {tb === "config" ? (
              <>
                <span class="tab-long">{t("Konfigurace", "Configuration")}</span>
                <span class="tab-short" aria-hidden="true">{t("Nastavení", "Config")}</span>
              </>
            ) : {
              overview: t("Přehled", "Overview"),
              controls: t("Ovládání", "Controls"),
              pins: t("Piny", "Pins"),
              photos: t("Fotky", "Photos"),
            }[tb]}
          </button>
        ))}
      </div>

      <div id="tabpanel" class="tabpanel" role="tabpanel" aria-labelledby={`tab-${tab}`}>
        {tab === "overview" && <Overview dev={dev} />}
        {tab === "controls" && <Controls dev={dev} onChanged={load} />}
        {tab === "config" && <ConfigEditor id={id} config={dev.config} groupsMeta={dev.cfg_groups} danger={dev.danger} onChanged={load}
                                                onPins={() => setTab("pins")} />}
        {tab === "pins" && <PinEditor dev={dev} onChanged={load} />}
        {tab === "photos" && <PhotoBrowser device={id} boardLink={<BoardLink id={id} path="/photos">{t("SD karta budky", "the board's SD card")}</BoardLink>} />}
      </div>
    </div>
  );
}

/** Live video through the manager (#67) — works from anywhere, not just the
 *  LAN: mounting the frame asks the board to push MJPEG (cmd/stream, renewed
 *  while the image is open); closing it lets the push lapse. In the card
 *  (#188) it plays in the box the last photo sits in. */
const liveSince = signal(0);
const liveNonce = signal(0);
function LiveFrame({ id }: { id: string }) {
  useEffect(() => {
    liveSince.value = Date.now();
    liveNonce.value = Date.now();
    return () => { liveNonce.value = 0; };
  }, [id]);
  return (
    <img class="live-img" src={`/api/devices/${id}/live.mjpg?n=${liveNonce.value}`} alt="" />
  );
}

function LiveStatus({ id }: { id: string }) {
  const [st, setSt] = useState<{ pushing: boolean; viewers: number; frame_age_s: number | null } | null>(null);
  useEffect(() => {
    const poll = () => api.get<typeof st>(`/api/devices/${id}/live`).then(setSt).catch(() => {});
    poll();
    const tm = setInterval(poll, 2000);
    return () => clearInterval(tm);
  }, [id]);
  const waiting = !st?.pushing && Date.now() - liveSince.value > 20000;
  // same caption strip as the photo's (#188)
  return (
    <div class="cap">
      {st?.pushing ? t("živě", "live") : t("čekám na budku…", "waiting for the board…")}
      {st?.frame_age_s != null && st.pushing && ` · ${t("snímek před", "frame")} ${st.frame_age_s} s`}
      {waiting && <> · {t("budka neposílá — starší firmware bez push videa, nebo nemá nastavené stream_url",
                          "the board does not push — older firmware without push video, or no stream_url set")}{" "}
        <button class="link" onClick={() => { liveSince.value = Date.now(); liveNonce.value = Date.now(); }}>{t("zkusit znovu", "retry")}</button></>}
    </div>
  );
}

function EnrollBanner({ p, onDone }: { p: EnrollPending; onDone: () => void }) {
  const decide = async (decision: "approve" | "deny") => {
    try {
      await api.post(`/api/enroll/${p.device_id}/${decision}`);
      showToast(decision === "approve"
        ? t("Schváleno — budka si cert vyzvedne při dalším pokusu",
            "Approved — the board picks up its certificate on its next try")
        : t("Zamítnuto", "Denied"));
      onDone();
    } catch (e) {
      showToast(`${t("Nepovedlo se", "Failed")}: ${e instanceof ApiError ? e.status : e}`);
    }
  };
  const why = p.reason === "rekey"
    ? t("Budka změnila klíč (factory reset?)", "The board changed its key (factory reset?)")
    : t("Budka žádá o certifikát", "The board asks for a certificate");
  return (
    <div class="banner">
      🔐 {why} — {t("čeká na schválení od", "waiting for approval since")}{" "}
      {fmtLocal(utcToLocal(p.created_at))}.
      <div class="hint">CN {p.cn} · {t("klíč", "key")} <code>{p.pubkey_fp.slice(0, 16)}…</code></div>
      <ConfirmButton danger={false} onYes={() => decide("approve")} yes={<>✅ {t("Schválit", "Approve")}</>}
                     question={t(`Schválit certifikát pro ${p.device_id}?`, `Approve the certificate for ${p.device_id}?`)}>
        ✅ {t("Schválit", "Approve")}
      </ConfirmButton>{" "}
      <ConfirmButton class="danger" onYes={() => decide("deny")} yes={t("Zamítnout", "Deny")}
                     question={t(`Zamítnout certifikát pro ${p.device_id}?`, `Deny the certificate for ${p.device_id}?`)}>
        {t("Zamítnout", "Deny")}
      </ConfirmButton>
    </div>
  );
}

function utcToLocal(iso: string): string {
  const d = new Date(iso);
  const pad = (n: number) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}T` +
    `${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`;
}

function NameEditor({ id, name, onSaved }: { id: string; name: string | null; onSaved: () => void }) {
  const [editing, setEditing] = useState(false);
  const [value, setValue] = useState(name ?? "");
  if (!editing)
    return (
      <button class="link" onClick={() => { setValue(name ?? ""); setEditing(true); }}>
        {name ? t("přejmenovat", "rename") : t("pojmenovat", "name it")}
      </button>
    );
  return (
    <form
      class="inline"
      onSubmit={async (e: Event) => {
        e.preventDefault();
        try {
          await api.patch(`/api/devices/${id}`, { name: value });
          setEditing(false);
          onSaved();
        } catch (err) {
          showToast(`${t("Přejmenování selhalo", "Rename failed")}: ${errText(err)}`);
        }
      }}
    >
      <input value={value} onInput={(e: Event) => setValue((e.target as HTMLInputElement).value)} />
      <button type="submit">{t("uložit", "save")}</button>
      <button type="button" class="link" onClick={() => setEditing(false)}>{t("zrušit", "cancel")}</button>
    </form>
  );
}

function Overview({ dev }: { dev: DeviceDetail }) {
  const rows: [string, string | [string, string][]][] = [];
  const prefix = `${dev.device_id}/state/`;
  const claimed = new Set<string>();
  // every state key of the board, to number multi-instance kinds (#139)
  const allKeys = [
    ...Object.values(dev.entities).map((e) =>
      e.state_topic?.startsWith(prefix) ? e.state_topic.slice(prefix.length) : e.object_id),
    ...Object.keys(dev.scalars),
  ];
  for (const e of Object.values(dev.entities)) {
    // cfg_* = a config key (the read-only sensor of a wiring key, #134): the Config/Pins tabs show it
    if (e.entity_category === "config" || e.component === "camera" || e.object_id.startsWith("cfg_")) continue;
    // the state/<key> the entity reads names and formats the row (#90)
    const key = e.state_topic?.startsWith(prefix) ? e.state_topic.slice(prefix.length) : e.object_id;
    // several entities can read one topic (a switch per power rail, all on
    // state/power, #85): one row per topic
    if (claimed.has(key)) continue;
    claimed.add(key);
    if (e.value == null || HIDDEN_KEYS.has(key)) continue;
    const h = humanize(key, e.value);
    // discovery carries its own unit; humanize() adds one only for known keys
    rows.push([knownLabel(key, allKeys) ?? e.name,
               typeof h === "string" && h === e.value.trim() && e.unit ? `${h} ${e.unit}` : h]);
  }
  // state topics no entity reads (a manager before #90 also kept claimed ones)
  for (const [k, v] of Object.entries(dev.scalars))
    if (!HIDDEN_KEYS.has(k) && !claimed.has(k)) rows.push([knownLabel(k, allKeys) ?? label(k), humanize(k, v.value)]);
  // no battery / charger / solar value at all: say why instead of leaving it
  // out (#167)
  const note = powerNote(dev.config?.["board"]?.value ?? undefined, dev.status, dev.charger, allKeys, t);
  if (note) rows.push(note);
  rows.sort((a, b) => a[0].localeCompare(b[0], locale()));
  const meters = Object.entries(dev.meters ?? {});
  return (
    <div class="cols">
      <table class="kv">
        <tbody>
          {rows.map(([k, v]) =>
            typeof v === "string" ? (
              <tr><td class="k">{k}</td><td>{v}</td></tr>
            ) : (
              <tr>
                <td class="k">{k}</td>
                <td>
                  <table class="kv">
                    <tbody>{v.map(([sk, sv]) => <tr><td class="k">{sk}</td><td>{sv}</td></tr>)}</tbody>
                  </table>
                </td>
              </tr>
            ))}
        </tbody>
      </table>
      <div>
        <DeviceFacts dev={dev} />
        {dev.charger && <ChargerTable c={dev.charger} />}
        <I2cTable dev={dev} />
        {meters.length > 0 && (
          <>
            <h2>{t("Měřáky", "Power meters")}</h2>
            <MeterTable dev={dev} />
          </>
        )}
        {dev.selftest && (
          <>
            <h2>Selftest {String(dev.selftest["summary"] ?? "")}</h2>
            <table class="kv">
              <tbody>
                {Object.entries(dev.selftest)
                  .filter(([, v]) => typeof v === "boolean")
                  .map(([k, v]) => (
                    <tr><td class="k">{k}</td><td class={v ? "ico ok" : "ico muted"}>{v ? "✓" : "—"}</td></tr>
                  ))}
              </tbody>
            </table>
          </>
        )}
        {/* the detail lives on the board (#79) — its status page, not the
            raw JSON endpoints behind it (#90) */}
        <p class="small">
          <BoardLink id={dev.device_id} path="/#status">
            {t("plný stav, senzory a diagnostika na budce", "full status, sensors and diagnostics on the board")}
          </BoardLink>
        </p>
      </div>
    </div>
  );
}

// state/* topics shown elsewhere — DeviceFacts renders ds/fw_version readably,
// availability is the status dot — not again as raw rows
const HIDDEN_KEYS = new Set(["ds", "fw_version", "availability"]);

/** Presence, firmware build, last boot and the sleep marker — retained topics
 *  the manager has but the entity list does not show. */
/** The collector's state for the newest crash dump (#214), in words. */
function coredumpStatus(s: string): string {
  const m: Record<string, [string, string]> = {
    requested: ["vyžádán od desky", "asked from the board"],
    undecodable: ["nelze dekódovat, zůstává na desce", "cannot be decoded, kept on the board"],
    "not-reported": ["dekódován, nenahlášen, zůstává na desce", "decoded, not reported, kept on the board"],
    "report-failed": ["dekódován, hlášení selhalo, zůstává na desce", "decoded, report failed, kept on the board"],
    "erase-pending": ["nahlášen, maže se", "reported, erasing"],
    erased: ["nahlášen a smazán", "reported and erased"],
  };
  const e = m[s];
  return e ? t(e[0], e[1]) : s;
}

function ChargerTable({ c }: { c: Charger }) {
  return (
    <>
      <h2>{t("Napájení", "Power supply")}</h2>
      <table class="kv">
        <tbody>{chargerRows(c, t).map(([k, v]) => <tr><td class="k">{k}</td><td>{v}</td></tr>)}</tbody>
      </table>
    </>
  );
}

function I2cTable({ dev }: { dev: DeviceDetail }) {
  const [log, setLog] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const id = dev.device_id;
  const buses = i2cView(dev.i2c);
  const prev = splitLogPrev(dev.log_prev);
  const rescan = async () => {
    try {
      await api.post(`/api/devices/${id}/command/i2c_rescan`);
      showToast(t("Sběrnice se znovu prohledávají", "Rescanning the buses"));
    } catch (e) {
      showToast(`${t("Rescan selhal", "Rescan failed")}: ${errText(e)}`);
    }
  };
  const getLog = async () => {
    setBusy(true);
    try {
      setLog((await api.post<{ text: string }>(`/api/devices/${id}/log`)).text);
    } catch (e) {
      setLog(null);
      showToast(`${t("Log se nepodařilo načíst", "Could not fetch the log")}: ${errText(e)}`);
    } finally {
      setBusy(false);
    }
  };
  const online = dev.status === "online";
  return (
    <>
      <h2>{t("I²C sběrnice", "I²C buses")}</h2>
      {buses.length === 0 && <p class="hint">{t("Zatím žádná data (starší firmware?).", "No data yet (older firmware?).")}</p>}
      {buses.map((b) => {
        const here = b.chips.filter((c) => c.ok);
        const gone = b.chips.filter((c) => !c.ok);
        return (
          <div key={b.name}>
            <table class="kv">
              <caption>{b.name} · {b.wired ? b.pins : t("nezapojeno", "not wired")}</caption>
              <tbody>
                {here.map((c) => <tr key={c.id}><td class="k">✓ {c.name}</td><td>0x{c.addr}</td></tr>)}
                {b.extra.length > 0 && (
                  <tr><td class="k">{t("Další odpovědi", "Other ACKs")}</td><td>{b.extra.map((a) => `0x${a}`).join(", ")}</td></tr>
                )}
              </tbody>
            </table>
            {gone.length > 0 && (
              <details>
                <summary>{t(`Nenalezeno: ${gone.length}`, `Not found: ${gone.length}`)}</summary>
                <table class="kv">
                  <tbody>{gone.map((c) => <tr key={c.id}><td class="k">✗ {c.name}</td><td>{t("chybí", "absent")} (0x{c.addr})</td></tr>)}</tbody>
                </table>
              </details>
            )}
          </div>
        );
      })}
      <div class="actions">
        <button disabled={!online} onClick={rescan}>{t("Znovu prohledat", "Rescan")}</button>
        <label class="check">
          <input type="checkbox" checked={log !== null} disabled={!online && log === null}
            onChange={(e) => (e.currentTarget.checked ? getLog() : setLog(null))} />
          {" "}{t("Zobrazit log desky", "Show the board log")}
        </label>
        {logControls(log).fetch === "refresh" && (
          <button disabled={!online || busy} onClick={getLog}>{t("Obnovit log", "Refresh log")}</button>
        )}
      </div>
      {log !== null && <pre class="logbox">{log.trim() || t("(prázdný)", "(empty)")}</pre>}
      {prev && (
        <details>
          <summary>{t("Konec předchozího startu", "End of the previous boot")}: {prev.head}</summary>
          <pre class="logbox">{prev.body.trim() || t("(bez řádků)", "(no lines)")}</pre>
        </details>
      )}
    </>
  );
}

function DeviceFacts({ dev }: { dev: DeviceDetail }) {
  const rows: [string, string][] = [];
  if (dev.last_seen) rows.push([t("Naposledy slyšena", "Last heard"), `${fmtAgo(dev.last_seen)} (${fmtClock(dev.last_seen)})`]);
  const ds = dev.ds;
  if (ds) {
    // the marker alone does not make it asleep: the status does (#90)
    const wake = fmtWake(dev.next_wake_s, dev.ds_at);
    rows.push([t("Spánek", "Sleep"), dev.status === "sleeping"
      ? `${t("spí", "sleeping")}${wake ? ` · ${wake}` : ""}`
      : t("vzhůru", "awake")]);
    if (ds["wake_count"] != null) rows.push([t("Probuzení", "Wake-ups"), `${ds["wake_count"]}${ds["reason"] ? ` · ${ds["reason"]}` : ""}`]);
  }
  const fw = dev.fw;
  if (fw) {
    if (fw["version"]) rows.push(["Firmware", fw["version"]]);
    if (fw["date"]) rows.push([t("Firmware sestaven", "Firmware built"), `${fw["date"]} ${fw["time"] ?? ""}`]);
    if (fw["idf_ver"]) rows.push(["ESP-IDF", fw["idf_ver"]]);
    if (fw["sha"]) rows.push(["ELF SHA", fw["sha"].slice(0, 16)]);
  }
  const b = dev.boot;
  if (b) {
    rows.push([t("Poslední start", "Last boot"), String(b["reset"] ?? "?")]);
    if (Number(b["consecutive_crashes"]) > 0)
      rows.push([t("Pádů za sebou", "Crashes in a row"), `⚠ ${b["consecutive_crashes"]}`]);
    if (b["power_loop"])
      rows.push([t("Smyčka restartů", "Reset loop"),
                 `⚠ ${t("opakované restarty po zapnutí, běží v úsporném režimu", "repeated power-on resets, running in low-power mode")}`]);
    const wiped = (dev.boots?.boots ?? []).filter((r) => r.wiped).slice(-1)[0];
    if (wiped)
      rows.push([t("Poslední tovární reset", "Last factory reset"), `${wiped.wiped} (boot #${wiped.seq})`]);
    if (b["coredump"]) rows.push(["Coredump", `⚠ ${b["coredump_bytes"]} B`]);
    const cdump = dev.coredump;
    if (cdump) {
      const top = cdump.frames.slice(0, 3).map(frameLabel).join(" ← ");
      rows.push([t("Poslední pád", "Last crash"),
                 `${coredumpStatus(cdump.status)}${cdump.reason ? ` · ${cdump.reason}` : ""}${cdump.task ? ` in ${cdump.task}` : ""}${top ? ` — ${top}` : ""}${cdump.detail && cdump.status !== "erased" ? ` (${cdump.detail})` : ""}`]);
    }
  }
  if (!rows.length) return null;
  return (
    <>
      <h2>{t("Stav", "State")}</h2>
      <table class="kv">
        <tbody>{rows.map(([k, v]) => <tr><td class="k">{k}</td><td>{v}</td></tr>)}</tbody>
      </table>
    </>
  );
}

function MeterTable({ dev }: { dev: DeviceDetail }) {
  const names = new Map((dev.ble_saved ?? []).map((m) => [m.id, m.name]));
  const fmt = (f: Record<string, { value: string }>, k: string, unit: string) =>
    f[k] ? `${f[k].value} ${unit}` : "—";
  return (
    <table class="kv">
      <thead>
        <tr><th>{t("měřák", "meter")}</th><th>U</th><th>I</th><th>P</th><th>{t("energie", "energy")}</th></tr>
      </thead>
      <tbody>
        {Object.entries(dev.meters).map(([mac, f]) => (
          <tr>
            <td class="k">{names.get(mac) ?? mac}</td>
            <td class="num">{fmt(f, "voltage", "V")}</td>
            <td class="num">{fmt(f, "current", "A")}</td>
            <td class="num">{fmt(f, "power", "W")}</td>
            <td class="num">{fmt(f, "energy", "Wh")}</td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

const authLabel = (a: string | null): string =>
  ({
    off: t("žádný login", "no login"),
    default: t("slabé heslo „cb“", "weak password \"cb\""),
    custom: t("vlastní", "custom"),
  })[a ?? ""] ?? t("neznámý (starší firmware)", "unknown (older firmware)");

async function sendCommand(id: string, name: string, payload?: string) {
  try {
    await api.post(`/api/devices/${id}/command/${name}`, payload ? { payload } : undefined);
    showToast(t(`Příkaz ${name} odeslán`, `Command ${name} sent`));
  } catch (e) {
    showToast(`${t(`Příkaz ${name} selhal`, `Command ${name} failed`)}: ${e instanceof ApiError ? e.status : e}`);
  }
}

const RAIL_WAIT_MS = 6000;

/** Power rails (#209): on / off / cycle per rail. "off" and "on" override the
 *  rail until the next mode change or reboot; cycle = off, 2 s, back to the mode. */
function Rails({ dev, send }: { dev: DeviceDetail; send: (name: string, payload?: string) => Promise<void> }) {
  const rails = railsView(dev.entities, dev.config);
  // The row shows the board's own state/power, never a guess: after a click it
  // says "sent…" until that rail's state changes (or RAIL_WAIT_MS passes), so
  // the board's lag does not look like an error.
  const [pending, setPending] = useState<Record<number, { sig: string; at: number }>>({});
  const [, tick] = useState(0);
  useEffect(() => {
    if (!Object.keys(pending).length) return;
    const tm = setInterval(() => tick((n) => n + 1), 1000);
    return () => clearInterval(tm);
  }, [pending]);
  const waiting = (r: { ch: number; on: boolean; ovr: string }) => {
    const p = pending[r.ch];
    return !!p && p.sig === `${r.on}|${r.ovr}` && Date.now() - p.at < RAIL_WAIT_MS;
  };
  const go = (r: { ch: number; on: boolean; ovr: string }, op: "on" | "off" | "cycle") => {
    setPending((m) => ({ ...m, [r.ch]: { sig: `${r.on}|${r.ovr}`, at: Date.now() } }));
    return send("power", railPayload(r.ch, op));
  };
  if (!rails.length) return null;
  const online = dev.status === "online";
  return (
    <>
      <h2>{t("Napájecí větve", "Power rails")}</h2>
      <table class="kv rails">
        <tbody>
          {rails.map((r) => (
            <tr key={r.ch}>
              <td class="k">
                {t("Větev", "Rail")} {r.ch}
                <div class="hint">{r.feeds || t("(nic nepřipojeno)", "(nothing mapped)")}</div>
                <div class="hint">{r.slot}{r.inv ? " · inv" : ""}</div>
              </td>
              <td>
                <b class={r.on ? "rail-on" : "rail-off"}>{r.on ? t("zapnuto", "on") : t("vypnuto", "off")}</b>
                {" "}<span class="hint">
                  {r.mode}{r.ovr !== "none" ? ` · ${t("ručně", "manual")} ${r.ovr}` : ""}
                </span>
                {waiting(r) && <span class="hint"> · {t("odesláno…", "sent…")}</span>}
                <div class="actions">
                  <button disabled={!online || waiting(r)} onClick={() => go(r, "on")}>{t("Zapnout", "On")}</button>
                  <button disabled={!online || waiting(r)} onClick={() => go(r, "off")}>{t("Vypnout", "Off")}</button>
                  <button disabled={!online || waiting(r) || !canCycle(r)} onClick={() => go(r, "cycle")}
                    title={canCycle(r)
                      ? t("vypne větev na 2 s a vrátí ji do původního stavu", "switches the rail off for 2 s, then back to what it was")
                      : t("větev je vypnutá — restart by nic neudělal; použij Zapnout",
                          "the rail is off — a restart would do nothing; use On")}>
                    {t("Restart (vyp. 2 s)", "Restart (off 2 s)")}
                  </button>
                </div>
              </td>
            </tr>
          ))}
        </tbody>
      </table>
      <p class="hint">{t("Ruční zásah platí do další změny režimu nebo restartu budky; cyklus = vypnout, 2 s, zpět do režimu.",
                         "A manual switch holds until the next mode change or reboot; cycle = off, 2 s, back to the mode.")}</p>
    </>
  );
}

function Controls({ dev, onChanged }: { dev: DeviceDetail; onChanged: () => void }) {
  const id = dev.device_id;
  const send = (name: string, payload?: string) => sendCommand(id, name, payload);
  return (
    <div>
      <h2>{t("Zařízení", "Device")}</h2>
      <div class="actions">
        <button onClick={() => send("snapshot")}>🔄 {t("Aktualizovat stav", "Refresh state")}</button>
        <button onClick={() => send("ota")}>⬆️ {t("Zkontrolovat OTA", "Check for OTA")}</button>
        <ConfirmButton class="danger" onYes={() => send("reboot")} yes={<>♻️ {t("Restart", "Reboot")}</>}
                       question={t(`Restartovat ${id} teď?`, `Reboot ${id} now?`)}>
          ♻️ {t("Restart", "Reboot")}
        </ConfirmButton>
      </div>

      <h2>{t("Zvuk", "Sound")}</h2>
      <div class="actions">
        <button onClick={() => send("beep", "1000,200")}>🔔 {t("Pípnout", "Beep")}</button>
        <button onClick={() => send("melody")}>🎵 {t("Melodie", "Melody")}</button>
        <button onClick={() => send("sfx", SFX_POWERUP)}>✨ {t("Efekt", "Effect")}</button>
        <button onClick={() => send("alarm", ALARM_SIREN)}>🚨 {t("Alarm (dokola)", "Alarm (loops)")}</button>
        <button onClick={() => send("alarm", "stop")}>🔇 {t("Ztlumit", "Silence")}</button>
      </div>
      <Notes send={send} />

      <Rails dev={dev} send={send} />

      <h2>{t("Síť a certifikát", "Network and certificate")}</h2>
      <div class="actions">
        <button onClick={() => ask(id, "cert", { action: "show" }, onChanged)}>🔐 {t("Obnovit stav certifikátu", "Refresh certificate state")}</button>
        <button onClick={() => ask(id, "endpoint", { action: "show" }, onChanged)}>🌐 {t("Obnovit endpointy", "Refresh endpoints")}</button>
        <button onClick={() => oled(id, { action: "test" })}>🖥 {t("Náhled loga na OLED", "Preview OLED logo")}</button>
      </div>
      <p class="hint">{t("Výsledek je v Přehledu (Síť, Endpointy, Certifikát).",
                                 "The result shows on the Overview (Network, Endpoints, Certificate).")}</p>

      <h2>{t("Login webu budky", "Board web login")}</h2>
      <p class="hint">
        {t("Stav", "State")}: {authLabel(dev.auth)}
        {dev.auth_result && (
          <> · {t("poslední změna", "last change")}: {String(dev.auth_result["status"] ?? "")}</>
        )}
      </p>
      <WebLogin dev={dev} onChanged={onChanged} />

      <PrusaPanel id={id} />

      <BlePanel dev={dev} onChanged={onChanged} />
      <DeletePanel dev={dev} />
      {dev.danger ? (
        <DangerPanel dev={dev} onChanged={onChanged} />
      ) : (
        <p class="hint">
          {t("Nebezpečné operace (factory/config reset, WiFi, endpointy, nový certifikát, logo) jsou pro tuto budku vypnuté — zapíná je manager přes ",
             "Destructive operations (factory/config reset, WiFi, endpoints, new certificate, logo) are off for this board — the manager enables them via ")}
          <code>CB_UI_DANGER_DEVICES</code>.
        </p>
      )}
    </div>
  );
}

// melody_parse() format: "Hz:ms,Hz:ms,…" (max 40 notes)
const SFX_POWERUP = "523:60,659:60,784:60,1047:120";
const ALARM_SIREN = "880:250,660:250";

function errText(e: unknown): string {
  if (e instanceof ApiError) {
    const d = (e.body as { detail?: unknown } | null)?.detail;
    return typeof d === "string" ? `${e.status} ${d}` : String(e.status);
  }
  return String(e);
}

/** cmd/<path> that the board answers on state/* — shows the answer's status. */
async function ask(id: string, path: string, body: object, onChanged: () => void): Promise<boolean> {
  try {
    const r = await api.post<{ status?: string; reason?: string }>(`/api/devices/${id}/${path}`, body);
    showToast(`${path}: ${r.status ?? "ok"}${r.reason ? ` (${r.reason})` : ""}`);
    setTimeout(onChanged, 1000);
    return r.status !== "error" && r.status !== "failed";
  } catch (e) {
    showToast(`${path}: ${t("selhalo", "failed")} — ${errText(e)}`);
    return false;
  }
}

async function oled(id: string, body: object) {
  try {
    await api.post(`/api/devices/${id}/oled-logo`, body);
    showToast(t("Odesláno na OLED", "Sent to the OLED"));
  } catch (e) {
    showToast(`OLED: ${t("selhalo", "failed")} — ${errText(e)}`);
  }
}

/** Destructive ops need the device id typed back (the server checks it too).
 *  → the id to send as `confirm`, or null when the operator backed out. */
function typedConfirm(id: string, what: string): string | null {
  const v = prompt(`${what}\n\n${t(`Pro potvrzení napiš ID budky (${id}):`, `To confirm, type the board id (${id}):`)}`);
  if (v === null) return null;
  if (v.trim() !== id) {
    showToast(t("ID nesouhlasí — nic se neprovedlo", "The id does not match — nothing done"));
    return null;
  }
  return id;
}

const ENDPOINT_FIELDS = ["ota_url", "relay_url", "stream_url", "relay_tok", "enroll_url", "glitchtip_dsn",
                         "mqtt_uri", "mqtt_auth", "mqtt_user", "mqtt_pass"];

function DangerPanel({ dev, onChanged }: { dev: DeviceDetail; onChanged: () => void }) {
  const id = dev.device_id;
  const [ssid, setSsid] = useState("");
  const [wpw, setWpw] = useState("");
  const [apSsid, setApSsid] = useState("");
  const [apPw, setApPw] = useState("");
  const [ep, setEp] = useState("");
  const val = (f: (v: string) => void) => (e: Event) => f((e.target as HTMLInputElement).value);

  const guarded = (what: string, run: (confirm: string) => void) => () => {
    const c = typedConfirm(id, what);
    if (c) run(c);
  };
  const cmd = (name: string, what: string) => guarded(what, async (confirm) => {
    try {
      await api.post(`/api/devices/${id}/command/${name}`, { confirm });
      showToast(t(`Příkaz ${name} odeslán`, `Command ${name} sent`));
    } catch (e) {
      showToast(`${name}: ${t("selhalo", "failed")} — ${errText(e)}`);
    }
  });

  // "key=value" per line → {key: value}; null + toast on a bad line
  const parseEp = (): Record<string, string> | null => {
    const out: Record<string, string> = {};
    for (const line of ep.split("\n").map((l) => l.trim()).filter(Boolean)) {
      const i = line.indexOf("=");
      const k = i > 0 ? line.slice(0, i).trim() : "";
      if (!ENDPOINT_FIELDS.includes(k)) {
        showToast(`${t("Neznámé pole", "Unknown field")}: ${k || line}`);
        return null;
      }
      out[k] = line.slice(i + 1).trim();
    }
    return Object.keys(out).length ? out : null;
  };

  const onLogo = (e: Event) => {
    const input = e.target as HTMLInputElement;
    const f = input.files?.[0];
    input.value = "";
    if (!f) return;
    if (f.size !== 1024)
      return showToast(t(`Logo musí mít přesně 1024 B (128×64, 1 bit), soubor má ${f.size} B`,
                         `The logo must be exactly 1024 B (128×64, 1 bit), the file has ${f.size} B`));
    const c = typedConfirm(id, t("Přepsat logo na OLED?", "Overwrite the OLED logo?"));
    if (!c) return;
    f.arrayBuffer().then((buf) => {
      let s = "";
      new Uint8Array(buf).forEach((b) => (s += String.fromCharCode(b)));
      oled(id, { action: "set", data_b64: btoa(s), confirm: c });
    });
  };

  return (
    <details class="group danger">
      <summary>⚠ {t("Nebezpečné operace", "Destructive operations")}</summary>
      <p class="hint">
        {t("Každá akce chce opsat ID budky. Změny WiFi a brokeru budka po restartu ověří a při neúspěchu se vrátí ke staré síti/brokeru; reset a factory reset ne.",
           "Every action asks for the board id. WiFi and broker changes are verified by the board after a reboot and dropped if they fail; the resets are not.")}
      </p>

      <h3>WiFi</h3>
      <form class="inline" autocomplete="off" onSubmit={(e: Event) => {
        e.preventDefault();
        guarded(t(`Přepojit ${id} na WiFi „${ssid}“? (restart, při neúspěchu návrat)`,
                  `Move ${id} to WiFi "${ssid}"? (reboots, falls back on failure)`),
          (confirm) => ask(id, "wifi", { action: "join", ssid, password: wpw, confirm }, onChanged)
            .then((ok) => ok && setWpw("")))();
      }}>
        <input placeholder="SSID" value={ssid} onInput={val(setSsid)} />
        <input type="password" placeholder={t("heslo (prázdné = otevřená)", "password (empty = open)")}
               value={wpw} onInput={val(setWpw)} autocomplete="new-password" />
        <button type="submit" disabled={!ssid.trim()}>{t("přepojit", "switch")}</button>
      </form>
      <div class="actions">
        <button onClick={guarded(t("Zahodit čekající WiFi kandidáta? (restart)", "Drop the pending WiFi candidate? (reboots)"),
          (confirm) => ask(id, "wifi", { action: "revert", confirm }, onChanged))}>
          ↩ {t("zahodit kandidáta", "drop candidate")}
        </button>
        <button onClick={guarded(t("Zapnout režim jen-AP? Budka zmizí z WiFi i z MQTT — vrátit to jde jen přes její AP.",
                                   "Turn AP-only mode on? The board leaves WiFi and MQTT — only its own AP can undo it."),
          (confirm) => ask(id, "wifi", { action: "ap_only", ap_only: true, confirm }, onChanged))}>
          📡 {t("jen AP", "AP only")}
        </button>
      </div>
      <form class="inline" autocomplete="off" onSubmit={(e: Event) => {
        e.preventDefault();
        guarded(t("Nastavit jméno/heslo AP budky?", "Set the board's AP name/password?"),
          (confirm) => ask(id, "wifi", { action: "ap_creds", ssid: apSsid, password: apPw, confirm }, onChanged)
            .then((ok) => ok && setApPw("")))();
      }}>
        <input placeholder={t("AP jméno (prázdné = výchozí)", "AP name (empty = default)")} value={apSsid} onInput={val(setApSsid)} />
        <input type="password" placeholder={t("AP heslo", "AP password")} value={apPw} onInput={val(setApPw)}
               autocomplete="new-password" />
        <button type="submit">{t("nastavit AP", "set AP")}</button>
      </form>

      <h3>{t("Endpointy", "Endpoints")}</h3>
      <textarea rows={4} cols={64} value={ep} spellcheck={false}
                placeholder={"ota_url=https://…\nglitchtip_dsn=…\n" + t("mqtt_* zvlášť (broker se ověří po restartu)", "mqtt_* on their own (broker verified after a reboot)")}
                onInput={(e: Event) => setEp((e.target as HTMLTextAreaElement).value)} />
      <div class="actions">
        <button disabled={!ep.trim()} onClick={() => {
          const set = parseEp();
          if (!set) return;
          guarded(`${t("Nastavit", "Set")} ${Object.keys(set).join(", ")}?`,
            (confirm) => ask(id, "endpoint", { action: "set", set, confirm }, onChanged)
              .then((ok) => ok && setEp("")))();
        }}>{t("nastavit", "set")}</button>
        <button onClick={guarded(t("Smazat uložené endpointy → výchozí z firmwaru + restart?", "Clear the stored endpoints → firmware defaults + reboot?"),
          (confirm) => ask(id, "endpoint", { action: "clear", confirm }, onChanged))}>
          {t("vrátit výchozí", "reset to defaults")}
        </button>
      </div>

      <h3>{t("Certifikát a logo", "Certificate and logo")}</h3>
      <div class="actions">
        <button onClick={guarded(t("Vynutit nový certifikát (re-enroll)? Po úspěchu restart; nedůvěryhodná budka čeká na schválení.",
                                   "Force a new certificate (re-enroll)? Reboots on success; a non-trusted board waits for approval."),
          (confirm) => ask(id, "cert", { action: "renew", confirm }, onChanged))}>
          🔐 {t("nový certifikát", "new certificate")}
        </button>
        <label class="btn">
          🖼 {t("nahrát logo (.bin 1024 B)", "upload logo (.bin 1024 B)")}
          <input type="file" accept=".bin,application/octet-stream" hidden onChange={onLogo} />
        </label>
        <button onClick={guarded(t("Smazat vlastní logo?", "Remove the custom logo?"),
          (confirm) => oled(id, { action: "clear", confirm }))}>
          {t("smazat logo", "remove logo")}
        </button>
      </div>

      <h3>Reset</h3>
      <div class="actions">
        <button class="danger" onClick={cmd("cfg_reset",
          t("Vrátit konfiguraci budky na výchozí? (WiFi a certifikát zůstanou, restart)",
            "Reset the board's configuration to defaults? (WiFi and certificate stay, reboots)"))}>
          {t("Reset konfigurace", "Config reset")}
        </button>
        <button class="danger" onClick={cmd("factory_reset",
          t("FACTORY RESET: smaže konfiguraci, certifikát, endpointy, WiFi i login. Budka spadne do výchozí WiFi / AP a bude znovu žádat o certifikát.",
            "FACTORY RESET: wipes config, certificate, endpoints, WiFi and login. The board falls back to the default WiFi / AP and asks for a certificate again."))}>
          {t("Factory reset", "Factory reset")}
        </button>
      </div>
    </details>
  );
}

type PrusaState = { enabled: boolean; interval_s: number; token_set: boolean;
                    last_ok: number | null; last_error: string | null };

// Prusa Connect remote webcam (#136): the manager sends this board's newest
// photo to a Connect camera. Off by default. The camera token is pasted here,
// stored on the server and never shown again (the API only says token_set).
function PrusaPanel({ id }: { id: string }) {
  const [st, setSt] = useState<PrusaState | null>(null);
  const [iv, setIv] = useState(30);
  const [tok, setTok] = useState("");
  const [changing, setChanging] = useState(false);
  const load = () => api.get<PrusaState>(`/api/devices/${id}/prusa`)
    .then((x) => { setSt(x); setIv(x.interval_s); }).catch(() => {});
  useEffect(() => { load(); }, [id]);
  const fail = (e: unknown) => {
    const d = e instanceof ApiError ? (e.body as { detail?: string })?.detail : null;
    showToast(`${t("Nepovedlo se", "Failed")}: ${typeof d === "string" ? d : e}`);
  };
  const save = async (enabled: boolean) => {
    const body: { enabled: boolean; interval_s: number; token?: string } = { enabled, interval_s: iv };
    if (tok) body.token = tok;
    try {
      setSt(await api.put<PrusaState>(`/api/devices/${id}/prusa`, body));
      setTok("");
      setChanging(false);
      showToast(enabled ? t("Prusa Connect zapnuto", "Prusa Connect on") : t("Prusa Connect vypnuto", "Prusa Connect off"));
    } catch (e) { fail(e); }
  };
  const forget = async () => {
    try {
      setSt(await api.del<PrusaState>(`/api/devices/${id}/prusa/token`));
      showToast(t("Token smazán, Prusa Connect vypnuto", "Token deleted, Prusa Connect off"));
    } catch (e) { fail(e); }
  };
  if (!st) return null;
  const tokenOk = /^[A-Za-z0-9]{20}$/.test(tok);
  const askToken = !st.token_set || changing;
  return (
    <>
      <h2>Prusa Connect</h2>
      <p class="hint">
        {t("Pošle poslední fotku budky jako snímek kamery do Prusa Connect (mimo vaši síť, do cloudu Prusy). V Connectu vytvořte kameru a vložte její token (20 znaků) — po uložení se už nezobrazí.",
           "Sends this board's latest photo to a Prusa Connect camera (out of your network, to Prusa's cloud). Create the camera in Connect and paste its 20-character token — it is never shown again once saved.")}
      </p>
      <p>
        {askToken && (
          <><input type="password" autocomplete="off" maxLength={20} size={22} value={tok}
                   placeholder={t("token kamery (20 znaků)", "camera token (20 characters)")}
                   aria-label={t("Token kamery", "Camera token")}
                   onInput={(e) => setTok((e.target as HTMLInputElement).value.trim())} />{" "}</>
        )}
        {t("Interval", "Interval")} (s){" "}
        <input type="number" min={10} max={3600} value={iv} size={5}
               onInput={(e) => setIv(Number((e.target as HTMLInputElement).value))} />{" "}
        {st.enabled
          ? <button onClick={() => save(true)} disabled={changing && !tokenOk}>{t("Uložit", "Save")}</button>
          : <button onClick={() => save(true)} disabled={askToken && !tokenOk}>{t("Zapnout", "Turn on")}</button>}{" "}
        {st.enabled && <button onClick={() => save(false)}>{t("Vypnout", "Turn off")}</button>}
      </p>
      {st.token_set && (
        <p class="hint">
          {t("Token je uložen.", "A token is stored.")}{" "}
          {!changing && <button class="link" onClick={() => setChanging(true)}>{t("Změnit token", "Change token")}</button>}{" "}
          <ConfirmButton class="link danger" onYes={forget} yes={t("Smazat token", "Delete token")}
                         question={t("Smazat token a vypnout?", "Delete the token and turn off?")}>
            {t("Smazat token", "Delete token")}
          </ConfirmButton>
        </p>
      )}
      {st.enabled && (
        <p class="hint">
          {st.last_ok ? <>{t("poslední odeslání", "last sent")}: {new Date(st.last_ok * 1000).toLocaleTimeString()}</> : t("zatím nic neodesláno", "nothing sent yet")}
          {st.last_error && <span class="err"> · {st.last_error}</span>}
        </p>
      )}
    </>
  );
}

function WebLogin({ dev, onChanged }: { dev: DeviceDetail; onChanged: () => void }) {
  const id = dev.device_id;
  const [shown, setShown] = useState<{ user: string; password: string } | null>(null);
  const post = async (body: object, ok: string) => {
    try {
      await api.post(`/api/devices/${id}/web-login`, body);
      showToast(ok);
      setShown(null);
      onChanged();
    } catch (e) {
      const d = e instanceof ApiError ? (e.body as { detail?: string })?.detail : null;
      showToast(`${t("Nepovedlo se", "Failed")}: ${d ?? e}`);
    }
  };
  return (
    <>
      <p>
        <button onClick={() => post({ random: true }, t("Nastaveno náhodné heslo", "Random password set"))}>
          🎲 {dev.web_login_managed ? t("Vygenerovat nové heslo", "Generate a new password")
                                    : t("Náhodné heslo", "Random password")}
        </button>{" "}
        {dev.web_login_managed && !shown && (
          <button class="link" onClick={() =>
            api.get<{ user: string; password: string }>(`/api/devices/${id}/web-login`)
              .then(setShown).catch(() => showToast(t("Heslo není uložené", "No stored password")))}>
            {t("zobrazit heslo", "show password")}
          </button>
        )}
        {shown && (
          <span> {t("uživatel", "user")} <code>{shown.user}</code> {t("heslo", "password")}{" "}
            <code>{shown.password}</code>{" "}
            <button class="link" onClick={() =>
              navigator.clipboard.writeText(shown.password)
                .then(() => showToast(t("Heslo zkopírováno", "Password copied")))
                .catch(() => showToast(t("Kopírování nejde — označ ho ručně", "Copy failed — select it by hand")))}>
              📋 {t("kopírovat", "copy")}
            </button>{" "}
            <button class="link" onClick={() => setShown(null)}>{t("skrýt", "hide")}</button>
          </span>
        )}
      </p>
      {dev.web_login_managed && (
        <p class="hint">
          {t("Manager heslo zná — odkazy odsud se do budky přihlásí samy.",
             "The manager knows the password — links from here log in to the board by themselves.")}
        </p>
      )}
      <details>
        <summary class="hint">{dev.web_login_auto ? t("vlastní heslo", "own password")
                                                         : t("vlastní heslo / vrátit výchozí", "own password / back to default")}</summary>
        <LoginForm target={`/api/devices/${id}/web-login`} onDone={onChanged} />
        {dev.web_login_auto ? (
          // a reset (= no login) would be undone at once by the automatic
          // login (#61) — with a NEW password, since the reset forgets the old
          <p class="hint">
            {t("Bez loginu budka být nemůže — manager jí ho hned nastaví sám (CB_WEB_LOGIN_AUTO).",
               "The board can't stay without a login — the manager sets one right away (CB_WEB_LOGIN_AUTO).")}
          </p>
        ) : (
          <ConfirmButton class="link" yes={t("Vrátit", "Reset")}
                         onYes={() => post({ reset: true }, t("Login vrácen na výchozí", "Login reset to default"))}
                         question={t("Vrátit login webu budky na výchozí z firmwaru (= žádný login)?",
                                     "Reset the board's web login to the firmware default (= no login)?")}>
            {t("vrátit na výchozí (bez loginu)", "reset to default (no login)")}
          </ConfirmButton>
        )}
      </details>
    </>
  );
}

function BlePanel({ dev, onChanged }: { dev: DeviceDetail; onChanged: () => void }) {
  const id = dev.device_id;
  const enabled = dev.config["ble_enabled"]?.value?.toUpperCase() === "ON";
  const status = dev.selftest?.["ble"];

  const ble = async (action: "forget", body: { id: string }) => {
    try {
      await api.post(`/api/devices/${id}/ble/${action}`, body);
      showToast(t(`Zapomínám ${body.id}`, `Forgetting ${body.id}`));
      setTimeout(onChanged, 1500);
    } catch (e) {
      const detail = e instanceof ApiError ? (e.body as { detail?: string })?.detail : null;
      showToast(`BLE ${action} ${t("selhal", "failed")}: ${detail ?? e}`);
    }
  };
  const toggle = async () => {
    try {
      await api.put(`/api/devices/${id}/config/ble_enabled`, { value: enabled ? "OFF" : "ON" });
      showToast(`BLE ${enabled ? t("vypnuto", "off") : t("zapnuto", "on")}`);
      onChanged();
    } catch {
      showToast(t("BLE: zařízení změnu nepotvrdilo", "BLE: the board did not confirm the change"));
    }
  };

  return (
    <>
      <h2>Bluetooth ({t("měřáky", "power meters")})</h2>
      <p>
        <label>
          <input type="checkbox" checked={enabled} onChange={toggle} /> {t("BLE zapnuté", "BLE on")}
        </label>
        {status != null && <span class="muted"> · {t("stav", "state")}: {String(status)}</span>}
      </p>
      {enabled && (
        <p class="hint">
          {t("BLE se spolehlivě rozběhne až po restartu (za běhu na fragmentované RAM nemusí) — ",
             "BLE starts reliably only at boot (a live start may fail on fragmented RAM) — ")}
          <ConfirmButton class="link" yes={t("Restart", "Reboot")} question={t(`Restartovat ${id} teď?`, `Reboot ${id} now?`)}
                         onYes={async () => {
            try {
              await api.post(`/api/devices/${id}/command/reboot`);
              showToast(t("Restart odeslán", "Reboot sent"));
            } catch (e) {
              showToast(`${t("Restart selhal", "Reboot failed")}: ${e instanceof ApiError ? e.status : e}`);
            }
          }}>{t("restartovat", "reboot")}</ConfirmButton>
        </p>
      )}
      {dev.ble_result && (
        <p class="hint">
          {t("poslední akce", "last action")}: {Object.entries(dev.ble_result).map(([k, v]) => `${k}=${v}`).join(", ")}
        </p>
      )}
      <table class="kv">
        <tbody>
          {(dev.ble_saved ?? []).map((m) => (
            <tr>
              <td class="k">{m.name}</td>
              <td>
                <code>{m.id}</code>{" "}
                <ConfirmButton class="link" yes={t("Zapomenout", "Forget")} onYes={() => ble("forget", { id: m.id })}
                               question={t(`Zapomenout ${m.name}?`, `Forget ${m.name}?`)}>
                  {t("zapomenout", "forget")}
                </ConfirmButton>
              </td>
            </tr>
          ))}
          {!dev.ble_saved?.length && (
            <tr><td colSpan={2} class="muted">{t("Žádná uložená zařízení.", "No saved devices.")}</td></tr>
          )}
        </tbody>
      </table>
      {/* pairing is the board's job (#79): it scans the air, the manager only
          sees the saved list over MQTT */}
      <p>
        <BoardLink id={id} path="/ble">📡 {t("Spárovat nový měřák na budce", "Pair a new meter on the board")}</BoardLink>
      </p>
    </>
  );
}

function DeletePanel({ dev }: { dev: DeviceDetail }) {
  const [photos, setPhotos] = useState(false);
  const id = dev.device_id;
  const live = dev.status === "online";
  const question =
      t(`Smazat ${dev.name || id} z manageru${photos ? " včetně všech fotek" : ""}?`,
        `Remove ${dev.name || id} from the manager${photos ? " including all its photos" : ""}?`) +
      (live ? "\n\n" + t("Zařízení je online — po dalším připojení se znovu objeví.",
                          "The board is online — it comes back on its next connect.") : "");
  const del = async () => {
    try {
      const r = await api.del<{ retained_cleared: number; photos_removed: number }>(
        `/api/devices/${id}?confirm=${id}${photos ? "&photos=1" : ""}`);
      showToast(t(`Smazáno (${r.retained_cleared} MQTT topiců, ${r.photos_removed} fotek)`,
                  `Removed (${r.retained_cleared} MQTT topics, ${r.photos_removed} photos)`));
      location.hash = "#/";
    } catch (e) {
      showToast(`${t("Mazání selhalo", "Removal failed")}: ${e instanceof ApiError ? e.status : e}`);
    }
  };
  return (
    <>
      <h2>{t("Odebrat zařízení", "Remove device")}</h2>
      <p>
        {/* wiping the photo archive is gated server-side (CB_UI_DANGER_DEVICES) */}
        {dev.danger && (
          <>
            <label>
              <input type="checkbox" checked={photos}
                     onChange={(e: Event) => setPhotos((e.target as HTMLInputElement).checked)} />
              {" "}{t("smazat i fotky", "delete its photos too")}
            </label>{" "}
          </>
        )}
        <ConfirmButton class="danger" onYes={del} question={question} yes={<>🗑 {t("Smazat", "Remove")}</>}>
          🗑 {t("Smazat zařízení", "Remove device")}
        </ConfirmButton>
        {!dev.danger && (
          <span class="hint"> {t("(fotky v archivu zůstanou)", "(its archived photos stay)")}</span>
        )}
      </p>
    </>
  );
}

function ConfigEditor({ id, config, groupsMeta, danger, onChanged, onPins }:
  { id: string; config: Record<string, ConfigItem>; groupsMeta: KnobGroup[] | null;
    danger: boolean; onChanged: () => void; onPins: () => void }) {
  const [pending, setPending] = useState<string | null>(null);
  const [filter, setFilter] = useState("");
  const [changedOnly, setChangedOnly] = useState(false);

  const put = async (key: string, value: string) => {
    let confirm: string | null = null;
    if (config[key]?.danger) {
      confirm = typedConfirm(id, t(`Změnit ${key} na ${value}? Špatné mapování pinů umí budku odříznout od HW (I²C, kamera…).`,
                                  `Change ${key} to ${value}? A wrong pin map can cut the board off its hardware (I²C, camera…).`));
      if (!confirm) return onChanged();
    }
    setPending(key);
    try {
      const r = await api.put<{ value: string; clamped: boolean }>(
        `/api/devices/${id}/config/${key}`, confirm ? { value, confirm } : { value });
      showToast(r.clamped
        ? `${key}: ${t("zařízení hodnotu upravilo na", "the board adjusted it to")} ${r.value}`
        : `${key} = ${r.value}`);
      onChanged();
    } catch (e) {
      if (e instanceof ApiError && e.status === 504)
        showToast(`${key}: ${t("zařízení hodnotu tiše odmítlo nebo je offline",
                                 "the board silently refused the value or is offline")}`);
      else if (e instanceof ApiError && e.status === 422) {
        const d = (e.body as { detail?: string | { error?: string } } | null)?.detail;
        const why = typeof d === "string" ? d : d?.error;
        showToast(`${key}: ${t("neplatná hodnota", "invalid value")}${why ? ` (${why})` : ""}`);
      } else if (e instanceof ApiError && e.status === 403)
        showToast(`${key}: ${t("pro tuto budku zakázáno (CB_UI_DANGER_DEVICES)", "not enabled for this board (CB_UI_DANGER_DEVICES)")}`);
      else if (e instanceof ApiError && e.status === 503)
        showToast(`${key}: ${t("manager nemá spojení s MQTT", "the manager has no MQTT connection")}`);
      else showToast(`${key}: ${t("chyba", "error")}`);
      onChanged(); // put a toggled checkbox / select back to the board's value
    } finally {
      setPending(null);
    }
  };

  const all = Object.values(config).sort((a, b) => a.key.localeCompare(b.key));
  if (!all.length)
    return <p class="muted">{t("Žádné konfigurační entity (čekám na discovery).",
                               "No configuration entities (waiting for discovery).")}</p>;

  // Groups, order and labels are the board's own (meta/*, #77) — the whole
  // fleet publishes them since v0.18 (#81). Until they arrive (retained
  // messages come in no fixed order after a manager restart) there is nothing
  // to group by.
  if (!groupsMeta?.length)
    return <p class="muted">{t("Čekám na popis nastavení od budky (meta/*).",
                               "Waiting for the board's settings metadata (meta/*).")}</p>;

  // gated keys are not offered at all unless the manager enables them here
  const hidden = all.filter((c) => c.danger && !danger).length;
  // The board has metadata for EVERY knob it runs; a config entity without
  // it is a stale retained discovery from another firmware (e.g. a rev4
  // build that ran on the bench) — not offered.
  const stale = all.filter((c) => !c.meta);
  const q = filter.trim().toLowerCase();
  const items = all.filter((c) => c.meta && (!c.danger || danger) &&
    (!q || c.key.includes(q) || knobLabel(c).toLowerCase().includes(q)) &&
    (!changedOnly || differsFromDefault(c.type, c.value, c.meta)));
  // the board's group list; a group a knob names but the list lacks goes last
  const order = groupsMeta.map((x) => x.id);
  for (const c of items) if (!order.includes(c.meta!.g)) order.push(c.meta!.g);
  const groups = order
    .map((g) => ({
      g,
      rows: items.filter((c) => c.meta!.g === g)
        .sort((a, b) => (a.meta!.o ?? 1e9) - (b.meta!.o ?? 1e9) || a.key.localeCompare(b.key)),
    }))
    .filter((x) => x.rows.length);
  const groupLabel = (g: string) => {
    const m = groupsMeta.find((x) => x.id === g);
    const l = (m && (lang.value === "cs" ? m.cs : m.en)) || g;
    return g === "pins" ? `⚠ ${l}` : l;
  };

  return (
    <div>
      <FilterBar>
        <input type="search" placeholder={t("hledat nastavení…", "search settings…")} value={filter}
               aria-label={t("hledat nastavení", "search settings")}
               onInput={(e: Event) => setFilter((e.target as HTMLInputElement).value)} />
        <CheckFilter label={t("jen změněné", "only changed")} checked={changedOnly} onChange={setChangedOnly}
                     title={t("jen hodnoty, které se liší od výchozí (nastavení bez výchozí se neukážou)",
                              "only values that differ from the default (settings without one are not shown)")} />
        <ClearFilters active={!!filter || changedOnly} onClear={() => { setFilter(""); setChangedOnly(false); }} />
        {/* the pin map has its own editor (#125) — say where, locked or not */}
        <span class="hint">
          {hidden > 0
            ? t(`${hidden} nastavení pinů/UART skryto (budka není v CB_UI_DANGER_DEVICES). Mapu pinů ukazuje karta `,
                `${hidden} pin/UART settings hidden (the board is not in CB_UI_DANGER_DEVICES). The pin map is on the `)
            : t("Mapu pinů přehledně upravíš na kartě ", "Edit the pin map as a whole on the ")}
          <button class="link" onClick={onPins}>{t("Piny", "Pins")}</button>
          {t(".", " tab.")}
        </span>
        {stale.length > 0 && (
          <span class="hint" title={stale.map((c) => c.key).join(", ")}>
            {t(`${stale.length} nastavení z jiného firmwaru skryto (staré retained discovery na brokeru)`,
               `${stale.length} settings from another firmware hidden (stale retained discovery on the broker)`)}
          </span>
        )}
      </FilterBar>
      {!groups.length && <p class="muted">{t("Nic nenalezeno.", "Nothing found.")}</p>}
      {groups.map(({ g, rows }) => (
        // keyed on the filter: typing re-opens every group that has a match
        <details class="group" open key={`${g}:${q}:${changedOnly}`}>
          <summary>{groupLabel(g)} <span class="hint">({rows.length})</span></summary>
          <ConfigRows rows={rows} pending={pending} put={put} />
        </details>
      ))}
    </div>
  );
}

/** The board's label in the UI language, else the discovery name. */
function knobLabel(c: ConfigItem): string {
  const l = c.meta && (lang.value === "cs" ? c.meta.cs : c.meta.en);
  return l || c.name;
}

function ConfigRows({ rows, pending, put }:
  { rows: ConfigItem[]; pending: string | null; put: (key: string, value: string) => void }) {
  return (
    <table class="kv config">
      <tbody>
        {rows.map((c) => (
          <tr key={c.key}>
            <td class="k">
              {/* the control's accessible name (#105) */}
              <span id={`cfg-l-${c.key}`}>{knobLabel(c)}</span>
              <div class="hint">{c.key}{c.meta?.u ? ` · ${c.meta.u}` : ""}</div>
              {description(c.meta, lang.value) && (
                <div class="hint knob-desc">{description(c.meta, lang.value)}</div>
              )}
            </td>
            <td>
              {c.type === "bool" && (
                <input
                  type="checkbox"
                  aria-labelledby={`cfg-l-${c.key}`}
                  checked={c.value?.toUpperCase() === "ON"}
                  disabled={pending === c.key}
                  onChange={(e: Event) =>
                    put(c.key, (e.target as HTMLInputElement).checked ? "ON" : "OFF")}
                />
              )}
              {c.type === "select" && (
                <select
                  aria-labelledby={`cfg-l-${c.key}`}
                  value={c.value ?? ""}
                  disabled={pending === c.key}
                  onChange={(e: Event) => put(c.key, (e.target as HTMLSelectElement).value)}
                >
                  {/* a value outside the list (raw ordinal, not echoed yet) must not
                      silently show as the first option */}
                  {!(c.options ?? []).includes(c.value ?? "") && (
                    <option value={c.value ?? ""} disabled>{c.value ?? "—"}</option>
                  )}
                  {(c.options ?? []).map((o) => <option value={o}>{o}</option>)}
                </select>
              )}
              {c.type === "number" && (
                <NumberField item={c} disabled={pending === c.key}
                             onCommit={(v) => put(c.key, v)} />
              )}
              {c.type === "text" && (
                <TextField item={c} disabled={pending === c.key}
                           onCommit={(v) => put(c.key, v)} />
              )}
              {(() => {
                // reset goes through put(): same validation + DANGER_CFG_RE gate (#187)
                const def = defaultValue(c.type, c.meta);
                if (def === null) return null; // older firmware: no `def`
                return (
                  <button class="knob-reset" disabled={pending === c.key || isDefault(c.type, c.value, def)}
                          title={`${t("Výchozí", "Default")}: ${def}`}
                          aria-label={t("Výchozí hodnota", "Reset to default")}
                          onClick={() => put(c.key, def)}>
                    ↺
                  </button>
                );
              })()}
              {pending === c.key && <span class="spinner">⏳</span>}
            </td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

function NumberField({ item, disabled, onCommit }:
  { item: ConfigItem; disabled: boolean; onCommit: (v: string) => void }) {
  const [v, setV] = useState(item.value ?? "");
  useEffect(() => setV(item.value ?? ""), [item.value]);
  return (
    <span class="numfield">
      <input
        type="number"
        aria-labelledby={`cfg-l-${item.key}`}
        aria-describedby={item.min != null && item.max != null ? `cfg-r-${item.key}` : undefined}
        value={v}
        min={item.min ?? undefined}
        max={item.max ?? undefined}
        step={item.step ?? undefined}
        disabled={disabled}
        onInput={(e: Event) => setV((e.target as HTMLInputElement).value)}
        onKeyDown={(e: KeyboardEvent) => {
          if (e.key === "Enter" && v !== (item.value ?? "")) onCommit(v);
        }}
      />
      {item.min != null && item.max != null && (
        <span class="hint" id={`cfg-r-${item.key}`}>{item.min}–{item.max}</span>
      )}
      <button disabled={disabled || v === (item.value ?? "")} onClick={() => onCommit(v)}
              aria-label={t("uložit", "save")}>
        ✓
      </button>
    </span>
  );
}

/** The board's pattern as an HTML `pattern`: the browser anchors it itself,
 *  so HA's ^…$ is dropped; one the browser can't compile is not offered
 *  (the manager and the board still check). */
function htmlPattern(p: string | null): string | undefined {
  if (!p) return undefined;
  const bare = p.replace(/^\^/, "").replace(/\$$/, "");
  try {
    new RegExp(`^(?:${bare})$`, "v");
    return bare;
  } catch {
    return undefined;
  }
}

/** T_STR knob (pin_<slot> = "kind[.N]", #84): a text input with the board's
 *  pattern and length; ✓ only for a changed, valid value. */
function TextField({ item, disabled, onCommit }:
  { item: ConfigItem; disabled: boolean; onCommit: (v: string) => void }) {
  const [v, setV] = useState(item.value ?? "");
  const [valid, setValid] = useState(true);
  useEffect(() => { setV(item.value ?? ""); setValid(true); }, [item.value]);
  const pattern = htmlPattern(item.pattern);
  const can = !disabled && valid && v !== (item.value ?? "");
  return (
    <span class="numfield">
      <input
        type="text"
        aria-labelledby={`cfg-l-${item.key}`}
        aria-describedby={valid ? undefined : `cfg-r-${item.key}`}
        value={v}
        pattern={pattern}
        title={item.pattern ?? undefined}
        minLength={item.min ?? undefined}
        maxLength={item.max ?? undefined}
        spellcheck={false}
        autocapitalize="off"
        autocomplete="off"
        disabled={disabled}
        aria-invalid={!valid}
        onInput={(e: Event) => {
          const el = e.target as HTMLInputElement;
          setV(el.value);
          setValid(el.checkValidity());
        }}
        onKeyDown={(e: KeyboardEvent) => { if (e.key === "Enter" && can) onCommit(v); }}
      />
      {!valid && <span class="hint" id={`cfg-r-${item.key}`}>{t("neplatná hodnota", "invalid value")}</span>}
      <button disabled={!can} onClick={() => onCommit(v)} aria-label={t("uložit", "save")}>✓</button>
    </span>
  );
}


/** What the lightbox needs to walk the whole filtered set, not just the page
 *  on screen: where this page sits, how big the set is, and a way to fetch
 *  any other page with the same filters (#147). */
export interface Walk {
  total: number;
  page: number;
  per: number;
  key: string; // changes when the filters or the data change: drops the cache
  load: (page: number) => Promise<PhotoRow[]>;
  goto: (page: number) => void; // move the grid to a page (on close, on swipe)
}

/** One-finger horizontal swipe; not while pinch-zoomed or on a multi-touch. */
export function useSwipe(onLeft: () => void, onRight: () => void) {
  const s = useRef<{ x: number; y: number } | null>(null);
  const zoomed = () => (window.visualViewport?.scale ?? 1) > 1.01;
  return {
    onTouchStart: (e: TouchEvent) => {
      s.current = e.touches.length === 1 && !zoomed() ? { x: e.touches[0].clientX, y: e.touches[0].clientY } : null;
    },
    onTouchEnd: (e: TouchEvent) => {
      const a = s.current;
      s.current = null;
      if (!a || zoomed()) return;
      const dx = e.changedTouches[0].clientX - a.x;
      const dy = e.changedTouches[0].clientY - a.y;
      if (Math.abs(dx) < 50 || Math.abs(dx) < 1.5 * Math.abs(dy)) return;
      (dx < 0 ? onLeft : onRight)();
    },
  };
}

export function PhotoGrid({ photos, onDeleted, walk }:
  { photos: PhotoRow[]; onDeleted?: (id: number) => void; walk: Walk }) {
  // gi = position in the whole filtered set (0-based); pages are fetched as
  // the walk reaches them and kept until the filters change
  const [gi, setGi] = useState<number | null>(null);
  const cache = useRef(new Map<number, PhotoRow[]>());
  const [, bump] = useState(0);
  const lastKey = useRef("");
  if (lastKey.current !== walk.key) { lastKey.current = walk.key; cache.current = new Map(); }
  cache.current.set(walk.page, photos);
  const at = (i: number) => cache.current.get(Math.floor(i / walk.per) + 1)?.[i % walk.per];
  const ensure = (i: number) => {
    const pg = Math.floor(i / walk.per) + 1;
    if (i < 0 || i >= walk.total || cache.current.has(pg)) return;
    const key = walk.key;
    walk.load(pg).then((rows) => {
      if (key === lastKey.current) { cache.current.set(pg, rows); bump((n) => n + 1); }
    }).catch(() => undefined);
  };
  const open = gi != null ? at(gi) ?? null : null;
  const step = (d: number) => setGi((i) => i == null ? i : Math.min(walk.total - 1, Math.max(0, i + d)));
  useEffect(() => { // the photo being opened and its neighbours' pages
    if (gi == null) return;
    ensure(gi); ensure(gi - 1); ensure(gi + 1);
  }, [gi, walk.key, walk.page]);
  const close = () => {
    if (gi != null) { const pg = Math.floor(gi / walk.per) + 1; if (pg !== walk.page) walk.goto(pg); }
    setGi(null);
  };
  // the lightbox is a modal dialog (#105): focus goes in on open, stays
  // inside while it is open, and returns to the photo it came from
  const box = useRef<HTMLDivElement>(null);
  const opener = useRef<HTMLElement | null>(null);
  const isOpen = gi != null;
  useEffect(() => {
    if (isOpen) {
      opener.current = document.activeElement as HTMLElement | null;
      box.current?.querySelector<HTMLElement>("button.close")?.focus();
    } else {
      opener.current?.focus();
      opener.current = null;
    }
  }, [isOpen]);

  useEffect(() => {
    if (gi == null) return;
    const onKey = (e: KeyboardEvent) => {
      if (e.key === "Escape") close();
      else if (e.key === "ArrowLeft") step(-1);
      else if (e.key === "ArrowRight") step(1);
      else if (e.key === "Tab" && box.current) {
        const f = [...box.current.querySelectorAll<HTMLElement>("button:not(:disabled), a[href]")];
        if (!f.length) return;
        const i = f.indexOf(document.activeElement as HTMLElement);
        const next = e.shiftKey ? (i <= 0 ? f.length - 1 : i - 1) : (i === f.length - 1 ? 0 : i + 1);
        f[next].focus();
      } else return;
      e.preventDefault();
    };
    addEventListener("keydown", onKey);
    return () => removeEventListener("keydown", onKey);
  }, [gi, walk.total, walk.page, walk.per]);

  const del = async (p: PhotoRow) => {
    try {
      await api.del(`/api/photos/${p.id}?confirm=${p.device_id}`);
      showToast(t("Fotka smazána", "Photo deleted"));
      // stay on the same slot (now the next photo), or step back at the end
      if (gi != null && gi >= walk.total - 1) setGi(walk.total > 1 ? gi - 1 : null);
      onDeleted?.(p.id);
    } catch (e) {
      showToast(`${t("Mazání selhalo", "Delete failed")}: ${errText(e)}`);
    }
  };

  const lightSwipe = useSwipe(() => step(1), () => step(-1));
  const gridSwipe = useSwipe(
    () => walk.page * walk.per < walk.total && walk.goto(walk.page + 1),
    () => walk.page > 1 && walk.goto(walk.page - 1),
  );

  if (!photos.length) return <p class="muted">{t("Žádné fotky.", "No photos.")}</p>;
  // Spanning several days, a bare HH:MM:SS label is ambiguous.
  const multiDay = photos.some((p) => p.day !== photos[0].day);
  const base = (walk.page - 1) * walk.per;
  return (
    <>
      <div class="photogrid" {...gridSwipe}>
        {photos.map((p, i) => (
          <button class="frame gcell" key={p.id} onClick={() => setGi(base + i)}>
            <img src={p.url} loading="lazy" alt="" />
            <span class="cap">
              {multiDay ? fmtLocal(p.taken_at) : p.taken_at.slice(11, 19)} · {p.trigger}
            </span>
          </button>
        ))}
      </div>
      {gi != null && (
        <div class="lightbox" ref={box} role="dialog" aria-modal="true" {...lightSwipe}
             aria-label={open ? `${open.device_id} ${fmtLocal(open.taken_at)}` : t("Fotka", "Photo")}
             onClick={close}>
          <button class="nav prev" disabled={gi === 0} title="←" aria-label={t("předchozí fotka", "previous photo")}
                  onClick={(e: Event) => { e.stopPropagation(); step(-1); }}>‹</button>
          <figure onClick={(e: Event) => e.stopPropagation()}>
            {open ? <img src={open.url} alt="" /> : <p class="muted center">{t("Načítám…", "Loading…")}</p>}
            <figcaption>
              {open && (
                <span class="meta">
                  {photoMetaLine({ ...open, taken_local: fmtLocal(open.taken_at) })}
                </span>
              )}
              <span class="muted">{gi + 1}/{walk.total.toLocaleString()}</span>
              {open && <a class="link" href={open.url} download={open.url.split("/").pop()}>⬇ {t("stáhnout", "download")}</a>}
              {open?.deletable && (
                <ConfirmButton class="link danger" onYes={() => del(open)} yes={<>🗑 {t("Smazat", "Delete")}</>}
                               question={t("Smazat z archivu? Nejde vrátit.", "Delete from the archive? Cannot be undone.")}>
                  🗑 {t("smazat", "delete")}
                </ConfirmButton>
              )}
              <button class="link close" onClick={close}>{t("zavřít", "close")} (Esc)</button>
            </figcaption>
          </figure>
          <button class="nav next" disabled={gi === walk.total - 1} title="→" aria-label={t("další fotka", "next photo")}
                  onClick={(e: Event) => { e.stopPropagation(); step(1); }}>›</button>
        </div>
      )}
    </>
  );
}
