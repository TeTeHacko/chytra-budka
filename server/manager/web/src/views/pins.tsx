import { useRef, useState } from "preact/hooks";
import { api, ApiError } from "../api";
import { showToast } from "../store";
import { t } from "../i18n";
import type { DeviceDetail } from "../types";
import { lockState } from "../lock";
import {
  applyPhase, checkSet, checkXp, type Ctx, fnOptions, type Fn, formatFn, HAND, liveOnlyWarn, parseFn,
  resolve, rulesFromMeta, T_ADC, T_SD, T_WAKE, W, WARN_TEXT, XP_MAX, XP_TYPES, type XpType, xpDefaultAddr,
  xpSlots,
  pinRowVisible, parkedSlots,
} from "../pinRules";
import { CheckFilter, ClearFilters, FilterBar } from "./filterbar";
import { ConfirmButton } from "./confirm";

/** The pin map editor (#125): every slot in one grid, the board's rules
 *  checked before sending, one Apply with one confirm, then a reboot — the
 *  board binds pins at boot only, so state/pins (the live column) is the map
 *  it booted with. Rules: ../pinRules.ts (a copy of firmware pinmap.c). */

const isOn = (v: string | null | undefined) => /^(on|true|1)$/i.test(v ?? "");
const onOff = (b: boolean) => (b ? "ON" : "OFF");
const hex = (n: number) => `0x${n.toString(16).toUpperCase().padStart(2, "0")}`;

/** A knob the board hasn't announced (x-slot of an unconfigured expander,
 *  _inv/_pwr of an unmapped slot) holds its firmware default. */
function defaultOf(key: string): string {
  if (/^pin_[dx]\d+$/.test(key)) return "none";
  if (/_inv$|^xp\d+_irq$/.test(key)) return "OFF";
  if (/_pwr$/.test(key)) return "0";
  const m = /^xp(\d+)_(type|addr)$/.exec(key);
  if (m) return m[2] === "type" ? "none" : String(xpDefaultAddr(Number(m[1])));
  return "";
}

const warnList = (w: number) =>
  WARN_TEXT.filter(([bit]) => w & bit).map(([, cs, en]) => t(cs, en));

interface BatchResult {
  applied: { key: string; value: string; clamped: boolean }[];
  failed: { key: string; value: string; error: string } | null;
  not_sent: string[];
}

