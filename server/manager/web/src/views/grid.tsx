import type { ComponentChildren } from "preact";
import { useEffect, useRef, useState } from "preact/hooks";
import { ApiError, api } from "../api";
import { devices, photoBump, refreshDevices, showToast, sortMode } from "../store";
import { lang, t } from "../i18n";
import { fmtAgo, fmtClock, fmtWake } from "../human";
import { ConfirmButton } from "./confirm";
import { photoCaption } from "../caption";
import { enableDragSort } from "../dragsort";
import { moved, reinserted, sorted, withOrder } from "../order";
import type { DeviceSummary, EnrollPending } from "../types";

const statusLabel = (s: string): string =>
  ({
    online: "online",
    offline: "offline",
    sleeping: t("spí", "sleeping"),
    stale: t("bez odezvy", "not responding"),
    unknown: "?",
  })[s] ?? s;

/** The coloured dot — decoration; the StatusPill next to it says it in words. */
export function StatusDot({ status }: { status: string }) {
  return <span class={`dot dot-${status}`} title={statusLabel(status)} aria-hidden="true" />;
}

/** The board's status in words, not by colour alone (#108 P1): online /
 *  sleeping / not responding · 3 min ago / offline · 1 h ago. */
export function StatusPill({ d }: { d: DeviceSummary }) {
  const kinds: Record<string, string> = { online: "ok", sleeping: "ok", stale: "warn", offline: "err" };
  const kind = kinds[d.status] ?? "warn";
  const ago = d.status !== "online" && d.status !== "sleeping" && d.last_seen ? ` · ${fmtAgo(d.last_seen)}` : "";
  return <span class={`pill ${kind}`} title={d.last_seen ? fmtClock(d.last_seen) : undefined}>{statusLabel(d.status)}{ago}</span>;
}

/** The power profile, last on the stat line and named, so it can't be read
 *  as the board's state ("active" next to an offline dot, #108 P1). */
export function Profile({ p }: { p: string | null }) {
  return p ? <span class="muted">{t("profil", "profile")} {p}</span> : null;
}

export function rssiBars(rssi: string | null): string {
  const v = rssi ? parseInt(rssi, 10) : NaN;
  if (Number.isNaN(v)) return "";
  if (v >= -55) return "▂▄▆█";
  if (v >= -65) return "▂▄▆_";
  if (v >= -75) return "▂▄__";
  return "▂___";
}

/** Open the board's own web UI. The manager adds a short-lived login token
 *  when it knows the board's password, so the page opens without a prompt.
 *  The tab is opened synchronously (popup blockers), then pointed at the URL. */
export function openLocal(id: string, path = "/") {
  const w = window.open("about:blank", "_blank");
  api
    .get<{ url: string }>(
      `/api/devices/${id}/local-link?path=${encodeURIComponent(path)}&lang=${lang.value}`)
    .then((r) => {
      if (!w) return void (location.href = r.url);
      w.opener = null;
      w.location.href = r.url;
    })
    .catch(() => {
      w?.close();
      showToast(t("Adresa budky zatím není známá", "The board's address is not known yet"));
    });
}

/** A link into the board's own web UI (#109: navigation is an <a>, an
 *  in-page action a button.link — no third kind). href is the board's own
 *  address, so middle-click, "copy link" and no-JS still work; a plain click
 *  goes through openLocal(), which adds the manager's login token. */
export function LocalLink({ id, path, children }: { id: string; path: string; children: ComponentChildren }) {
  const base = devices.value.find((d) => d.device_id === id)?.local_url ?? null;
  const href = base ? base.replace(/\/$/, "") + path : undefined;
  return (
    <a href={href ?? "#"} target="_blank" rel="noopener"
       onClick={(e: MouseEvent) => {
         if (e.button !== 0 || e.ctrlKey || e.metaKey || e.shiftKey) return;  // the browser's own tab
         e.preventDefault();
         e.stopPropagation();  // inside a device card: not the card's link as well
         openLocal(id, path);
       }}>
      {children}
    </a>
  );
}

