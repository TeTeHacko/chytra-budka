// A tab left on Live keeps the board pushing video (and holds its photos back,
// #201). Stop live when the tab has been hidden for `ms`; returns a disposer.
export interface VisDoc {
  hidden: boolean;
  addEventListener(t: "visibilitychange", f: () => void): void;
  removeEventListener(t: "visibilitychange", f: () => void): void;
}
export function stopLiveWhenHidden(doc: VisDoc, stop: () => void, ms = 30_000): () => void {
  let timer: ReturnType<typeof setTimeout> | undefined;
  const on = () => {
    clearTimeout(timer);
    timer = doc.hidden ? setTimeout(stop, ms) : undefined;
  };
  doc.addEventListener("visibilitychange", on);
  on();
  return () => { clearTimeout(timer); doc.removeEventListener("visibilitychange", on); };
}
