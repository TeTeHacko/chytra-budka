import { signal } from "@preact/signals";
import { api, setUnauthorizedHandler } from "./api";
import { PREF, readPref, writePref } from "./prefs";
import { type SortMode, SORT_MODES } from "./order";
import type { DeviceSummary } from "./types";

export const devices = signal<DeviceSummary[]>([]);
export const wsState = signal<"connecting" | "open" | "closed">("connecting");
export const toast = signal<string | null>(null);

// How the grid is sorted (#197/#199): a per-browser preference, set from the
// account menu. "custom" = the server-side drag-and-drop order.
export const sortMode = signal<SortMode>(readPref<SortMode>(PREF.sort, SORT_MODES, "custom"));
export function setSortMode(m: SortMode) {
  sortMode.value = m;
  writePref(PREF.sort, m);
}

export interface AuthState {
  mode: "password" | "oidc" | "off";
  logged_in: boolean;
  user: string | null;
  tokens?: boolean; // API tokens are switched on (CB_API_TOKENS, #141)
}
// null = still checking
export const auth = signal<AuthState | null>(null);

export async function refreshAuth(): Promise<AuthState> {
  const st = await api.get<AuthState>("/api/auth/state");
  auth.value = st;
  if (st.mode !== "off" && !st.logged_in) disconnectWs();
  return st;
}

setUnauthorizedHandler(() => {
  refreshAuth().catch(() => undefined);
});

let toastTimer: number | undefined;
export function showToast(msg: string) {
  toast.value = msg;
  clearTimeout(toastTimer);
  toastTimer = window.setTimeout(() => (toast.value = null), 4000);
}

export async function refreshDevices() {
  devices.value = await api.get<DeviceSummary[]>("/api/devices");
}

// photo bumps let <img> tags cache-bust on new frames
export const photoBump = signal<Record<string, number>>({});

let refreshQueued = false;
function queueRefresh() {
  // WS patches carry deltas; simplest correct MVP is a debounced re-fetch.
  if (refreshQueued) return;
  refreshQueued = true;
  setTimeout(async () => {
    refreshQueued = false;
    try {
      await refreshDevices();
    } catch {
      /* transient */
    }
  }, 300);
}

// One socket per tab: a re-login used to open a second one next to the old
// (still connected, or still in its reconnect loop) — every event twice.
let socket: WebSocket | null = null;
let reconnectTimer: number | undefined;

export function disconnectWs() {
  clearTimeout(reconnectTimer);
  const ws = socket;
  socket = null;
  ws?.close();
  wsState.value = "closed";
}

export function connectWs() {
  disconnectWs();
  const proto = location.protocol === "https:" ? "wss" : "ws";
  const ws = new WebSocket(`${proto}://${location.host}/api/ws`);
  socket = ws;
  wsState.value = "connecting";
  ws.onopen = () => (wsState.value = "open");
  ws.onmessage = (ev) => {
    try {
      const msg = JSON.parse(ev.data);
      if (msg.t === "device" || msg.t === "hello") queueRefresh();
      if (msg.t === "photo") {
        photoBump.value = { ...photoBump.value, [msg.id]: Date.now() };
        queueRefresh();
      }
    } catch {
      /* ignore */
    }
  };
  ws.onclose = (ev) => {
    if (socket !== ws) return; // replaced or closed on purpose
    socket = null;
    wsState.value = "closed";
    // 4401 = the server refused the session: back to the login screen, not a
    // reconnect every 2 s forever.
    if (ev.code === 4401) refreshAuth().catch(() => undefined);
    else reconnectTimer = window.setTimeout(connectWs, 2000);
  };
}

/** Name of the device page being shown, for the header breadcrumb and document.title (#138). */
export const deviceCrumb = signal<{ id: string; name: string } | null>(null);
