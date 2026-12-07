// Per-browser preferences (#199): the one place that touches localStorage.
// Every access is guarded — private windows and blocked storage must never
// break the page, a preference is only a convenience. Keys keep their old
// names so nobody loses a saved choice.
export const PREF = { lang: "lang", sort: "cb.sort", tab: "cb.tab" } as const;

type Store = Pick<Storage, "getItem" | "setItem">;
const real = (): Store | null => {
  try { return localStorage; } catch { return null; }
};

/** The stored value if it is one of `allowed`, else `fallback`. */
export function readPref<T extends string>(key: string, allowed: readonly T[], fallback: T, store: Store | null = real()): T {
  try {
    const v = store?.getItem(key) as T | null | undefined;
    if (v && allowed.includes(v)) return v;
  } catch { /* blocked */ }
  return fallback;
}

export function writePref(key: string, value: string, store: Store | null = real()): void {
  try { store?.setItem(key, value); } catch { /* not persisted — fine */ }
}
