import { useEffect, useRef, useState } from "preact/hooks";
import { api } from "./api";
import { lang, setLang, t } from "./i18n";
import { DeviceGrid } from "./views/grid";
import { DeviceView } from "./views/device";
import { GalleryView } from "./views/gallery";
import { TokensView } from "./views/tokens";
import { LoginView } from "./views/login";
import { auth, deviceCrumb, devices, disconnectWs, refreshAuth, setSortMode, sortMode, toast, wsState } from "./store";
import { SORT_MODES } from "./order";
import { sortLabel } from "./sortlabel";
import { newVersion } from "./pwa";
import logoUrl from "./logo.svg"; // the boot-screen mark; the board serves the same file (#90)

function useHashRoute(): string {
  const [route, setRoute] = useState(location.hash.slice(1) || "/");
  useEffect(() => {
    const on = () => setRoute(location.hash.slice(1) || "/");
    addEventListener("hashchange", on);
    return () => removeEventListener("hashchange", on);
  }, []);
  return route;
}

export function App() {
  const route = useHashRoute();
  const a = auth.value;
  const devId = route.match(/^\/device\/(cb-[a-f0-9]{6})$/)?.[1] ?? null;
  const onDevice = devId !== null;
  // The header says "Chytrá Budka <board name>" on a device page. The name comes
  // from the device list when it is already loaded, else from the device page
  // itself; until one of them knows, the slot stays empty (never a placeholder
  // that flips to the final text, #138). No name set → the id.
  const crumb = deviceCrumb.value;
  const fromPage = crumb && crumb.id === devId ? crumb : null;
  const fromList = devId ? devices.value.find((d) => d.device_id === devId) : undefined;
  const known = fromPage ? true : !!fromList;
  const boardName = (fromPage ? fromPage.name : fromList?.name) || "";
  const boardLabel = known ? boardName || devId : "";
  // document.title is built the same way
  useEffect(() => {
    document.title = onDevice
      ? `Chytrá Budka${boardLabel ? ` ${boardLabel}${boardName ? ` (${devId})` : ""}` : ""}`
      : route === "/gallery" ? `Chytrá Budka ${t("Galerie", "Gallery")}` : "Chytrá Budka manager";
  }, [boardLabel, boardName, devId, route, lang.value]);
  // the tab bar sticks right under the header: tell CSS how tall the header is
  useEffect(() => {
    const el = document.querySelector(".hdr-wrap");
    if (!el) return;
    const set = () => document.documentElement.style.setProperty("--hdr-h", `${el.getBoundingClientRect().height}px`);
    set();
    const ro = new ResizeObserver(set);
    ro.observe(el);
    return () => ro.disconnect();
  }, [a?.logged_in, a?.mode, onDevice]);

  if (a === null) return <p class="muted center">…</p>;
  if (a.mode !== "off" && !a.logged_in) return <LoginView />;

  let view;
  const devMatch = route.match(/^\/device\/(cb-[a-f0-9]{6})$/);
  if (devMatch) view = <DeviceView id={devMatch[1]} />;
  else if (route === "/gallery") view = <GalleryView />;
  else if (route === "/tokens" && a.tokens) view = <TokensView />;
  else view = <DeviceGrid />;

  const logout = async () => {
    await api.post("/api/logout").catch(() => undefined);
    disconnectWs();
    await refreshAuth();
  };

  return (
    <>
      {/* same chrome and the same .page column as the board's own pages
          (tokens.css, #75/#90) */}
      <div class="hdr-wrap"><div class="page">
        <header class="hdr">
          <a class="brand" href="#/">
            <span class="logo-wrap">
              <img class="logo" src={logoUrl} alt="" width={43} height={34} />
              <LiveBadge />
            </span>
            <span class={onDevice ? "btitle dev" : "btitle"} title={onDevice && boardName ? devId! : undefined}>
              <span class="bname">Chytrá Budka</span>{" "}
              <small>{onDevice ? boardLabel : "manager"}</small>
            </span>
          </a>
          <nav class="topnav" aria-label={t("Hlavní", "Main")}>
            <a href="#/" class={route === "/" || route.startsWith("/device/") ? "cur" : ""}
               aria-current={route === "/" ? "page" : undefined}>{t("Zařízení", "Devices")}</a>
            <a href="#/gallery" class={route === "/gallery" ? "cur" : ""}
               aria-current={route === "/gallery" ? "page" : undefined}>{t("Galerie", "Gallery")}</a>
          </nav>
          <span class="hdr-tools">
            <AccountMenu user={a.user} tokens={!!a.tokens} onLogout={logout} />
          </span>
        </header>
      </div></div>
      <main class="page">
        {newVersion.value && (
          <div class="banner" role="status">
            {t("Je nasazená nová verze manageru. ", "A new version of the manager is deployed. ")}
            <button class="link" onClick={() => location.reload()}>{t("Načíst znovu", "Reload")}</button>
          </div>
        )}
        {view}
      </main>
      <BuildLine />
      {/* always in the DOM, so a screen reader announces each new toast (#105) */}
      <div role="status" aria-live="polite">{toast.value && <div class="toast">{toast.value}</div>}</div>
    </>
  );
}

/** The live connection, built into the logo (#146): a badge in the corner of
 *  the mark. The state is in its shape as well as its colour — a solid dot is
 *  live, a ring is connecting, a dot with a cross is disconnected — and in its
 *  title / accessible name. */
