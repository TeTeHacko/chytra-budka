/* boot_journal.h — the last 16 boots, kept in NVS, published on diag/boots.
 *
 * diag/boot only tells how the CURRENT boot started. A board that browns out
 * or loses power several times before it reaches the broker (rev4 board #2 on
 * a weak supply, a field box at dawn) leaves no trace there: the reset reason
 * of a power-on is just "poweron". The journal keeps, per boot, the reset
 * reason, the stages reached (wifi / ip / mqtt / ap / up) and the uptime at
 * the last heartbeat, and publishes the whole ring retained on the next
 * connected boot.
 *
 * Uptime: a 1 s RTC tick gives it exactly across soft resets (panic, WDT,
 * esp_restart); across a power loss only the NVS heartbeat survives, written
 * at 10/30/60/120/300 s and then every 10 min (~150 writes a day). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "boot_journal_core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Right after NVS is up: load the ring, fold in the RTC copy of the previous
 * boot, append this boot, save, start the RTC tick. */
void boot_journal_begin(void);

/* Mark BJ_ST_* bits reached; writes NVS once per new bit. Any task. */
void boot_journal_stage(uint8_t bits);

/* Main-loop heartbeat: writes the uptime to NVS on its schedule. */
void boot_journal_tick(void);

/* SNTP synced this boot: from now on records carry the wall clock. */
void boot_journal_clock_synced(void);

/* Mark this boot as the one that ran a factory reset, and from where
 * (BJ_WIPE_*); saved at once — the wipe and a restart follow (#178). */
void boot_journal_mark_wipe(uint8_t source);

/* This boot is part of a power-on reset loop (bj_power_loop, #180). Valid
 * after boot_journal_begin. */
bool boot_journal_power_loop(void);

/* This boot's journal number (0 before boot_journal_begin). */
uint32_t boot_journal_seq(void);

/* Publish diag/boots (retained). False when MQTT is down or it was refused. */
bool boot_journal_publish(void);

#ifdef __cplusplus
}
#endif
