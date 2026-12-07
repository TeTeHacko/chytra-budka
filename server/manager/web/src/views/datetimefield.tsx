import { useEffect, useRef, useState } from "preact/hooks";
import { locale, t } from "../i18n";

/* Our own date-time picker: the native datetime-local one follows the
 * browser's locale, not the UI language (English names, Sunday first in the
 * Czech UI, #140). Month and weekday names come from Intl in the UI language,
 * weeks start on Monday. Value: "YYYY-MM-DDTHH:MM" local time, or "". */

const pad = (n: number) => String(n).padStart(2, "0");
const ymd = (y: number, m: number, d: number) => `${y}-${pad(m + 1)}-${pad(d)}`;

function parse(v: string): { y: number; m: number; d: number; h: number; mi: number } | null {
  const m = v.match(/^(\d{4})-(\d{2})-(\d{2})T(\d{2}):(\d{2})/);
  return m ? { y: +m[1], m: +m[2] - 1, d: +m[3], h: +m[4], mi: +m[5] } : null;
}

/** "4. 11. 2026 18:30" / "11/4/2026, 6:30 PM" in the UI language */
function show(v: string): string {
  const p = parse(v);
  if (!p) return "";
  return new Intl.DateTimeFormat(locale(), { dateStyle: "medium", timeStyle: "short" })
    .format(new Date(p.y, p.m, p.d, p.h, p.mi));
}

export function DateTimeField({ label, value, onChange, min, max }:
  { label: string; value: string; onChange: (v: string) => void; min?: string; max?: string }) {
  const [open, setOpen] = useState(false);
  const cur = parse(value);
  const now = new Date();
  const [view, setView] = useState({ y: cur?.y ?? now.getFullYear(), m: cur?.m ?? now.getMonth() });
  const [h, setH] = useState(cur?.h ?? 0);
  const [mi, setMi] = useState(cur?.mi ?? 0);
  const [day, setDay] = useState(cur ? ymd(cur.y, cur.m, cur.d) : "");
  const box = useRef<HTMLSpanElement>(null);

  // reopen on the current value
  useEffect(() => {
    if (!open) return;
    const p = parse(value);
    const n = new Date();
    setView({ y: p?.y ?? n.getFullYear(), m: p?.m ?? n.getMonth() });
    setH(p?.h ?? 0); setMi(p?.mi ?? 0);
    setDay(p ? ymd(p.y, p.m, p.d) : "");
  }, [open]);
  useEffect(() => {
    if (!open) return;
    const away = (e: Event) => { if (!box.current?.contains(e.target as Node)) setOpen(false); };
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") setOpen(false); };
    addEventListener("pointerdown", away);
    addEventListener("keydown", esc);
    return () => { removeEventListener("pointerdown", away); removeEventListener("keydown", esc); };
  }, [open]);

  const fmt = new Intl.DateTimeFormat(locale(), { month: "long", year: "numeric" });
  const wd = new Intl.DateTimeFormat(locale(), { weekday: "short" });
  // 2024-01-01 is a Monday
  const weekdays = [...Array(7)].map((_, i) => wd.format(new Date(2024, 0, 1 + i)));
  const first = (new Date(view.y, view.m, 1).getDay() + 6) % 7; // Monday = 0
  const days = new Date(view.y, view.m + 1, 0).getDate();
  const cells: (number | null)[] = [...Array(first).fill(null), ...Array.from({ length: days }, (_, i) => i + 1)];
  const step = (d: number) => {
    const x = new Date(view.y, view.m + d, 1);
    setView({ y: x.getFullYear(), m: x.getMonth() });
  };
  const apply = (d: string, hh = h, mm = mi) => {
    if (d) onChange(`${d}T${pad(hh)}:${pad(mm)}`);
  };
  const out = (d: number) => {
    const key = `${ymd(view.y, view.m, d)}T`;
    return (!!min && key + "23:59" < min) || (!!max && key + "00:00" > max);
  };

  return (
    <span class="dtf" ref={box}>
      <button type="button" class="dtf-btn" aria-haspopup="dialog" aria-expanded={open}
              onClick={() => setOpen(!open)}>
        <span class="muted">{label}</span> {value ? show(value) : "—"}
      </button>
      {open && (
        <div class="dtf-pop" role="dialog" aria-label={label}>
          <div class="dtf-head">
            <button type="button" class="link" aria-label={t("předchozí měsíc", "previous month")} onClick={() => step(-1)}>‹</button>
            <b>{fmt.format(new Date(view.y, view.m, 1))}</b>
            <button type="button" class="link" aria-label={t("další měsíc", "next month")} onClick={() => step(1)}>›</button>
          </div>
          <div class="dtf-grid">
            {weekdays.map((w) => <span class="muted dtf-wd">{w}</span>)}
            {cells.map((d) => d === null ? <span /> : (
              <button type="button" disabled={out(d)}
                      class={ymd(view.y, view.m, d) === day ? "active" : ""}
                      aria-pressed={ymd(view.y, view.m, d) === day}
                      onClick={() => { const k = ymd(view.y, view.m, d); setDay(k); apply(k); }}>{d}</button>
            ))}
          </div>
          <div class="dtf-time">
            <select aria-label={t("hodiny", "hours")} value={h}
                    onChange={(e: Event) => { const v = +(e.target as HTMLSelectElement).value; setH(v); apply(day, v, mi); }}>
              {[...Array(24)].map((_, i) => <option value={i}>{pad(i)}</option>)}
            </select>
            :
            <select aria-label={t("minuty", "minutes")} value={mi}
                    onChange={(e: Event) => { const v = +(e.target as HTMLSelectElement).value; setMi(v); apply(day, h, v); }}>
              {[...Array(60)].map((_, i) => <option value={i}>{pad(i)}</option>)}
            </select>
            <span class="dtf-actions">
              <button type="button" class="link" onClick={() => { onChange(""); setOpen(false); }}>{t("vymazat", "clear")}</button>
              <button type="button" class="link" onClick={() => setOpen(false)}>{t("hotovo", "done")}</button>
            </span>
          </div>
        </div>
      )}
    </span>
  );
}
