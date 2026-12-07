/* factory_reset.h — the one list of stores a full factory reset wipes.
 *
 * Three triggers (cmd/factory_reset, the BOOT-button hold, the /config form)
 * used to carry their own copies of this list and drifted: the form never
 * erased net_store, none of them erased the BLE allowlist (#98). */
#pragma once

#include <stdint.h>

#include "boot_journal_core.h"   /* BJ_WIPE_* */

#ifdef __cplusplus
extern "C" {
#endif

/* Erase every persisted user/device setting. Does NOT reboot — the caller
 * replies / publishes first, then restarts. Order matters: config, TLS,
 * broker and BLE first, WiFi LAST, so a power loss mid-sequence still leaves
 * WiFi up to receive another command. net_store goes with TLS: a stored
 * broker that wants the client certificate just erased strands the board. */
/* source: BJ_WIPE_* (boot_journal_core.h) — recorded in diag/boots (#178). */
void factory_reset_wipe(uint8_t source);

#ifdef __cplusplus
}
#endif
