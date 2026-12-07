/* test_fw_id.c — the boot FW-ID line for the XIAO Debug Mate (#238). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fw_id.h"

static size_t payload_len(const char *line) {
    assert(strncmp(line, FW_ID_PREFIX, strlen(FW_ID_PREFIX)) == 0);
    const char *p = line + strlen(FW_ID_PREFIX);
    const char *e = strstr(p, "\r\n");
    assert(e && e[2] == '\0');
    return (size_t)(e - p);
}

int main(void) {
    char b[FW_ID_LINE_MAX];
    size_t n;

    /* the normal case, exactly the format the Mate parses */
    n = fw_id_format(b, sizeof b, "v0.19.3", "rev4");
    assert(strcmp(b, "FW-ID: chytra-budka v0.19.3 rev4\r\n") == 0);
    assert(n == strlen(b));

    /* every board label fits untouched next to a git-describe version */
    const char *boards[] = {"auto", "classic", "rev4", "garden", "rev4.4"};
    for (size_t i = 0; i < sizeof boards / sizeof boards[0]; i++) {
        n = fw_id_format(b, sizeof b, "v0.19.3-12-g1a2b3c4", boards[i]);
        assert(n && payload_len(b) <= FW_ID_PAYLOAD_MAX);
        char want[96];
        snprintf(want, sizeof want, "FW-ID: chytra-budka v0.19.3-12-g1a2b3c4 %s\r\n", boards[i]);
        assert(strcmp(b, want) == 0);
    }

    /* a long dirty version is cut from the end; the board label survives and
     * the payload is exactly the limit */
    n = fw_id_format(b, sizeof b, "v0.19.3-123-g1a2b3c4d5e6f-dirty-extra-long", "classic");
    assert(payload_len(b) == FW_ID_PAYLOAD_MAX);
    assert(strstr(b, " classic\r\n"));
    assert(strncmp(b, "FW-ID: chytra-budka v0.19.3-123-g", 33) == 0);

    /* missing fields: still one line, three fields */
    fw_id_format(b, sizeof b, NULL, "");
    assert(strcmp(b, "FW-ID: chytra-budka ? ?\r\n") == 0);

    /* a space / control char inside a field cannot split the line */
    fw_id_format(b, sizeof b, "v1 2\n", "re\tv4");
    assert(strcmp(b, "FW-ID: chytra-budka v1_2_ re_v4\r\n") == 0);

    /* an absurd board label is clipped too, the payload never exceeds the cap */
    fw_id_format(b, sizeof b, "v0.19.3", "0123456789012345678901234567890123456789");
    assert(payload_len(b) == FW_ID_PAYLOAD_MAX);

    /* too small a buffer is refused, not overrun */
    assert(fw_id_format(b, FW_ID_LINE_MAX - 1, "v0.19.3", "rev4") == 0);
    assert(fw_id_format(NULL, 64, "v0.19.3", "rev4") == 0);

    printf("test_fw_id: OK\n");
    return 0;
}
