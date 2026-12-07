import { signal } from "@preact/signals";

/** Installable manager (#118): register the service worker (public/sw.js)
 *  and notice a newer deploy, so an app window left open for days offers a
 *  reload instead of running an old UI against a new API. */
export const newVersion = signal(false);

function ownBundle(): string | null {
  return document.querySelector<HTMLScriptElement>('script[type="module"][src*="/assets/"]')
    ?.getAttribute("src") ?? null;
}

async function check(): Promise<void> {
  const mine = ownBundle();
  if (!mine || newVersion.value) return;
  try {
    const html = await (await fetch("/", { cache: "no-store" })).text();
    const live = html.match(/\/assets\/index-[^"']+\.js/)?.[0];
    if (live && live !== mine) newVersion.value = true;
  } catch {
    /* offline: nothing to compare */
  }
}

export function startPwa(): void {
  if (!import.meta.env.PROD) return;
  if ("serviceWorker" in navigator)
    navigator.serviceWorker.register("/sw.js", { updateViaCache: "none" }).catch(() => undefined);
  document.addEventListener("visibilitychange", () => {
    if (document.visibilityState === "visible") void check();
  });
  setInterval(() => void check(), 10 * 60 * 1000);
}
