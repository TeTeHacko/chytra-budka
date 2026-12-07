"""A small in-memory failure limiter (single replica, see server/README.md).

Used by the password login (#143) and meant for the bearer-token auth of #141:
`blocked(key)` before the expensive check, `fail(key)` on a bad attempt,
`ok(key)` on success. More than MAX_FAILS failures inside WINDOW_S seconds
block the key until the oldest of them ages out."""

from __future__ import annotations

import time

MAX_FAILS = 5
WINDOW_S = 600.0
MAX_KEYS = 4096  # a flood of distinct addresses must not grow memory without bound


class FailLimiter:
    def __init__(
        self, max_fails: int = MAX_FAILS, window_s: float = WINDOW_S, clock=time.monotonic
    ) -> None:
        self.max_fails = max_fails
        self.window_s = window_s
        self._clock = clock
        self._fails: dict[str, list[float]] = {}

    def _recent(self, key: str) -> list[float]:
        now = self._clock()
        recent = [t for t in self._fails.get(key, []) if now - t < self.window_s]
        if recent:
            self._fails[key] = recent
        else:
            self._fails.pop(key, None)
        return recent

    def retry_after(self, key: str) -> int:
        """Seconds until `key` may try again; 0 = not blocked."""
        recent = self._recent(key)
        if len(recent) < self.max_fails:
            return 0
        return max(1, int(self.window_s - (self._clock() - recent[0])) + 1)

    def fail(self, key: str) -> None:
        if key not in self._fails and len(self._fails) >= MAX_KEYS:
            for k in list(self._fails):  # drop everything stale first, then the oldest key
                self._recent(k)
            if len(self._fails) >= MAX_KEYS:
                oldest = min(self._fails, key=lambda k: self._fails[k][-1])
                del self._fails[oldest]
        self._fails.setdefault(key, []).append(self._clock())

    def ok(self, key: str) -> None:
        self._fails.pop(key, None)
