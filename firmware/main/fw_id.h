/* fw_id.h — the one FW-ID line printed on UART0 TX at boot (#238).
 *
 * The XIAO Debug Mate listens on the XIAO pads D6 = TX (GPIO43) / D7 = RX
 * and identifies an ESP32-S3 board only from what crosses that UART; the
 * budka's console is USB-Serial-JTAG, so without this line its version never
 * appears there. Printed once, before the pin layer takes D6/D7 over; no
 * periodic line, nothing is read (owner decision 2026-12-06).
 *
 *   FW-ID: chytra-budka <esp_app_desc version> <board label>\r\n
 *
 * Everything after "FW-ID: " is at most FW_ID_PAYLOAD_MAX characters (the
 * Mate's display/field limit); a long version (git describe + -dirty) is cut
 * from the end so the board label always survives. Pure C: native-tested in
 * tests/native/test_fw_id.c.
 */
#pragma once

#include <stdio.h>
#include <string.h>

#define FW_ID_PREFIX      "FW-ID: "
#define FW_ID_PROJECT     "chytra-budka"
#define FW_ID_PAYLOAD_MAX 45
/* prefix + payload + "\r\n" + NUL */
#define FW_ID_LINE_MAX    (sizeof(FW_ID_PREFIX) - 1 + FW_ID_PAYLOAD_MAX + 2 + 1)

/* Writes the line (with "\r\n") into buf; returns its length, or 0 when buf
 * is too small. NULL/empty version or board become "?" — the line is still
 * printed, the Mate at least learns "chytra-budka". Characters outside
 * printable ASCII (or a space inside a field) become '_' so the line stays
 * one line of three space-separated fields. */
static inline size_t fw_id_format(char *buf, size_t n, const char *version, const char *board) {
    if (!buf || n < FW_ID_LINE_MAX) return 0;
    if (!version || !*version) version = "?";
    if (!board || !*board) board = "?";

    size_t blen = strlen(board);
    /* "chytra-budka" + ' ' + version + ' ' + board ≤ PAYLOAD_MAX; the board
     * label keeps at least 1 char of version room ahead of it */
    const size_t fixed = sizeof(FW_ID_PROJECT) - 1 + 2;
    if (blen > FW_ID_PAYLOAD_MAX - fixed - 1) blen = FW_ID_PAYLOAD_MAX - fixed - 1;
    size_t vmax = FW_ID_PAYLOAD_MAX - fixed - blen;
    size_t vlen = strlen(version);
    if (vlen > vmax) vlen = vmax;

    size_t o = 0;
    memcpy(buf + o, FW_ID_PREFIX FW_ID_PROJECT " ", sizeof(FW_ID_PREFIX FW_ID_PROJECT " ") - 1);
    o += sizeof(FW_ID_PREFIX FW_ID_PROJECT " ") - 1;
    for (size_t i = 0; i < vlen; i++) {
        char c = version[i];
        buf[o++] = (c > ' ' && c < 0x7f) ? c : '_';
    }
    buf[o++] = ' ';
    for (size_t i = 0; i < blen; i++) {
        char c = board[i];
        buf[o++] = (c > ' ' && c < 0x7f) ? c : '_';
    }
    buf[o++] = '\r';
    buf[o++] = '\n';
    buf[o] = '\0';
    return o;
}

#ifdef __cplusplus
extern "C" {
#endif
/* Firmware side (fw_id.c): format with the running app descriptor's version
 * and the `board` knob's label, push it out of UART0 TX (GPIO43) at 115200
 * 8N1 and release the UART again. Call before pinmap_guard_boot_check() /
 * board_detect() / pins_init() — anything that may claim D6/D7. */
void fw_id_emit(void);
#ifdef __cplusplus
}
#endif
