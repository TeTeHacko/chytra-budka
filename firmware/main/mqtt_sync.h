/* On-connect sync policy (#116) — pure logic, host-testable.
 *
 * The bulky retained topics (HA discovery, #77 knob meta, ~90 KB) are sent
 * once per boot, not on every reconnect: a reconnect loop under BLE-on RAM
 * pressure used to resend all of it each time. They are resent when
 *  - this boot has not completed a full sync yet (first connect, or the
 *    connection dropped mid-sync),
 *  - something marked them dirty (a discovery/meta publish was dropped
 *    while offline, or HA sent its birth message), or
 *  - the broker no longer holds our retained sync marker (<id>/meta/sync,
 *    payload = this boot's nonce) — e.g. a broker restart without
 *    persistence, which drops every retained message.
 * The small retained state topics are republished on every connect as
 * before (mqtt.c), so they need none of this. */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How long to wait for the retained marker after subscribing to it. */
#define MS_MARKER_WAIT_MS 5000

typedef enum { MS_SKIP = 0, MS_FULL = 1 } ms_act_t;

typedef struct {
    bool synced;       /* a full sync completed on this boot */
    bool dirty;        /* something needs a full resend */
    bool marker_seen;  /* our marker came back on this connection */
    bool busy;         /* a full sync is running */
} ms_state_t;

/* Connected: returns the delay (ms) before ms_check() should run. */
int ms_on_connect(ms_state_t *s);
/* Decide after the delay. MS_FULL sets busy. */
ms_act_t ms_check(ms_state_t *s);
/* A message on the marker topic: seen when it carries our nonce. */
void ms_on_marker(ms_state_t *s, const char *payload, size_t len, const char *nonce);
/* homeassistant/status: a live (non-retained) "online" = HA (re)started;
 * returns true when a full sync should start now. */
bool ms_on_ha_status(ms_state_t *s, const char *payload, size_t len, bool retained);
/* A full sync ended; connected = the session survived it. */
void ms_on_full_done(ms_state_t *s, bool connected);
void ms_on_disconnect(ms_state_t *s);

#ifdef __cplusplus
}
#endif
