/* ble_guard.h — a BLE start that crashes the board is skipped on the next boot (#200).
 *
 * The closed BT controller allocates its exchange memory (tens of KB of
 * contiguous internal RAM) in its own task, after nimble_port_init() has
 * already returned OK. When the block isn't there it asserts (emi.c 331) and
 * dereferences NULL: a panic, not an error code. cb-ex05 (rev4, BLE + mic)
 * did that at random boots, five in a row → crash-loop safe mode with the
 * camera and mic off.
 *
 * So ble_start() sets an RTC-noinit marker before starting the stack and
 * on_sync (controller + host up) clears it. A boot that finds the marker
 * still set after a crash reset knows the previous BLE start killed the board
 * and skips BLE once (status "skipped"); the boot after that tries again.
 * A crashing BLE start then costs one reboot, not five plus safe mode.
 * Header-only so the decision is native-tested. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Marker value: "a BLE start is in flight". Anything else (0, cold-boot RTC
 * garbage) means no start was pending. */
#define BLE_GUARD_STARTING 0xB1E57A27u

/* Skip BLE on this boot? Only when the previous boot left a start in flight
 * AND this boot follows a crash reset (panic, watchdog). A clean restart or a
 * power cycle mid-start is not the controller's fault. */
static inline bool ble_guard_skip(uint32_t marker, bool crash_reset) {
    return marker == BLE_GUARD_STARTING && crash_reset;
}

#ifdef __cplusplus
}
#endif
