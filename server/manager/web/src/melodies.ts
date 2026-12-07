// The melody bank's pure bits (#215). Notes are "Hz:ms,…" as the board's
// melody_parse() reads them: ≤ 40 notes.
export interface Melody { id: number; name: string; notes: string }

export const NOTES_RE = /^\s*\d{1,5}:\d{1,4}(\s*,\s*\d{1,5}:\d{1,4}){0,39}\s*$/;

export const normalize = (notes: string): string => notes.replace(/\s/g, "");
export const noteCount = (notes: string): number => (normalize(notes) ? normalize(notes).split(",").length : 0);

/** Why the current field can't be saved under `name`, or null when it can. */
export function saveProblem(name: string, notes: string, bank: Melody[]): "name" | "notes" | "dup" | null {
  const n = name.trim();
  if (!n || n.length > 40) return "name";
  if (!NOTES_RE.test(notes)) return "notes";
  if (bank.some((m) => m.name.toLowerCase() === n.toLowerCase())) return "dup";
  return null;
}

/** The bank filtered by what is typed in the field's name-ish prefix: shown all when empty. */
export const bankMatches = (bank: Melody[], q: string): Melody[] => {
  const s = q.trim().toLowerCase();
  return s ? bank.filter((m) => m.name.toLowerCase().includes(s)) : bank;
};
