import { test } from "node:test";
import assert from "node:assert/strict";
import { enableDragSort } from "../src/dragsort.ts";

// Minimal DOM stand-ins: enableDragSort only needs window listeners, a grid
// that dispatches events, cards with closest()/classList/style/dataset.
function setup() {
  const win = new EventTarget() as any;
  win.scrollY = 0; win.innerHeight = 800; win.scrollBy = () => {};
  const mk = (id: string) => {
    const classes = new Set<string>();
    const el: any = {
      dataset: { id }, style: { setProperty() {}, removeProperty() {} },
      classList: { add: (c: string) => classes.add(c), remove: (c: string) => classes.delete(c), has: (c: string) => classes.has(c) },
      closest: (sel: string) => (sel.startsWith(".dev-card") ? el : null),
    };
    return el;
  };
  const a = mk("a"), b = mk("b");
  // the <img> inside card a: closest(".dev-card[data-id]") reaches a
  const img: any = { closest: (sel: string) => (sel.startsWith(".dev-card") ? a : null) };
  let under: any = b;
  const g: any = globalThis;
  g.window = win;
  g.document = { elementFromPoint: () => ({ closest: () => under }) };
  g.requestAnimationFrame = () => 0; g.cancelAnimationFrame = () => {};
  const grid = new EventTarget() as any;
  const drops: string[][] = [];
  const off = enableDragSort(grid, (id, t) => drops.push([id, t]));
  const ptr = (type: string, x: number, y: number, target?: any) => {
    const e: any = new Event(type, { cancelable: true });
    Object.assign(e, { clientX: x, clientY: y, button: 0, pointerType: "mouse" });
    if (target) Object.defineProperty(e, "target", { value: target });
    return e;
  };
  return { win, grid, img, a, drops, off, ptr, setUnder: (u: any) => (under = u) };
}

test("mouse: pointerdown on an <img> inside the card → move → up drops on the target", () => {
  const s = setup();
  s.grid.dispatchEvent(s.ptr("pointerdown", 10, 10, s.img));
  s.win.dispatchEvent(s.ptr("pointermove", 40, 40));
  assert.ok(s.a.classList.has("dragging"));
  s.win.dispatchEvent(s.ptr("pointerup", 40, 40));
  assert.deepEqual(s.drops, [["a", "b"]]);
  s.off();
});

test("the browser's native image/link drag is vetoed (it would send pointercancel on a real desktop)", () => {
  const s = setup();
  const e = new Event("dragstart", { cancelable: true });
  s.grid.dispatchEvent(e);
  assert.equal(e.defaultPrevented, true);
  s.off();
});

test("a native pointercancel (what an un-vetoed drag causes) would abort — so it must not be reachable", () => {
  const s = setup();
  s.grid.dispatchEvent(s.ptr("pointerdown", 10, 10, s.img));
  s.win.dispatchEvent(s.ptr("pointermove", 40, 40));
  s.win.dispatchEvent(s.ptr("pointercancel", 40, 40));
  assert.deepEqual(s.drops, []); // documents why dragstart must be prevented
  s.off();
});
