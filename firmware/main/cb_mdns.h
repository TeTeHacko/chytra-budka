/* cb_mdns.h — answer mDNS as cb-<id>.local (#152). Knob mdns_enabled,
 * default off. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
/* Every 10 s from the supervisor loop (STA only): starts mDNS once the knob is on
 * and WiFi is up, stops it when the knob goes off. */
void cb_mdns_tick(void);
#ifdef __cplusplus
}
#endif
