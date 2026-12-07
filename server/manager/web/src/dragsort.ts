// Drag and drop for the board grid (#199): mouse, pen and touch (a long press
// starts the drag so a swipe still scrolls). Cards are `.dev-card[data-id]`.
// The keyboard fallback (Alt+arrows) lives in the grid, which owns the order.

const CARD = ".dev-card[data-id]";
const IGNORE = ".locallinks, button, select, input, textarea";
const LONG_PRESS_MS = 400;
const MOUSE_SLOP = 6;
const TOUCH_SLOP = 10; // moving further than this before the press matures = a scroll
const EDGE = 70; // px from the viewport edge where the page starts to scroll

export function enableDragSort(grid: HTMLElement, onDrop: (id: string, targetId: string) => void): () => void {
  let id = "";
  let card: HTMLElement | null = null;
  let target: HTMLElement | null = null;
  let sx = 0, sy = 0, sScroll = 0, lx = 0, ly = 0;
  let type = "";
  let timer = 0;
  let raf = 0;
  let dragging = false;

  const hold = (e: TouchEvent) => { if (dragging && e.cancelable) e.preventDefault(); };
  const swallowClick = (e: Event) => { e.stopPropagation(); e.preventDefault(); };

  const place = () => {
    if (!card) return;
    card.style.setProperty("--dx", `${lx - sx}px`);
    card.style.setProperty("--dy", `${ly - sy + (window.scrollY - sScroll)}px`);
    const under = document.elementFromPoint(lx, ly)?.closest<HTMLElement>(CARD) ?? null;
    const next = under && under !== card ? under : null;
    if (next !== target) {
      target?.classList.remove("drop-target");
      next?.classList.add("drop-target");
      target = next;
    }
  };

  const autoscroll = () => {
    if (!dragging) return;
    const h = window.innerHeight;
    const v = ly < EDGE ? -(EDGE - ly) / 4 : ly > h - EDGE ? (ly - (h - EDGE)) / 4 : 0;
    if (v) { window.scrollBy(0, v); place(); }
    raf = requestAnimationFrame(autoscroll);
  };

  const begin = () => {
    if (!card) return;
    dragging = true;
    card.classList.add("dragging");
    navigator.vibrate?.(15);
    raf = requestAnimationFrame(autoscroll);
    place();
  };

  const finish = (drop: boolean) => {
    clearTimeout(timer);
    cancelAnimationFrame(raf);
    window.removeEventListener("pointermove", move);
    window.removeEventListener("pointerup", up);
    window.removeEventListener("pointercancel", cancel);
    window.removeEventListener("keydown", key, true);
    const was = dragging;
    if (card) {
      card.classList.remove("dragging");
      card.style.removeProperty("--dx");
      card.style.removeProperty("--dy");
    }
    target?.classList.remove("drop-target");
    if (was && drop && target) onDrop(id, target.dataset.id as string);
    if (was) { // the pointerup that ends a drag must not open the card
      window.addEventListener("click", swallowClick, true);
      setTimeout(() => window.removeEventListener("click", swallowClick, true), 0);
    }
    card = target = null;
    dragging = false;
  };

  const move = (e: PointerEvent) => {
    lx = e.clientX; ly = e.clientY;
    if (dragging) { place(); return; }
    const far = Math.hypot(lx - sx, ly - sy);
    if (type === "touch") { if (far > TOUCH_SLOP) finish(false); } // a scroll, not a drag
    else if (far > MOUSE_SLOP) begin();
  };
  const up = () => finish(true);
  const cancel = () => finish(false);
  const key = (e: KeyboardEvent) => { if (e.key === "Escape") { e.stopPropagation(); finish(false); } };

  const down = (e: PointerEvent) => {
    if (e.button !== 0 || dragging) return;
    const t = e.target as HTMLElement;
    if (t.closest(IGNORE)) return;
    const c = t.closest<HTMLElement>(CARD);
    if (!c) return;
    card = c; id = c.dataset.id as string;
    sx = lx = e.clientX; sy = ly = e.clientY; sScroll = window.scrollY;
    type = e.pointerType;
    window.addEventListener("pointermove", move);
    window.addEventListener("pointerup", up);
    window.addEventListener("pointercancel", cancel);
    window.addEventListener("keydown", key, true);
    if (type === "touch") {
      timer = window.setTimeout(begin, LONG_PRESS_MS);
    }
  };

  const menu = (e: Event) => { if (dragging || timer) e.preventDefault(); }; // no long-press context menu
  // A real desktop browser starts a NATIVE drag of the card's <img>/<a> after a
  // few px of mouse movement and then fires pointercancel, which would end ours
  // (headless synthetic input never does this). Veto it.
  const native = (e: Event) => e.preventDefault();
  // Permanent, non-passive: a touch handler must exist when the finger lands for
  // the browser to let us cancel the scroll once the long press matures (adding
  // it later makes the browser take over and send pointercancel).
  grid.addEventListener("touchmove", hold, { passive: false });
  grid.addEventListener("dragstart", native);
  grid.addEventListener("pointerdown", down);
  grid.addEventListener("contextmenu", menu);
  return () => {
    finish(false);
    grid.removeEventListener("touchmove", hold);
    grid.removeEventListener("dragstart", native);
    grid.removeEventListener("pointerdown", down);
    grid.removeEventListener("contextmenu", menu);
  };
}