export function PinEditor({ dev, onChanged }: { dev: DeviceDetail; onChanged: () => void }) {
  const id = dev.device_id;
  const cfg = dev.config;
  // the board's own rules (meta/pins, #127), else the hand-copied table
  const rules = rulesFromMeta(dev.pins_meta) ?? HAND;
  const [edits, setEdits] = useState<Record<string, string>>({});
  const [asking, setAsking] = useState(false);
  const [typed, setTyped] = useState("");
  const [busy, setBusy] = useState(false);
  const [result, setResult] = useState<BatchResult | null>(null);
  const [usedOnly, setUsedOnly] = useState(false);
  const [wired, setWired] = useState(false); // "I moved the wires" (#164)
  const [undo, setUndo] = useState<{ key: string; value: string }[]>([]); // what a failed batch already changed
  const sentConfirm = useRef("");
  const locked = !dev.danger;
  // a dead holder is not a blocker (#164): the heartbeat (every 5 min) froze
  // 15 min ago; an older bench_lock.sh without one: `since` older than 3 h
  const lockStale = lockState(dev.lock, Date.now()).stale;
  const benchLock = dev.lock?.held && !lockStale ? dev.lock : null;

  if (!cfg["pin_d0"])
    return (
      <p class="muted">
        {t("Budka neohlásila mapu pinů v2 (pin_d0…). Starší firmware, nebo ještě čekám na discovery.",
           "The board has not announced a pin map v2 (pin_d0…). Older firmware, or discovery is still arriving.")}
      </p>
    );

  const stored = (key: string) => cfg[key]?.value ?? defaultOf(key);
  const val = (key: string) => edits[key] ?? stored(key);
  // a pin value is compared canonically ("soil" = "soil.1", fw review #125)
  const canon = (key: string, v: string) => {
    if (!/^pin_[dx]\d+$/.test(key)) return v;
    const f = parseFn(v, rules.kinds);
    return f ? formatFn(f, rules.kinds) : v;
  };
  const set = (key: string, v: string) =>
    setEdits((e) => {
      const n = { ...e };
      if (canon(key, v) === canon(key, stored(key))) delete n[key]; else n[key] = v;
      return n;
    });

  // the map + the context the board checks against: as it will be after
  // Apply (val) and as the board holds it now (stored)
  const build = (get: (key: string) => string) => {
    const ctx: Ctx = { board: get("board") || "auto", sd_enabled: isOn(get("sd_enabled")), xp: {}, inv: {}, rules };
    for (let k = 1; k <= XP_MAX; k++)
      ctx.xp[k] = { type: (get(`xp${k}_type`) || "none") as XpType, addr: Number(get(`xp${k}_addr`)), irq: isOn(get(`xp${k}_irq`)) };
    const slots = rules.gpio.map((_, i) => `d${i}`);
    for (let k = 1; k <= XP_MAX; k++) if (ctx.xp[k].type !== "none") slots.push(...xpSlots(k));
    for (const s of slots) ctx.inv[s] = isOn(get(`pin_${s}_inv`));
    const fn: Record<string, Fn> = {};
    const pwr: Record<string, number> = {};
    const unparsed: string[] = [];
    for (const s of slots) {
      const f = parseFn(get(`pin_${s}`), rules.kinds);
      if (f) fn[s] = f; else unparsed.push(s);
      pwr[s] = Number(get(`pin_${s}_pwr`)) || 0;
    }
    return { ctx, slots, fn, pwr, unparsed, res: resolve(ctx, slots, fn, pwr) };
  };
  const { ctx, slots, fn, pwr, unparsed, res } = build(val);
  const now = build(stored);
  const xpErr: Record<number, string | null> = {};
  for (let k = 1; k <= XP_MAX; k++) xpErr[k] = checkXp(ctx, k);

  const live = new Map((dev.pins?.slots ?? []).map((x) => [x.s, x]));
  const liveXp = new Map((dev.pins?.xp ?? []).map((x) => [x.k, x]));

  // an expander switched off would leave its mapped pins unavailable at boot
  // (fw, #125) — unmap them in the same Apply
  const setXpType = (k: number, v: string) => {
    set(`xp${k}_type`, v);
    if (v === "none")
      for (const s of xpSlots(k)) if (stored(`pin_${s}`) !== "none") set(`pin_${s}`, "none");
  };

  // microSD on takes d8–d10: unmap them in the same Apply (fw review #125)
  const setSd = (on: boolean) => {
    set("sd_enabled", onOff(on));
    if (on) for (const s of ["d8", "d9", "d10"]) if (canon(`pin_${s}`, val(`pin_${s}`)) !== "none") set(`pin_${s}`, "none");
  };

  const changes = Object.entries(edits).sort((a, b) => applyPhase(a[0]) - applyPhase(b[0]));
  const touched = (s: string) => [`pin_${s}`, `pin_${s}_inv`, `pin_${s}_pwr`].some((k) => edits[k] !== undefined);
  // Block only what THIS Apply breaks or touches (fw review #125): a slot the
  // board already refuses today is shown, but must not lock the editor.
  const blockers = [
    ...unparsed.filter((s) => touched(s) || !now.unparsed.includes(s))
      .map((s) => `${s}: ${t("neznámá funkce", "unknown function")} "${val(`pin_${s}`)}"`),
    ...slots.filter((s) => res[s]?.refuse && (touched(s) || !now.res[s]?.refuse))
      .map((s) => `${s}: ${res[s].refuse}`),
    ...Object.entries(xpErr).filter(([, e]) => e).map(([k, e]) => `xp${k}: ${e}`),
  ];
  // a bus or UART needs both its pins (#164): SDA without SCL is not a map the
  // board can use, and a Apply must not leave one behind
  const halfNow = (s: string) => !!now.res[s]?.warn && !!(now.res[s].warn & W.HALF_PAIR);
  const halfPairs = slots.filter((s) => res[s]?.available && (res[s].warn & W.HALF_PAIR) && (touched(s) || !halfNow(s)))
    .map((s) => `${s}: ${t("chybí druhá polovina páru (SDA/SCL, TX/RX)", "the other half of the pair (SDA/SCL, TX/RX) is missing")}`);
  blockers.push(...halfPairs);
  // a bus the board has today that this Apply moves or removes: the map is
  // not the wiring (the bench's OLED and BMP388 went dark, #164)
  const busKinds = Object.entries(rules.kinds).filter(([, k]) => k.pair).map(([n]) => n);
  const slotOf = (m: Record<string, Fn>, kind: string) => slots.find((x) => m[x]?.kind === kind) ?? null;
  const busMoves = busKinds.flatMap((k) => {
    const was = slotOf(now.fn, k);
    const will = slotOf(fn, k);
    return was && was !== will ? [`${k}: ${was} → ${will ?? t("nic", "nothing")}`] : [];
  });
  const needWires = busMoves.length > 0;
  const oldRefused = slots.filter((s) => res[s]?.refuse && !touched(s) && now.res[s]?.refuse);
  // expanders the server takes to none first (type+addr / swap, fw review #125)
  const xpDetour = Array.from({ length: XP_MAX }, (_, i) => i + 1).filter((k) =>
    (edits[`xp${k}_type`] !== undefined || edits[`xp${k}_addr`] !== undefined) && stored(`xp${k}_type`) !== "none");

  const apply = async () => {
    setBusy(true);
    sentConfirm.current = typed.trim();
    const before = Object.fromEntries(changes.map(([k]) => [k, stored(k)]));
    try {
      const r = await api.put<BatchResult>(`/api/devices/${id}/config`, {
        items: changes.map(([key, value]) => ({ key, value })),
        confirm: typed.trim(),
      });
      setResult(r);
      setUndo(r.failed ? r.applied.map((a) => ({ key: a.key, value: before[a.key] ?? "" })).filter((u) => u.value !== "") : []);
      setAsking(false);
      setTyped("");
      setWired(false);
      if (!r.failed) setEdits({});
      else {
        // keep what did not land, drop what did
        const left = { ...edits };
        for (const a of r.applied) delete left[a.key];
        setEdits(left);
      }
      onChanged();
    } catch (e) {
      const d = e instanceof ApiError ? (e.body as { detail?: unknown } | null)?.detail : null;
      showToast(e instanceof ApiError && e.status === 403
        ? t("Pro tuto budku zakázáno (CB_UI_DANGER_DEVICES)", "Not enabled for this board (CB_UI_DANGER_DEVICES)")
        : e instanceof ApiError && e.status === 422 && typeof d === "string" && d.startsWith("confirm")
          ? t("ID nesouhlasí — nic se neodeslalo", "The id does not match — nothing was sent")
          : `${t("Neodesláno", "Not sent")}: ${typeof d === "string" ? d : JSON.stringify(d ?? String(e))}`);
    } finally {
      setBusy(false);
    }
  };

  const traitsText = (s: string) => {
    if (s[0] === "x") return t("expandér", "expander");
    const tr = rules.traits(s);
    return [`GPIO${rules.gpio[Number(s.slice(1))]}`, tr & T_ADC ? "ADC" : "", tr & T_WAKE ? "RTC" : "",
            tr & T_SD ? "SD" : ""].filter(Boolean).join(" · ");
  };

  return (
    <div class="pins">
      {locked ? (
        <div class="banner" role="note">
          <b>{t("Editor pinů je pro tuto budku zamčený.", "The pin editor is locked for this board.")}</b>{" "}
          {t("Mapu níže vidíš, ale měnit ji jde jen u budek v proměnné ",
             "You can see the map below, but it can only be changed on boards listed in ")}
          <code>CB_UI_DANGER_DEVICES</code>
          {t(" na serveru manageru (docker-compose.prod.yml; výchozí je jen bench cb-ex01). ",
             " on the manager's server (docker-compose.prod.yml; the default is the bench cb-ex01 only). ")}
          {t("Důvod: špatná mapa odřízne budku od kamery, I²C nebo rádia a v terénu ji spraví jen OTA nebo ruka. ",
             "Why: a wrong map cuts a board off its camera, I²C or radio, and in the field only an OTA or a hand fixes it. ")}
          {t("Odemknout = přidat ", "To unlock: add ")}<code>{id}</code>
          {t(" do proměnné a nasadit stack znovu.", " to the variable and redeploy the stack.")}
        </div>
      ) : (
        <p class="hint">
          {t("Změny se nejdřív zkontrolují podle pravidel firmwaru, pošlou se najednou tlačítkem Použít a projeví se po restartu budky.",
             "Changes are checked against the firmware's rules first, sent together with Apply, and take effect after the board reboots.")}
          {" "}{rules.fromBoard
            ? t("Pravidla pochází z budky (meta/pins).", "The rules come from the board (meta/pins).")
            : t("Budka nepublikuje meta/pins (starší firmware) — platí vestavěná tabulka pravidel.",
                "The board does not publish meta/pins (older firmware) — the built-in rule table applies.")}
        </p>
      )}

      <h3>{t("Deska a expandéry", "Board and expanders")}</h3>
      <div class="pin-head">
        <label>{t("Deska", "Board")}{" "}
          <select disabled={locked} value={val("board")}
                  onChange={(e) => set("board", (e.target as HTMLSelectElement).value)}>
            {(cfg["board"]?.options ?? ["auto", "classic", "rev4", "rev4.4", "garden"]).map((o) => <option key={o}>{o}</option>)}
          </select>
        </label>
        <label>
          <input type="checkbox" disabled={locked} checked={ctx.sd_enabled}
                 onChange={(e) => setSd((e.target as HTMLInputElement).checked)} />{" "}
          {t("microSD zapnutá (blokuje d8–d10)", "microSD enabled (takes d8–d10)")}
        </label>
      </div>
      {edits["board"] !== undefined && (
        <p class="warn">{t("Změna desky přepíše mapu pinů jejím presetem — pošle se jako první.",
                           "Changing the board writes its preset over the pin map; it is sent first.")}</p>
      )}
      <div class="scroll-x">
        <table class="kv pin-xp">
          <thead><tr>
            <th>{t("Expandér", "Expander")}</th><th>{t("Typ", "Type")}</th><th>{t("Adresa", "Address")}</th>
            <th>~INT</th><th>{t("Živě", "Live")}</th>
          </tr></thead>
          <tbody>
            {Array.from({ length: XP_MAX }, (_, i) => i + 1).map((k) => {
              const x = ctx.xp[k];
              const lx = liveXp.get(k);
              return (
                <tr key={k}>
                  <td class="k">xp{k}</td>
                  <td>
                    <select disabled={locked} value={x.type} aria-label={`xp${k} ${t("typ", "type")}`}
                            onChange={(e) => setXpType(k, (e.target as HTMLSelectElement).value)}>
                      {XP_TYPES.map((o) => <option key={o}>{o}</option>)}
                    </select>
                  </td>
                  <td>
                    {x.type !== "none" && (
                      <input class="addr" disabled={locked} value={hex(x.addr)} aria-label={`xp${k} ${t("adresa", "address")}`}
                             onChange={(e) => {
                               const n = parseInt((e.target as HTMLInputElement).value, 16);
                               if (Number.isFinite(n)) set(`xp${k}_addr`, String(n));
                             }} />
                    )}
                    {xpErr[k] && <div class="err small">{xpErr[k]}</div>}
                  </td>
                  <td>
                    {x.type !== "none" && (
                      <input type="checkbox" disabled={locked} checked={x.irq} aria-label={`xp${k} ~INT`}
                             onChange={(e) => set(`xp${k}_irq`, onOff((e.target as HTMLInputElement).checked))} />
                    )}
                  </td>
                  <td>{lx ? <span class={`pill ${lx.st === "ok" ? "ok" : lx.st === "unused" ? "" : "err"}`}>
                    {lx.st} {hex(lx.addr)}</span> : <span class="muted">—</span>}
                    {lx && parkedSlots(k, lx.park).length > 0 && (
                      <div class="hint">{t("zaparkováno LOW: ", "parked LOW: ")}{parkedSlots(k, lx.park).join(" ")}</div>
                    )}</td>
                </tr>
              );
            })}
          </tbody>
        </table>
      </div>

      <h3>{t("Sloty", "Slots")}</h3>
      <FilterBar>
        <CheckFilter label={t("jen použité piny", "only used pins")} checked={usedOnly} onChange={setUsedOnly} />
        <ClearFilters active={usedOnly} onClear={() => setUsedOnly(false)} />
      </FilterBar>
      <div class="pin-grid" role="table" aria-label={t("Mapa pinů", "Pin map")}>
        <div class="pin-row pin-th" role="row">
          <span role="columnheader">{t("Slot", "Slot")}</span>
          <span role="columnheader">{t("Funkce", "Function")}</span>
          <span role="columnheader">{t("Inv", "Inv")}</span>
          <span role="columnheader">{t("Napájení", "Rail")}</span>
          <span role="columnheader">{t("Kontrola", "Check")}</span>
          <span role="columnheader">{t("Živě (od bootu)", "Live (since boot)")}</span>
        </div>
        {slots.map((s) => {
          const kf = `pin_${s}`;
          const r = res[s];
          const l = live.get(s);
          const changed = [kf, `${kf}_inv`, `${kf}_pwr`].some((k) => edits[k] !== undefined);
          const cur = val(kf);
          const mapped = fn[s] && fn[s].kind !== "none";
          if (!pinRowVisible(usedOnly, !!mapped, changed, !!r?.refuse)) return null;
          return (
            <div key={s} role="row" class={`pin-row${changed ? " changed" : ""}${r?.refuse ? " refused" : ""}`}>
              <span role="cell" class="pin-slot" title={traitsText(s)}><b>{s}</b> <span class="muted small">{traitsText(s)}</span></span>
              <span role="cell" class="pin-fn">
                <select disabled={locked} value={cur} aria-label={`${s} ${t("funkce", "function")}`}
                        onChange={(e) => set(kf, (e.target as HTMLSelectElement).value)}>
                  {!fnOptions(rules.kinds).includes(cur) && <option value={cur}>{cur}</option>}
                  {fnOptions(rules.kinds).map((o) => {
                    const why = checkSet(ctx, s, parseFn(o, rules.kinds)!).refuse;
                    return <option key={o} value={o} disabled={!!why && o !== cur} title={why ?? undefined}>{o}</option>;
                  })}
                </select>
              </span>
              <span role="cell" class="pin-inv">
                <label><input type="checkbox" disabled={locked} checked={ctx.inv[s]} aria-label={`${s} inv`}
                       onChange={(e) => set(`${kf}_inv`, onOff((e.target as HTMLInputElement).checked))} />
                <span class="pin-lbl" aria-hidden="true"> inv</span></label>
              </span>
              <span role="cell" class="pin-rail">
                <span class="pin-lbl" aria-hidden="true">{t("nap.", "rail")} </span>
                <select disabled={locked || !mapped} value={String(pwr[s])} aria-label={`${s} ${t("napájení", "rail")}`}
                        onChange={(e) => set(`${kf}_pwr`, (e.target as HTMLSelectElement).value)}>
                  <option value="0">—</option>
                  {Array.from({ length: 8 }, (_, i) => <option key={i} value={String(i + 1)}>power.{i + 1}</option>)}
                </select>
              </span>
              <span role="cell" class="pin-check">
                {(r?.refuse || (r && warnList(r.warn).length > 0)) && (
                  <span class="pin-msgs">
                    {r?.refuse && <span class="err pin-msg">✗ {r.refuse}</span>}
                    {r && !r.refuse && warnList(r.warn).map((w) => <span key={w} class="warn pin-msg">⚠ {w}</span>)}
                  </span>
                )}
                {mapped && r && !r.refuse && !r.warn && <span class="ok pin-ok" title={t("v pořádku", "ok")}>✓</span>}
              </span>
              <span role="cell" class={`pin-live${l && l.ok && !l.w && l.fn === cur && stored(kf) === l.fn ? " pin-same" : ""}`}>
                {l ? (
                  <>
                    <span class={`pill ${l.ok ? "ok" : "err"}`}>{l.fn}{l.inv ? " inv" : ""}{l.pwr ? ` power.${l.pwr}` : ""}</span>
                    {!l.ok && <span class="err small"> {t("nepoužitý", "unused")}</span>}
                    {warnList(liveOnlyWarn(r && !r.refuse ? r.warn : 0, l.w)).map((w) => <span key={w} class="warn small pin-lwarn">⚠ {w}</span>)}
                  </>
                ) : <span class="muted">{mapped ? t("po restartu", "after reboot") : "—"}</span>}
                {l && stored(kf) !== l.fn && <span class="hint"> → {stored(kf)} {t("po restartu", "after reboot")}</span>}
              </span>
            </div>
          );
        })}
      </div>
      {!!dev.pins?.w && <p class="warn">⚠ {warnList(dev.pins.w).join(", ")}</p>}
      {!dev.pins && <p class="hint">{t("Budka zatím neposlala state/pins — živý sloupec je prázdný.",
                                       "The board has not sent state/pins yet, so the live column is empty.")}</p>}

      {!locked && (
        <div class="pin-apply" aria-live="polite">
          {changes.length ? (
            <>
              <p><b>{t(`Změny (${changes.length}), v pořadí odeslání:`, `Changes (${changes.length}), in the order they are sent:`)}</b></p>
              <ol class="pin-changes">
                {changes.map(([k, v]) => <li key={k}><code>{k}</code> {stored(k)} → <b>{v}</b></li>)}
              </ol>
              {xpDetour.length > 0 && (
                <p class="hint">
                  {xpDetour.map((k) => `xp${k}`).join(", ")}
                  {t(": budka kontroluje typ proti uložené adrese a naopak, takže manager expandér nejdřív vypne (none), pak pošle adresu a nakonec typ.",
                     ": the board checks the type against the stored address and vice versa, so the manager turns the expander off (none) first, then sends the address, then the type.")}
                </p>
              )}
              {oldRefused.length > 0 && (
                <p class="hint">
                  {t("Budka už teď odmítá (neblokuje odeslání): ", "Already refused by the board today (does not block Apply): ")}
                  {oldRefused.map((s) => `${s} (${res[s].refuse})`).join(", ")}
                </p>
              )}
              {lockStale && (
                <p class="hint">
                  {t(`Starý zámek lavice od ${dev.lock?.who ?? "?"}, ignoruji.`, `Stale bench lock from ${dev.lock?.who ?? "?"}, ignored.`)}
                </p>
              )}
              {benchLock && (
                <div class="banner err" role="alert">
                  <b>{t("Budku právě drží zámek lavice:", "The board is locked by the bench:")}</b>{" "}
                  {benchLock.who ?? "?"}{benchLock.since ? ` (${benchLock.since})` : ""}.{" "}
                  {t("Běží test nebo flash; zápis pinů teď spadne doprostřed. Počkej, až skončí.",
                     "A test run or a flash is using it; a pin write now would land in the middle of it. Wait until it finishes.")}
                </div>
              )}
              {needWires && (
                <div class="banner err" role="alert">
                  <b>{t("Přesouvá nebo ruší sběrnici, kterou budka teď používá:", "This moves or removes a bus the board uses today:")}</b>
                  <ul>{busMoves.map((m) => <li key={m}><code>{m}</code></li>)}</ul>
                  {t("Mapa není zapojení. Zařízení na sběrnici (OLED, senzory) po restartu zmizí, pokud vodiče nepřepojíš na nové piny.",
                     "The map is not the wiring. Everything on that bus (OLED, sensors) is gone after the reboot unless the wires are on the new pins.")}
                  <label><input type="checkbox" checked={wired} onChange={(e) => setWired((e.target as HTMLInputElement).checked)} />
                    {" "}{t("Přepojil jsem vodiče", "I moved the wires")}</label>
                </div>
              )}
              {blockers.length > 0 && (
                <div class="banner err" role="alert">
                  {t("Budka by tohle odmítla — oprav to před odesláním:", "The board would refuse this; fix it before sending:")}
                  <ul>{blockers.map((b) => <li key={b}>{b}</li>)}</ul>
                </div>
              )}
              {asking ? (
                <span class="confirm danger" role="group"
                      onKeyDown={(e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); setAsking(false); } }}>
                  <span class="confirm-q">
                    {t(`Poslat ${changes.length} změn do ${id}? Špatná mapa umí budku odříznout od HW. Pro potvrzení napiš ID budky:`,
                       `Send ${changes.length} changes to ${id}? A wrong map can cut the board off its hardware. Type the board id to confirm:`)}
                  </span>
                  <input autoFocus value={typed} placeholder={id} aria-label={t("ID budky", "Board id")}
                         onInput={(e) => setTyped((e.target as HTMLInputElement).value)}
                         onKeyDown={(e: KeyboardEvent) => { if (e.key === "Enter" && typed.trim() === id) void apply(); }} />
                  <button class="danger" disabled={busy || typed.trim() !== id} onClick={() => void apply()}>
                    {busy ? t("Posílám…", "Sending…") : t("Použít", "Apply")}
                  </button>
                  <button onClick={() => setAsking(false)}>{t("Zrušit", "Cancel")}</button>
                </span>
              ) : (
                <div class="actions">
                  <button class="danger" disabled={blockers.length > 0 || (needWires && !wired) || !!benchLock} onClick={() => { setResult(null); setAsking(true); }}>
                    {t("Použít…", "Apply…")}
                  </button>
                  <button onClick={() => setEdits({})}>{t("Zahodit změny", "Discard changes")}</button>
                </div>
              )}
            </>
          ) : !result && <p class="muted">{t("Žádné neuložené změny.", "No unsaved changes.")}</p>}

          {result && (
            <div class={`banner${result.failed ? " err" : ""}`} role="status">
              {result.applied.length > 0 && (
                <p>✓ {t("Budka potvrdila", "The board confirmed")}: {result.applied.map((a) =>
                  <code key={a.key}>{a.key}={a.value}{a.clamped ? "*" : ""} </code>)}</p>
              )}
              {result.failed && (
                <p>✗ <code>{result.failed.key}={result.failed.value}</code>{" "}
                  {result.failed.error === "no_echo"
                    ? t("— žádné potvrzení ani po 18 s: budka hodnotu odmítla, nebo je zaneprázdněná (třeba běží test na lavici). Zbytek se neposlal. Zkontroluj uloženou hodnotu, než to pošleš znovu.",
                        "— no confirmation even after 18 s: the board refused it, or it is busy (a test run on the bench, say). The rest was not sent. Check the stored value before sending again.")
                    : t("— manager nemá spojení s MQTT; zbytek se neposlal.", "— the manager has no MQTT connection; the rest was not sent.")}
                  {result.not_sent.length > 0 && <> ({t("neodesláno", "not sent")}: {result.not_sent.join(", ")})</>}
                </p>
              )}
              {result.failed && undo.length > 0 && (
                <p>
                  {t("Část změn už je v budce uložená; mapa je teď napůl. Restart nenabízím. ",
                     "Some changes are already stored on the board, so the map is half-changed. No reboot is offered. ")}
                  <ConfirmButton question={t("Vrátit už uložené změny?", "Put the stored changes back?")} yes={t("Vrátit", "Revert")}
                                 onYes={async () => {
                                   try {
                                     const r = await api.put<BatchResult>(`/api/devices/${id}/config`,
                                       { items: undo, confirm: sentConfirm.current });
                                     if (!r.failed) { setUndo([]); setResult(null); showToast(t("Vráceno", "Reverted")); }
                                     else showToast(t(`Vrácení selhalo na ${r.failed.key}`, `Revert failed at ${r.failed.key}`));
                                     onChanged();
                                   } catch {
                                     showToast(t("Vrácení se nepodařilo odeslat", "Could not send the revert"));
                                   }
                                 }}>
                    ↩ {t("Vrátit změny", "Revert")}
                  </ConfirmButton>
                </p>
              )}
              {!result.failed && result.applied.length > 0 && (
                <p>
                  {t("Piny se přemapují až po restartu. ", "The pins are re-bound only after a reboot. ")}
                  <ConfirmButton question={t(`Restartovat ${id}?`, `Reboot ${id}?`)} yes={t("Restartovat", "Reboot")}
                                 onYes={async () => {
                                   try {
                                     await api.post(`/api/devices/${id}/command/reboot`);
                                     showToast(t("Restart odeslán", "Reboot sent"));
                                     setResult(null);
                                   } catch {
                                     showToast(t("Restart se nepodařilo odeslat", "Could not send the reboot"));
                                   }
                                 }}>
                    ♻️ {t("Restartovat teď", "Reboot now")}
                  </ConfirmButton>
                </p>
              )}
            </div>
          )}
        </div>
      )}
    </div>
  );
}
