import { ClearFilters, FilterBar } from "./filterbar";
import type { ComponentChildren } from "preact";
import { useEffect, useRef, useState } from "preact/hooks";
import { api } from "../api";
import { t } from "../i18n";
import { devices } from "../store";
import type { PhotoRow } from "../types";
import { PhotoGrid } from "./device";
import { DateTimeField } from "./datetimefield";

interface GalleryPage {
  total: number;
  page: number;
  pages: number;
  per_page: number;
  triggers: Record<string, number>;
  devices: string[]; // every device with archived photos, removed ones too
  photos: PhotoRow[];
}

const GAP = 8; // rem-independent: .photogrid gap + the 160px column minimum (styles.css)
const MIN_COL = 160;
const pad = (n: number) => String(n).padStart(2, "0");
/** a Date as a datetime-local value, in local time */
const local = (d: Date) =>
  `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}T${pad(d.getHours())}:${pad(d.getMinutes())}`;

/** How many photos fill the screen below the header and filters: the columns
 *  the grid really gets at this width, as many rows as fit. */
function fit(width: number): number {
  const cols = Math.max(1, Math.floor((width + GAP) / (MIN_COL + GAP)));
  const cell = (width - (cols - 1) * GAP) / cols;
  const rows = Math.max(2, Math.floor((innerHeight - 330) / (cell * 0.75 + GAP)));
  return cols * rows;
}

/** The one photo listing of the manager: the global gallery (`device` empty,
 *  with a board filter) and a board's Photos tab share its filters (trigger,
 *  date-time range) and its classic numbered paging. */
export function PhotoBrowser({ device, boardLink }: { device?: string; boardLink?: ComponentChildren }) {
  const [board, setBoard] = useState("");
  const [trigger, setTrigger] = useState("");
  const [since, setSince] = useState("");
  const [until, setUntil] = useState("");
  const [page, setPage] = useState(1);
  const [per, setPer] = useState(0);
  const [data, setData] = useState<GalleryPage | null>(null);
  const [nonce, setNonce] = useState(0);
  const wrap = useRef<HTMLDivElement>(null);

  // page size follows the window (and keeps the first photo on screen)
  useEffect(() => {
    let raf = 0;
    const calc = () => {
      const w = wrap.current?.clientWidth ?? 0;
      if (w) setPer(fit(w));
    };
    const on = () => { cancelAnimationFrame(raf); raf = requestAnimationFrame(calc); };
    calc();
    addEventListener("resize", on);
    return () => { removeEventListener("resize", on); cancelAnimationFrame(raf); };
  }, []);

  const dev = device ?? board;
  useEffect(() => {
    if (!per) return;
    let live = true;
    const q = new URLSearchParams({ page: String(page), per_page: String(per) });
    if (dev) q.set("device", dev);
    if (trigger) q.set("trigger", trigger);
    if (since) q.set("since", since);
    if (until) q.set("until", until);
    // keep the old page until the new one lands: no flash that unmounts the
    // filters mid-click
    api.get<GalleryPage>(`/api/gallery?${q}`).then((d) => {
      if (!live) return;
      setData(d);
      if (d.page !== page) setPage(d.page); // the server clamped it (filter narrowed)
    }).catch(() => undefined);
    return () => { live = false; };
  }, [dev, trigger, since, until, page, per, nonce]);

  const query = JSON.stringify([dev, trigger, since, until]);
  const loadPage = (p: number) => {
    const q = new URLSearchParams({ page: String(p), per_page: String(data?.per_page ?? per) });
    if (dev) q.set("device", dev);
    if (trigger) q.set("trigger", trigger);
    if (since) q.set("since", since);
    if (until) q.set("until", until);
    return api.get<GalleryPage>(`/api/gallery?${q}`).then((d) => d.photos);
  };
  const filter = <T,>(set: (v: T) => void) => (v: T) => { set(v); setPage(1); };
  const reset = () => { setBoard(""); setTrigger(""); setSince(""); setUntil(""); setPage(1); };
  const last = (h: number) => { const d = new Date(Date.now() - h * 3600e3); setSince(local(d)); setUntil(""); setPage(1); };
  const today = () => { const d = new Date(); d.setHours(0, 0, 0, 0); setSince(local(d)); setUntil(""); setPage(1); };
  const filtered = !!(board || trigger || since || until);

  const names = new Map(devices.value.map((d) => [d.device_id, d.name]));
  const ids = [...new Set([...(data?.devices ?? []), ...(board ? [board] : [])])].sort();
  const label = (id: string) =>
    names.has(id) ? names.get(id) || id : `${id} (${t("odebraná", "removed")})`;
  const on = (e: Event) => (e.target as HTMLInputElement).value;

  return (
    <div ref={wrap}>
      <FilterBar>
        {!device && (
          <select aria-label={t("Zařízení", "Device")} value={board} onChange={(e: Event) => filter(setBoard)(on(e))}>
            <option value="">{t("všechna zařízení", "all devices")}</option>
            {ids.map((id) => <option value={id}>{label(id)}</option>)}
          </select>
        )}
        <select aria-label={t("Spouštěč", "Trigger")} value={trigger} onChange={(e: Event) => filter(setTrigger)(on(e))}>
          <option value="">{t("všechny triggery", "all triggers")}</option>
          {Object.entries(data?.triggers ?? {}).map(([k, n]) => <option value={k}>{k} ({n})</option>)}
          {trigger && !(trigger in (data?.triggers ?? {})) && <option value={trigger}>{trigger}</option>}
        </select>
        <DateTimeField label={t("od", "from")} value={since} max={until || undefined}
                       onChange={(v) => filter(setSince)(v)} />
        <DateTimeField label={t("do", "to")} value={until} min={since || undefined}
                       onChange={(v) => filter(setUntil)(v)} />
        <span class="presets">
          <button class="link" onClick={today}>{t("dnes", "today")}</button>
          <button class="link" onClick={() => last(24)}>24 h</button>
          <button class="link" onClick={() => last(24 * 7)}>{t("7 dní", "7 days")}</button>
          <ClearFilters active={filtered} onClear={reset} />
        </span>
        {boardLink}
      </FilterBar>
      {!data
        ? <p class="muted center">{t("Načítám…", "Loading…")}</p>
        : (
          <>
            <PhotoGrid photos={data.photos} onDeleted={() => setNonce((n) => n + 1)}
                       walk={{ total: data.total, page: data.page, per: data.per_page, key: `${query}|${data.per_page}|${nonce}`,
                               load: loadPage, goto: setPage }} />
            <Pager d={data} onPage={setPage} />
          </>
        )}
    </div>
  );
}