/** One link into a page of the board's own web UI (#79: the manager links to
 *  the board's live/local pages instead of re-implementing them). LAN only. */
export function BoardLink({ id, path, children }: { id: string; path: string; children: ComponentChildren }) {
  return (
    <span title={t("Budka na lokální síti — z internetu nedostupná", "The board on its LAN — not reachable from the internet")}>
      <LocalLink id={id} path={path}>{children}</LocalLink>
      <span class="hint"> · {t("jen z LAN", "LAN only")}</span>
    </span>
  );
}

/** Links to the board's own web UI — they work only from its LAN (or VPN). */
export function LocalLinks({ id, url, ipUrl = null, full = false }:
  { id: string; url: string | null; ipUrl?: string | null; full?: boolean }) {
  if (!url) return null;
  const host = `🌐 ${url.replace(/^https?:\/\//, "")}`;
  return (
    <div class="locallinks"
         title={t("Budka na lokální síti — z internetu nedostupná", "The board on its LAN — not reachable from the internet")}>
      <LocalLink id={id} path="/">{host}</LocalLink>
      {full && ipUrl && ipUrl !== url && (
        <a class="hint" href={ipUrl} target="_blank" rel="noopener">
          {ipUrl.replace(/^https?:\/\//, "")}
        </a>
      )}
      {full && (
        <>
          <LocalLink id={id} path="/stream.mjpg">🎥 stream</LocalLink>
          {/* the board page's own player (gain, Stop), not the raw WAV: a
              phone's browser has no live player for an endless /mic.wav (#108) */}
          <LocalLink id={id} path="/#live-mic">🔊 {t("poslech", "listen")}</LocalLink>
          <span class="hint">{t("jen z LAN", "LAN only")}</span>
        </>
      )}
    </div>
  );
}

/** A sleeping board's expected wake (when it was last heard from is in the
 *  StatusPill). */
export function Presence({ d }: { d: DeviceSummary }) {
  if (d.status === "sleeping" && d.next_wake_s)
    return <span class="muted">💤 {fmtWake(d.next_wake_s, d.ds_at)}</span>;
  return null;
}

/** For the "latest photo" <img>s: hidden while there is none (404), shown
 *  again when a later src (the photo bump) loads — the element is reused, so
 *  a bare onError hide used to stick until a page reload. */
export const hideUntilLoaded = {
  onError: (e: Event) => ((e.target as HTMLImageElement).style.display = "none"),
  onLoad: (e: Event) => ((e.target as HTMLImageElement).style.display = ""),
};

function Card({ d, movable }: { d: DeviceSummary; movable: boolean }) {
  const bump = photoBump.value[d.device_id] ?? 0;
  return (
    <div class="card dev-card" data-id={movable ? d.device_id : undefined}>
      <div class="frame thumb">
        <img
          src={`/api/devices/${d.device_id}/photo/latest?b=${bump}`}
          {...hideUntilLoaded}
          alt="" draggable={false}
        />
        {photoCaption(false, d.latest_photo) && <div class="cap">{photoCaption(false, d.latest_photo)}</div>}
      </div>
      <div class="card-body">
        <div class="card-title">
          <StatusDot status={d.status} />
          {/* stretched over the whole card (::after), so the card stays one
              click target without nesting the local links inside an <a> (#105) */}
          <a class="card-link" href={`#/device/${d.device_id}`} draggable={false}>
            <b>{d.name || d.device_id}</b>
            {d.name && <span class="muted"> {d.device_id}</span>}
          </a>
          <StatusPill d={d} />
        </div>
        <div class="statline">
          {d.soc && <span>🔋 {Math.round(parseFloat(d.soc))} %</span>}
          {d.rssi && <span>📶 {rssiBars(d.rssi)}</span>}
          {d.temp && <span>🌡 {d.temp} °C</span>}
          {d.fw_version && <span class="muted">{d.fw_version}</span>}
          <Presence d={d} />
          {(d.auth === "default" || d.auth === "off") && (
            <span class="warn" title={t("Web budky nemá login (nebo má slabé heslo)", "The board's web UI has no login (or a weak one)")}>
              ⚠ login
            </span>
          )}
          <Profile p={d.profile} />
        </div>
        <LocalLinks id={d.device_id} url={d.local_url} />
      </div>
    </div>
  );
}

function FleetLogin({ weak }: { weak: DeviceSummary[] }) {
  const [open, setOpen] = useState(false);
  // the outcome stays on the page (it was an alert): which boards got a
  // password, which failed, which were offline (#108 P5)
  const [result, setResult] = useState<string | null>(null);
  const randomAll = async () => {
    try {
      const r = await api.post<{ results: Record<string, string>; skipped: string[] }>(
        "/api/fleet/web-login", { random: true });
      const ok = Object.entries(r.results).filter(([, v]) => v === "set").map(([k]) => k);
      const bad = Object.entries(r.results).filter(([, v]) => v !== "set");
      setResult(`${t("Náhodné heslo nastaveno", "Random password set")}: ${ok.join(", ") || t("žádné", "none")}` +
            (bad.length ? `\n${t("Nepovedlo se", "Failed")}: ${bad.map(([k, v]) => `${k} (${v})`).join(", ")}` : "") +
            (r.skipped.length ? `\n${t("Vynecháno (offline)", "Skipped (offline)")}: ${r.skipped.join(", ")}` : ""));
    } catch (e) {
      showToast(`${t("Nepovedlo se", "Failed")}: ${e instanceof ApiError ? e.status : e}`);
    }
  };
  return (
    <div class="banner err">
      ⚠ {t("Web budky bez loginu", "Board web UI without a login")}:{" "}
      {weak.map((d) => <a href={`#/device/${d.device_id}`}>{d.name || d.device_id} </a>)}
      <div>
        <ConfirmButton danger={false} onYes={randomAll} yes={<>🎲 {t("Nastavit", "Set them")}</>}
                       question={t("Každé online budce nastavit vlastní náhodné heslo k webu? Manager si je pamatuje — odkazy odsud se přihlásí samy.",
                                   "Give every online board its own random web password? The manager remembers them — links from here log in by themselves.")}>
          🎲 {t("Náhodné heslo všem online budkám", "Random password for every online board")}
        </ConfirmButton>{" "}
        {!open ? (
          <button class="link" onClick={() => setOpen(true)}>{t("nebo stejné heslo ručně", "or one password by hand")}</button>
        ) : (
          <LoginForm target="/api/fleet/web-login" onDone={() => setOpen(false)} />
        )}
      </div>
      {result && <p class="confirm-q" role="status">{result}</p>}
    </div>
  );
}

/** Web-UI login form — POSTs {user, password} to target. Shared by the fleet
 *  banner and the device page. The password is never shown again. */
export function LoginForm({ target, onDone }: { target: string; onDone?: () => void }) {
  const [user, setUser] = useState("admin");
  const [pw, setPw] = useState("");
  const [pw2, setPw2] = useState("");
  const submit = async (e: Event) => {
    e.preventDefault();
    if (pw !== pw2) return showToast(t("Hesla se neshodují", "The passwords differ"));
    if (pw.length < 8) return showToast(t("Heslo aspoň 8 znaků", "Password: at least 8 characters"));
    try {
      await api.post(target, { user, password: pw });
      showToast(t("Login odeslán — budka ho použije hned", "Login sent — the board uses it right away"));
      setPw(""); setPw2("");
      onDone?.();
    } catch (err) {
      const d = err instanceof ApiError ? (err.body as { detail?: string })?.detail : null;
      showToast(`${t("Nepovedlo se", "Failed")}: ${d ?? err}`);
    }
  };
  const val = (f: (v: string) => void) => (e: Event) => f((e.target as HTMLInputElement).value);
  return (
    <form class="inline" onSubmit={submit} autocomplete="off">
      <input placeholder={t("uživatel", "user")} value={user} onInput={val(setUser)} />
      <input type="password" placeholder={t("nové heslo", "new password")} value={pw} onInput={val(setPw)}
             autocomplete="new-password" />
      <input type="password" placeholder={t("znovu", "again")} value={pw2} onInput={val(setPw2)}
             autocomplete="new-password" />
      <button type="submit">{t("nastavit", "set")}</button>
    </form>
  );
}

export function DeviceGrid() {
  const list = devices.value;
  const [pending, setPending] = useState<EnrollPending[]>([]);
  useEffect(() => {
    const load = () => api.get<EnrollPending[]>("/api/enroll/pending").then(setPending).catch(() => {});
    load();
    const t = setInterval(load, 30000);
    return () => clearInterval(t);
  }, []);
  const weak = list.filter((d) => d.auth === "default" || d.auth === "off");
  const mode = sortMode.value; // set from the account menu (#199)
  const shown = sorted(list, mode);
  const custom = mode === "custom" && list.length > 1;
  const [said, setSaid] = useState("");
  // The order is kept on the server (the same on every client): a move shows at
  // once and is stored as the whole list.
  const store = async (order: string[]) => {
    devices.value = withOrder(devices.value, order);
    try {
      await api.put("/api/fleet/order", { order });
    } catch (e) {
      showToast(`${t("Pořadí se nepodařilo uložit", "Could not save the order")}: ${e instanceof ApiError ? e.status : e}`);
      refreshDevices().catch(() => undefined);
    }
  };
  const ids = shown.map((d) => d.device_id);
  const announce = (order: string[], id: string) => {
    const d = list.find((x) => x.device_id === id);
    setSaid(`${d?.name || id}: ${t("pozice", "position")} ${order.indexOf(id) + 1} ${t("z", "of")} ${order.length}`);
  };
  const latest = useRef({ ids, store, announce });
  latest.current = { ids, store, announce };
  const gridRef = useRef<HTMLDivElement>(null);
  useEffect(() => {
    const el = gridRef.current;
    if (!el || !custom) return;
    return enableDragSort(el, (id, targetId) => {
      const order = reinserted(latest.current.ids, id, targetId);
      latest.current.store(order);
      latest.current.announce(order, id);
    });
  }, [custom, list.length > 0]);
  // keyboard fallback: Alt + arrows on a focused card moves it
  const onKey = (e: KeyboardEvent) => {
    if (!custom || !e.altKey) return;
    const delta = e.key === "ArrowLeft" || e.key === "ArrowUp" ? -1 : e.key === "ArrowRight" || e.key === "ArrowDown" ? 1 : 0;
    const card = (e.target as HTMLElement).closest<HTMLElement>(".dev-card[data-id]");
    if (!delta || !card) return;
    e.preventDefault();
    const id = card.dataset.id as string;
    const order = moved(ids, id, delta);
    if (order === ids) return;
    store(order);
    announce(order, id);
    setTimeout(() => gridRef.current?.querySelector<HTMLElement>(`.dev-card[data-id="${id}"] .card-link`)?.focus(), 0);
  };
  return (
    <>
      <h1 class="sr-only">{t("Zařízení", "Devices")}</h1>
      {weak.length > 0 && <FleetLogin weak={weak} />}
      {pending.map((p) => (
        <div class="banner">
          🔐 <a href={`#/device/${p.device_id}`}>{p.device_id}</a>{" "}
          {t("čeká na schválení certifikátu", "is waiting for certificate approval")}{" "}
          ({p.reason === "rekey" ? t("nový klíč", "new key") : t("nové zařízení", "new device")})
        </div>
      ))}
      {list.length ? (
        <>
          {custom && (
            <p class="hint grid-hint">
              {t("Karty přetáhni a změníš pořadí (na telefonu podrž prst). Z klávesnice: Alt + šipky na kartě.",
                 "Drag the cards to reorder them (on a phone, press and hold). Keyboard: Alt + arrow keys on a card.")}
            </p>
          )}
          <div class="sr-only" role="status" aria-live="polite">{said}</div>
          <div class="grid" ref={gridRef} onKeyDown={onKey}>
            {shown.map((d) => <Card key={d.device_id} d={d} movable={custom} />)}
          </div>
        </>
      ) : (
        <p class="muted center">{t("Zatím žádná zařízení — čekám na MQTT…", "No devices yet — waiting for MQTT…")}</p>
      )}
    </>
  );
}
