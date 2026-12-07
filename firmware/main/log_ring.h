/* log_ring.h — the last log lines, over MQTT (#177).
 *
 * The field unit has no serial: what the board logged right before a crash
 * loop, a factory reset or a wrong board decision was invisible (2026-11-07,
 * serial needed three times). A vprintf hook (chained, serial output stays)
 * keeps warn+ lines in an 8 KB PSRAM ring and mirrors the newest ~1 KB into
 * RTC memory, which survives a panic / watchdog / soft reset:
 *   cmd/log_dump      → <id>/diag/log       (not retained) the ring now
 *   (once per boot)   → <id>/diag/log_prev  (retained) "reset=<how the
 *                        previous boot ended> boot=<seq>\n" + its last lines,
 *                        only when it ended in a panic, a watchdog, a CPU
 *                        lockup or a software restart
 * `log_ring_level` sets the depth: 1 errors, 2 + warnings (default), 3 + info.
 * Production builds compile with CONFIG_LOG_DEFAULT_LEVEL_WARN: info lines
 * are dropped before the hook, so level 3 also needs `cmd/log "*=info"`.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* First thing in app_main: take over the previous boot's RTC copy, then
 * install the hook. */
void log_ring_init(void);

/* After app_config_init and on a `log_ring_level` change. */
void log_ring_apply_config(void);

/* The ring, oldest line first, NUL-terminated; returns the length, or
 * LOG_RING_BUSY when the ring stayed locked for 200 ms. */
#define LOG_RING_BUSY ((size_t)-1)
size_t log_ring_dump(char *out, size_t cap);

/* The previous boot's last lines (NULL / 0 when there are none). */
const char *log_ring_prev(size_t *len);

#ifdef __cplusplus
}
#endif
