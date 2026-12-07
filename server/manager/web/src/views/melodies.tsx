import { useEffect, useState } from "preact/hooks";
import { api, ApiError } from "../api";
import { t } from "../i18n";
import { showToast } from "../store";
import { ConfirmButton } from "./confirm";
import { NOTES_RE, bankMatches, noteCount, normalize, saveProblem, type Melody } from "../melodies";

type Send = (name: string, confirmMsg?: string, payload?: string) => void;

const errText = (e: unknown): string => {
  const d = e instanceof ApiError ? (e.body as { detail?: unknown } | null)?.detail : null;
  return typeof d === "string" ? d : String(e);
};

/** The notes field with the melody bank under it (#215): focus the field and the
 *  stored melodies unfold; a click fills it. Save the current field under a name,
 *  rename or delete bank entries, or paste an RTTTL ringtone to convert. */
export function Notes({ send }: { send: Send }) {
  const [notes, setNotes] = useState("");
  const [bank, setBank] = useState<Melody[] | null>(null);
  const [open, setOpen] = useState(false);
  const [name, setName] = useState("");
  const [editing, setEditing] = useState<{ id: number; name: string } | null>(null);
  const [rtttl, setRtttl] = useState("");
  const [note, setNote] = useState("");
  const ok = NOTES_RE.test(notes);

  const load = () => api.get<Melody[]>("/api/melodies").then(setBank).catch((e) => setNote(errText(e)));
  useEffect(() => { if (open && bank === null) void load(); }, [open]);

  const problem = saveProblem(name, notes, bank ?? []);
  const save = async () => {
    try {
      await api.post("/api/melodies", { name: name.trim(), notes: normalize(notes) });
      setName(""); setNote(t("uloženo do banky", "saved to the bank")); await load();
    } catch (e) { setNote(errText(e)); }
  };
  const rename = async () => {
    if (!editing) return;
    try { await api.put(`/api/melodies/${editing.id}`, { name: editing.name.trim() }); setEditing(null); await load(); }
    catch (e) { setNote(errText(e)); }
  };
  const remove = async (m: Melody) => {
    try { await api.del(`/api/melodies/${m.id}`); await load(); showToast(t("smazáno", "deleted")); }
    catch (e) { setNote(errText(e)); }
  };
  const convert = async () => {
    try {
      const r = await api.post<{ name: string; notes: string; count: number; cut: boolean }>(
        "/api/melodies/rtttl", { text: rtttl });
      setNotes(r.notes); setName(r.name); setOpen(true);
      setNote(r.cut ? t(`převedeno, zkráceno na ${r.count} not (víc deska nepřijme)`,
                        `converted, cut to ${r.count} notes (the board takes no more)`)
                    : t(`převedeno: ${r.count} not`, `converted: ${r.count} notes`));
    } catch (e) { setNote(errText(e)); }
  };

  return (
    <div class="notes">
      <form class="inline" onSubmit={(e: Event) => e.preventDefault()}>
        <input placeholder={t("vlastní tóny Hz:ms,…  např. 440:200,0:100,660:300",
                              "own notes Hz:ms,…  e.g. 440:200,0:100,660:300")}
               value={notes} size={36} aria-expanded={open} aria-controls="melody-bank"
               onFocus={() => setOpen(true)} onClick={() => setOpen(true)}
               onInput={(e: Event) => setNotes((e.target as HTMLInputElement).value)} />
        <button disabled={!ok} onClick={() => send("melody", normalize(notes))}>▶ {t("jednou", "once")}</button>
        <button disabled={!ok} onClick={() => send("sfx", normalize(notes))}>{t("plynule", "legato")}</button>
        <button disabled={!ok} onClick={() => send("alarm", normalize(notes))}>{t("dokola", "loop")}</button>
      </form>
      {open && (
        <div class="melody-bank" id="melody-bank">
          <div class="bank-head">
            <strong>{t("Banka melodií", "Melody bank")}</strong>
            <button class="link" onClick={() => setOpen(false)}>{t("skrýt", "hide")}</button>
          </div>
          {bank === null ? <p class="hint">…</p> : bank.length === 0 ? (
            <p class="hint">{t("Banka je prázdná.", "The bank is empty.")}</p>
          ) : (
            <ul class="bank-list">
              {bankMatches(bank, "").map((m) => (
                <li key={m.id}>
                  {editing?.id === m.id ? (
                    <form class="inline" onSubmit={(e: Event) => { e.preventDefault(); void rename(); }}>
                      <input value={editing.name} maxLength={40} aria-label={t("nový název", "new name")}
                             onInput={(e: Event) => setEditing({ id: m.id, name: (e.target as HTMLInputElement).value })} />
                      <button type="submit" disabled={!editing.name.trim()}>✓</button>
                      <button type="button" onClick={() => setEditing(null)}>{t("Zrušit", "Cancel")}</button>
                    </form>
                  ) : (
                    <>
                      <button class="bank-use" onClick={() => { setNotes(m.notes); setName(m.name); }}
                              title={m.notes}>
                        {m.name} <span class="hint">· {noteCount(m.notes)} {t("not", "notes")}</span>
                      </button>
                      <button class="icon" aria-label={t("Přejmenovat", "Rename")} title={t("Přejmenovat", "Rename")}
                              onClick={() => setEditing({ id: m.id, name: m.name })}>✎</button>
                      <ConfirmButton class="icon" question={t(`Smazat „${m.name}“?`, `Delete “${m.name}”?`)}
                                     yes={t("Smazat", "Delete")} onYes={() => remove(m)}>✕</ConfirmButton>
                    </>
                  )}
                </li>
              ))}
            </ul>
          )}
          <form class="inline" onSubmit={(e: Event) => { e.preventDefault(); if (!problem) void save(); }}>
            <input value={name} maxLength={40} size={20} placeholder={t("název pro uložení", "name to save as")}
                   onInput={(e: Event) => setName((e.target as HTMLInputElement).value)} />
            <button type="submit" disabled={problem !== null}
                    title={problem === "dup" ? t("tento název už v bance je", "that name is already in the bank") : undefined}>
              💾 {t("Uložit do banky", "Save to bank")}
            </button>
          </form>
          <details class="rtttl">
            <summary>{t("Vložit RTTTL", "Paste RTTTL")}</summary>
            <textarea rows={3} value={rtttl} spellcheck={false}
                      placeholder="name:d=4,o=5,b=120:8e6,8d6,f#,g#,…"
                      onInput={(e: Event) => setRtttl((e.target as HTMLTextAreaElement).value)} />
            <button disabled={!rtttl.trim()} onClick={() => void convert()}>
              {t("Převést na Hz:ms", "Convert to Hz:ms")}
            </button>
          </details>
          {note && <p class="hint" role="status">{note}</p>}
        </div>
      )}
    </div>
  );
}
