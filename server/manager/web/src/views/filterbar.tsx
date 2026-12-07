import type { ComponentChildren } from "preact";
import { t } from "../i18n";

/** The one filter bar (#199): config, gallery and pins all filter the same way —
 *  a search/select row of controls, on/off filters as checkboxes, and one
 *  "clear filters" text button shown only while something is filtered. */
export function FilterBar({ children }: { children: ComponentChildren }) {
  return <div class="filters" role="search">{children}</div>;
}

export function CheckFilter({ label, checked, onChange, title }:
  { label: string; checked: boolean; onChange: (v: boolean) => void; title?: string }) {
  return (
    <label title={title}>
      <input type="checkbox" checked={checked}
             onChange={(e: Event) => onChange((e.target as HTMLInputElement).checked)} />
      {" "}{label}
    </label>
  );
}

export function ClearFilters({ active, onClear }: { active: boolean; onClear: () => void }) {
  return active ? <button class="link" onClick={onClear}>{t("zrušit filtry", "clear filters")}</button> : null;
}
