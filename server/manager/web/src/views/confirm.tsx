import type { ComponentChildren } from "preact";
import { useEffect, useRef, useState } from "preact/hooks";
import { t } from "../i18n";

/** A button that asks before it acts — in place, not with the browser's
 *  confirm() popup (#108 P5). The question replaces the button; focus goes to
 *  the "yes" button, Esc or Cancel puts the button back and focus on it. */
export function ConfirmButton({ question, yes, onYes, class: cls, danger = true, children }: {
  question: ComponentChildren;
  yes: ComponentChildren;
  onYes: () => unknown;
  class?: string;
  danger?: boolean;
  children: ComponentChildren;
}) {
  const [asking, setAsking] = useState(false);
  const yesRef = useRef<HTMLButtonElement>(null);
  const triggerRef = useRef<HTMLButtonElement>(null);
  const wasAsking = useRef(false);
  useEffect(() => {
    if (asking) yesRef.current?.focus();
    else if (wasAsking.current) triggerRef.current?.focus();
    wasAsking.current = asking;
  }, [asking]);

  if (!asking)
    return <button ref={triggerRef} class={cls} onClick={() => setAsking(true)}>{children}</button>;
  return (
    <span class={`confirm${danger ? " danger" : ""}`} role="group"
          onKeyDown={(e: KeyboardEvent) => {
            // Esc answers this question only (a lightbox around it stays open)
            if (e.key === "Escape") { e.stopPropagation(); e.preventDefault(); setAsking(false); }
          }}>
      <span class="confirm-q">{question}</span>
      <button ref={yesRef} class={danger ? "danger" : ""}
              onClick={() => { setAsking(false); void onYes(); }}>{yes}</button>
      <button onClick={() => setAsking(false)}>{t("Zrušit", "Cancel")}</button>
    </span>
  );
}
