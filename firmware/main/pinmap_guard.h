/* pinmap_guard.h — candidate pin map with fallback to the last good one (#164). */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
/* Early in boot, before the pin layer: reject a candidate map that lost bus0
 * and restore the last good one (reboots). */
void pinmap_guard_boot_check(void);
/* Store the running map as last good once the boot has run a while. */
void pinmap_guard_arm(void);
/* Forget the previous boot's map, the way back for a rejected candidate
 * (#203), and the hash of the candidate rejected last (#210). Called by a
 * config/factory reset: a reset must not be undone, and the next candidate
 * is judged afresh. */
void pinmap_guard_forget(void);
/* Retained diag/pinmap: {"fallback":false} or the fallback report. */
void pinmap_guard_publish(void);
#ifdef __cplusplus
}
#endif
