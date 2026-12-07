// UI language: English by default (like the board's own web UI), Czech on
// request. The choice lives in this browser only (prefs.ts).
import { signal } from "@preact/signals";
import { PREF, readPref, writePref } from "./prefs";

export type Lang = "en" | "cs";

function initial(): Lang {
  // ?lang=cs|en from a board's link (#74) wins and is remembered; the query is
  // dropped from the address bar, the hash route stays
  const q = new URLSearchParams(location.search).get("lang");
  if (q === "cs" || q === "en") {
    writePref(PREF.lang, q);
    history.replaceState(null, "", location.pathname + location.hash);
    return q;
  }
  return readPref<Lang>(PREF.lang, ["en", "cs"], "en");
}

export const lang = signal<Lang>(initial());
document.documentElement.lang = lang.value;

export function setLang(l: Lang) {
  lang.value = l;
  document.documentElement.lang = l;
  writePref(PREF.lang, l);
}

/** Inline translation pair, Czech first: t("Uložit", "Save"). Reading the
 *  signal during render re-renders the component when the language flips. */
export function t(cs: string, en: string): string {
  return lang.value === "cs" ? cs : en;
}

/** Locale for sorting / number formatting. */
export function locale(): string {
  return lang.value === "cs" ? "cs" : "en";
}
