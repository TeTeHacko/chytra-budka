export class ApiError extends Error {
  constructor(public status: number, public body: unknown) {
    super(`HTTP ${status}`);
  }
}

// Set by the store: a 401 means the session expired (or was never there) —
// re-check the auth state so the app falls back to the login screen instead
// of spinning on "Loading…".
let onUnauthorized: (() => void) | null = null;
export function setUnauthorizedHandler(f: () => void) {
  onUnauthorized = f;
}

async function req<T>(path: string, init?: RequestInit): Promise<T> {
  const r = await fetch(path, {
    // X-CB-CSRF: the server wants it on token issue/revoke, so a cross-site form
    // post with the operator's cookie cannot do them (#141)
    headers: { "Content-Type": "application/json", "X-CB-CSRF": "1" },
    ...init,
  });
  const body = r.status === 204 ? null : await r.json().catch(() => null);
  if (r.status === 401 && path !== "/api/login") onUnauthorized?.();
  if (!r.ok) throw new ApiError(r.status, body);
  return body as T;
}

export const api = {
  get: <T>(path: string) => req<T>(path),
  post: <T>(path: string, body?: unknown) =>
    req<T>(path, { method: "POST", body: body ? JSON.stringify(body) : undefined }),
  put: <T>(path: string, body: unknown) =>
    req<T>(path, { method: "PUT", body: JSON.stringify(body) }),
  patch: <T>(path: string, body: unknown) =>
    req<T>(path, { method: "PATCH", body: JSON.stringify(body) }),
  del: <T>(path: string) => req<T>(path, { method: "DELETE" }),
};