const LIVE_TEXT = {
  open: ["živé spojení", "live connection"],
  connecting: ["připojuji…", "connecting…"],
  closed: ["spojení přerušeno", "disconnected"],
} as const;
function LiveBadge() {
  const st = wsState.value;
  const [cs, en] = LIVE_TEXT[st];
  const text = t(cs, en);
  return (
    <svg class={`ws-badge ws-${st}`} viewBox="0 0 14 14" role="img" aria-label={text}>
      <title>{text}</title>
      <circle class="ws-ring" cx="7" cy="7" r="6.5" />
      {st === "open" && <circle cx="7" cy="7" r="4" class="ws-fill" />}
      {st === "connecting" && <circle cx="7" cy="7" r="3.2" class="ws-hollow" />}
      {st === "closed" && (
        <>
          <circle cx="7" cy="7" r="4.6" class="ws-fill" />
          <path d="M5 5l4 4M9 5l-4 4" class="ws-x" />
        </>
      )}
    </svg>
  );
}

/** Everything about "me" behind one button: who is logged in, API tokens,
 *  language, log out (#146). A menu button: Escape and a click outside close
 *  it, the arrow keys move between the items. */
function AccountMenu({ user, tokens, onLogout }: { user: string | null; tokens: boolean; onLogout: () => void }) {
  const [open, setOpen] = useState(false);
  const box = useRef<HTMLSpanElement>(null);
  const named = !!user && user !== "anonymous";
  useEffect(() => {
    if (!open) return;
    const onDown = (e: Event) => { if (!box.current?.contains(e.target as Node)) setOpen(false); };
    const onKey = (e: KeyboardEvent) => {
      if (e.key === "Escape") { setOpen(false); box.current?.querySelector<HTMLElement>(".acct-btn")?.focus(); }
      if (e.key === "ArrowDown" || e.key === "ArrowUp") {
        const items = [...(box.current?.querySelectorAll<HTMLElement>("[role^=menuitem]") ?? [])];
        const i = items.indexOf(document.activeElement as HTMLElement);
        items[(i + (e.key === "ArrowDown" ? 1 : items.length - 1)) % items.length]?.focus();
        e.preventDefault();
      }
    };
    addEventListener("pointerdown", onDown);
    addEventListener("keydown", onKey);
    box.current?.querySelector<HTMLElement>("[role=menuitem]")?.focus();
    return () => { removeEventListener("pointerdown", onDown); removeEventListener("keydown", onKey); };
  }, [open]);
  const close = () => setOpen(false);
  return (
    <span class="acct" ref={box}>
      <button class="acct-btn" aria-haspopup="menu" aria-expanded={open}
              aria-label={named ? `${t("Účet", "Account")}: ${user}` : t("Účet", "Account")}
              title={named ? user! : t("Účet", "Account")} onClick={() => setOpen(!open)}>
        {named
          ? <span aria-hidden="true">{user!.trim().charAt(0).toUpperCase() || "?"}</span>
          : <svg viewBox="0 0 24 24" width="18" height="18" aria-hidden="true">
              <circle cx="12" cy="8" r="4" /><path d="M4 21c0-4.4 3.6-7 8-7s8 2.6 8 7" />
            </svg>}
      </button>
      {open && (
        <div class="acct-menu" role="menu" aria-label={t("Účet", "Account")}>
          {named && <div class="acct-who muted" role="presentation">{user}</div>}
          {tokens && <a role="menuitem" href="#/tokens" onClick={close}>{t("API tokeny", "API tokens")}</a>}
          <div class="acct-group muted" role="presentation">{t("Řazení budek", "Sort boards")}</div>
          {SORT_MODES.map((m) => (
            <button key={m} role="menuitemradio" aria-checked={sortMode.value === m}
                    class={sortMode.value === m ? "acct-on" : undefined}
                    onClick={() => { setSortMode(m); close(); }}>
              {sortMode.value === m ? "● " : "○ "}{sortLabel(m)}
            </button>
          ))}
          <button role="menuitem" onClick={() => { setLang(lang.value === "cs" ? "en" : "cs"); close(); }}>
            {t("Jazyk", "Language")}: {lang.value === "cs" ? "English" : "Čeština"}
          </button>
          {named && <button role="menuitem" onClick={() => { close(); onLogout(); }}>{t("Odhlásit", "Log out")}</button>}
        </div>
      )}
    </span>
  );
}

interface BuildInfo { version: string; sha: string; short: string; built: string | null }

/** "manager fecbaf8 · 2026-11-04 10:30" — which build cb.example.com runs (#128);
 *  the sha links to its commit. A local build says "dev". */
function BuildLine() {
  const [b, setB] = useState<BuildInfo | null>(null);
  useEffect(() => { api.get<BuildInfo>("/api/version").then(setB).catch(() => undefined); }, []);
  if (!b) return null;
  const built = b.built ? new Date(b.built) : null;
  const pad = (n: number) => String(n).padStart(2, "0");
  const when = built && !Number.isNaN(built.getTime())
    ? `${built.getFullYear()}-${pad(built.getMonth() + 1)}-${pad(built.getDate())} ${pad(built.getHours())}:${pad(built.getMinutes())}`
    : null;
  return (
    <footer class="page buildline">
      manager{" "}
      {b.sha === "dev"
        ? <span title={t("lokální build bez CI", "local build, not from CI")}>dev</span>
        : <a href={`https://git.example.com/alice/chytra-budka/commit/${b.sha}`} title={b.sha}><code>{b.short}</code></a>}
      {when && <> · <time dateTime={b.built!}>{when}</time></>}
    </footer>
  );
}
