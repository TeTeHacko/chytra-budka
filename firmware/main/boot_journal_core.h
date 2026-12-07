/* boot_journal_core.h — the boot journal's ring and JSON, no IDF (host-tested).
 *
 * One record per boot: how it started (reset reason), how far it got (stage
 * bits), how long it ran (uptime at the last heartbeat) and the wall clock of
 * that heartbeat. How a boot ENDED is the next record's reset reason. The ring
 * lives in NVS so a board that browns out or loses power before it ever
 * reaches the broker still tells its story on the next connected boot. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BJ_N 16
#define BJ_VERSION 1

/* Stage bits — what a boot reached. */
#define BJ_ST_WIFI 0x01 /* wifi_mgr_init started (radio on) */
#define BJ_ST_IP   0x02 /* got a DHCP lease */
#define BJ_ST_MQTT 0x04 /* broker session up */
#define BJ_ST_AP   0x08 /* AP / onboarding portal mode */
#define BJ_ST_UP   0x10 /* stayed up past the crash-clear milestone (180 s) */

/* Record flags. */
#define BJ_F_EXACT 0x01 /* up_s came from the RTC tick (±1 s), not the coarse NVS heartbeat */

typedef struct {
    uint32_t seq;   /* boot number, monotonic since the journal was created */
    uint32_t up_s;  /* uptime at the last heartbeat (a lower bound unless EXACT) */
    uint32_t t;     /* UNIX time of that heartbeat, 0 = clock not synced */
    uint8_t reset;  /* esp_reset_reason_t this boot started with */
    uint8_t stages; /* BJ_ST_* reached */
    uint8_t flags;  /* BJ_F_* */
    uint8_t wiped;  /* BJ_WIPE_*: this boot ran a factory reset, and from where (#178) */
} bj_rec_t;

/* Who wiped (bj_rec_t.wiped). The `bootj` namespace survives the wipe, so
 * the next boot still shows it — the bench wiped itself three times on
 * 2026-11-07 and only the timing hinted at a held key. */
enum { BJ_WIPE_NONE = 0, BJ_WIPE_KEY, BJ_WIPE_BOOT, BJ_WIPE_CMD, BJ_WIPE_WEB };
static inline const char *bj_wipe_name(uint8_t w) {
    static const char *const N[] = {"", "key", "boot", "cmd", "web"};
    return w < sizeof(N) / sizeof(N[0]) ? N[w] : "?";
}

typedef struct {
    uint16_t version; /* BJ_VERSION; anything else = start over */
    uint8_t count;    /* valid records, <= BJ_N */
    uint8_t head;     /* index of the NEWEST record */
    bj_rec_t rec[BJ_N];
} bj_ring_t;

/* What the RTC tick kept across a soft reset (panic, WDT, esp_restart). */
typedef struct {
    uint32_t seq;
    uint32_t up_s;
    uint32_t t;
    uint8_t stages;
} bj_rtc_t;

/* A ring read from storage that isn't ours (size/version/indices) → empty. */
void bj_sanitize(bj_ring_t *r, size_t loaded_len);

/* Newest record, NULL when empty. */
bj_rec_t *bj_newest(bj_ring_t *r);

/* Fold the RTC copy into the newest record when it is the same boot: the RTC
 * uptime is exact and newer than the last NVS heartbeat. */
void bj_merge_rtc(bj_ring_t *r, const bj_rtc_t *rtc);

/* Append the record for the boot that is starting now; returns it. */
bj_rec_t *bj_push(bj_ring_t *r, uint8_t reset);

/* esp_reset_reason_t values the power-loop check needs (asserted against
 * esp_system.h in boot_journal.c). */
#define BJ_RESET_POWERON  1
#define BJ_RESET_BROWNOUT 9
#define BJ_LOOP_BOOTS     4    /* this boot + the 3 before it */
#define BJ_LOOP_SHORT_S   90

/* A power-on reset loop (#180): the last BJ_LOOP_BOOTS boots — this one
 * included — all started by power-on / brownout, and every finished one ran
 * < BJ_LOOP_SHORT_S without reaching UP. After a power loss up_s is the last
 * NVS heartbeat (10/30/60/120 s…), so in real uptime the threshold is
 * effectively "< 120 s". A weak supply with no cell (#2 on
 * 2026-11-07, boots every 1–26 s) looks like that; crashes (panic, WDT) are
 * safe mode's job, not this. */
bool bj_power_loop(const bj_ring_t *r);

/* The wall clock a record may carry: 0 until THIS boot's SNTP sync. The S3
 * keeps its clock across esp_restart, so before the sync time() reads a
 * plausible but stale value from the previous boot — boots got stamped later
 * than the boot after them (945bac3). */
static inline uint32_t bj_epoch(bool synced_this_boot, int64_t now) {
    return (synced_this_boot && now >= 1700000000) ? (uint32_t)now : 0;
}

/* {"boots":[{"seq":…,"start":"…","up_s":…,"exact":…,"t":…,"stages":"wifi,ip",
 *  "end":"…"|null},…]} oldest first; the running boot ends with null.
 * Returns the length, or -1 when buf is too small. */
int bj_to_json(const bj_ring_t *r, const char *(*reset_name)(uint8_t), char *buf, size_t cap);

#ifdef __cplusplus
}
#endif