/** Page numbers only (the arrows would repeat them): first, last and a window
 *  around the current page, as many as fit the width, "…" for the gaps. */
function Pager({ d, onPage }: { d: GalleryPage; onPage: (p: number) => void }) {
  const box = useRef<HTMLSpanElement>(null);
  const [est, setEst] = useState(9); // how many 2-digit buttons the width holds
  const [fit, setFit] = useState(9); // est, shrunk until the real row (wider 4-digit labels) fits
  useEffect(() => {
    const el = box.current;
    if (!el) return;
    const calc = () => { const n = Math.max(7, Math.floor((el.clientWidth + 4) / 40)); setEst(n); setFit(n); };
    calc();
    const ro = new ResizeObserver(calc);
    ro.observe(el);
    return () => ro.disconnect();
  }, [d.total === 0]);
  const nums = pageList(d.page, d.pages, fit);
  useEffect(() => { // measure what was drawn; fewer numbers until nothing is clipped
    const el = box.current;
    if (el && fit > 7 && el.scrollWidth > el.clientWidth + 1) setFit(fit - 1);
  }, [fit, d.page, d.pages, est]);
  if (d.total === 0) return null;
  const from = (d.page - 1) * d.per_page + 1;
  const to = Math.min(d.total, d.page * d.per_page);
  return (
    <nav class="pager" aria-label={t("Stránkování", "Pages")}>
      <span class="muted">{from}–{to} {t("z", "of")} {d.total.toLocaleString()}</span>
      <span class="pages" ref={box}>
        {d.pages > 1 && nums.map((p) => p === null
          ? <span class="muted gap" aria-hidden="true">…</span>
          : <button class={p === d.page ? "active" : ""} aria-current={p === d.page ? "page" : undefined}
                    onClick={() => onPage(p)}>{p}</button>)}
      </span>
    </nav>
  );
}

/** At most `slots` entries (slots >= 7): every page when they fit, else the
 *  first and the last page and, between them, a window that always holds the
 *  current page and both its neighbours. Short on room, the outer numbers go
 *  first: 1 2 3 4 5 … N near the start, 1 … N-4 … N near the end, and
 *  1 … c-1 c c+1 … N between (more numbers in the window when there is room). */
export function pageList(page: number, pages: number, slots: number): (number | null)[] {
  slots = Math.max(7, slots);
  if (pages <= slots) return Array.from({ length: pages }, (_, i) => i + 1);
  page = Math.min(Math.max(page, 1), pages);
  const range = (a: number, b: number) => Array.from({ length: b - a + 1 }, (_, i) => a + i);
  if (page <= slots - 3) return [...range(1, slots - 2), null, pages];
  if (page >= pages - slots + 4) return [1, null, ...range(pages - slots + 3, pages)];
  const w = slots - 4; // window width between the two gaps
  const lo = page - Math.floor((w - 1) / 2);
  return [1, null, ...range(lo, lo + w - 1), null, pages];
}
