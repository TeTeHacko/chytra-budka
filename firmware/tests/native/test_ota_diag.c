/* test_ota_diag — #185: the diag/ota JSON for each OTA outcome. */
#include <stdio.h>
#include <string.h>

#include "ota_diag.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static void expect(const ota_diag_t *d, const char *want) {
    char buf[448];
    int n = ota_diag_json(buf, sizeof(buf), d);
    CHECK(n == (int)strlen(want) && strcmp(buf, want) == 0, "\n got  %s\n want %s", buf, want);
}

int main(void) {
    /* the field case (#185): TLS handshake failure in begin, low internal RAM */
    expect(&(ota_diag_t){.status = "error", .step = "begin", .err = "ESP_ERR_HTTP_CONNECT",
                         .tls = -0x6E00, .int_free = 15719, .int_largest = 4352,
                         .uptime_s = 21726},
           "{\"status\":\"error\",\"step\":\"begin\",\"err\":\"ESP_ERR_HTTP_CONNECT\","
           "\"tls\":\"-0x6E00\",\"int_free\":15719,\"int_largest\":4352,\"up\":21726}");
    /* HTTP status from the server (no TLS error) */
    expect(&(ota_diag_t){.status = "error", .step = "begin", .err = "ESP_FAIL", .http = 404,
                         .int_free = 60000, .int_largest = 30000, .uptime_s = 300},
           "{\"status\":\"error\",\"step\":\"begin\",\"err\":\"ESP_FAIL\",\"http\":404,"
           "\"int_free\":60000,\"int_largest\":30000,\"up\":300}");
    /* image rejected at finish (signature/verify), offered version known */
    expect(&(ota_diag_t){.status = "error", .step = "finish", .err = "ESP_ERR_OTA_VALIDATE_FAILED",
                         .http = 200, .version = "v0.19.13", .url = "https://example.com/o.bin",
                         .int_free = 1, .int_largest = 1, .uptime_s = 2},
           "{\"status\":\"error\",\"step\":\"finish\",\"err\":\"ESP_ERR_OTA_VALIDATE_FAILED\","
           "\"http\":200,\"ver\":\"v0.19.13\",\"url\":\"https://example.com/o.bin\","
           "\"int_free\":1,\"int_largest\":1,\"up\":2}");
    /* no failure: step "" and no err, so a stale error never lingers */
    expect(&(ota_diag_t){.status = "up-to-date", .step = "", .http = 200, .version = "v0.19.12",
                         .int_free = 9, .int_largest = 8, .uptime_s = 7},
           "{\"status\":\"up-to-date\",\"step\":\"\",\"http\":200,\"ver\":\"v0.19.12\","
           "\"int_free\":9,\"int_largest\":8,\"up\":7}");
    /* NULL strings are safe; quotes in input can't break the JSON */
    expect(&(ota_diag_t){.status = "error", .step = NULL, .err = "BAD\"\\NAME"},
           "{\"status\":\"error\",\"step\":\"\",\"err\":\"BADNAME\","
           "\"int_free\":0,\"int_largest\":0,\"up\":0}");
    /* too small a buffer → -1 and an empty string, never a cut JSON */
    char small[20];
    int n = ota_diag_json(small, sizeof(small), &(ota_diag_t){.status = "error", .step = "begin"});
    CHECK(n == -1 && small[0] == '\0', "small buffer: n=%d %s", n, small);
    CHECK(ota_diag_json(NULL, 10, &(ota_diag_t){0}) == -1, "NULL out");
    CHECK(ota_diag_json(small, 10, NULL) == -1, "NULL diag");

    /* #185 self-repair: reboot only for a TLS handshake/alloc failure in
     * begin, with fragmented internal RAM, after long enough uptime */
    const ota_diag_t field = {.status = "error", .step = "begin", .err = "ESP_ERR_HTTP_CONNECT",
                              .tls = -0x6E00, .int_free = 15719, .int_largest = 4352,
                              .uptime_s = 21726};
    CHECK(ota_should_reboot_for_ram(&field), "the field case must reboot");
    ota_diag_t d = field;
    d.tls = -141;  /* PSA_ERROR_INSUFFICIENT_MEMORY */
    CHECK(ota_should_reboot_for_ram(&d), "alloc failure must reboot");
    d = field; d.uptime_s = 6 * 3600 - 1;
    CHECK(!ota_should_reboot_for_ram(&d), "too soon after boot: no reboot (no loop)");
    d = field; d.int_largest = 8192;
    CHECK(!ota_should_reboot_for_ram(&d), "RAM not fragmented: no reboot");
    d = field; d.tls = 0;
    CHECK(!ota_should_reboot_for_ram(&d), "DNS/connect error (no TLS code): no reboot");
    d = field; d.tls = -0x2700;  /* X509 cert verify failed */
    CHECK(!ota_should_reboot_for_ram(&d), "cert error: no reboot");
    d = field; d.step = "download";
    CHECK(!ota_should_reboot_for_ram(&d), "not in begin: no reboot");
    d = field; d.step = NULL;
    CHECK(!ota_should_reboot_for_ram(&d) && !ota_should_reboot_for_ram(NULL), "NULL safe");
    /* the decision is visible in diag/ota */
    d = field; d.reboot = 1;
    expect(&d, "{\"status\":\"error\",\"step\":\"begin\",\"err\":\"ESP_ERR_HTTP_CONNECT\","
               "\"tls\":\"-0x6E00\",\"reboot\":true,\"int_free\":15719,\"int_largest\":4352,"
               "\"up\":21726}");

    printf("test_ota_diag: %s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
