/* log_ring.c — see log_ring.h (#177). */

#include "log_ring.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_config.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "log_ring_core.h"

#define RING_CAP   8192
#define RTC_CAP    1024
#define LINE_CAP   256
#define RTC_MAGIC  0x106A1B07U

static lr_t s_ring;
static char *s_ring_buf;
static char *s_prev;
static size_t s_prev_len;
static SemaphoreHandle_t s_mu;
static vprintf_like_t s_chain;
static volatile int s_level = 2;
static char s_line[LINE_CAP];   /* under s_mu */

/* RTC copy: survives panic / WDT / esp_restart, garbage after power loss
 * (hence the magic and the bounds checks). */
static RTC_NOINIT_ATTR uint32_t s_rtc_magic;
static RTC_NOINIT_ATTR uint32_t s_rtc_head, s_rtc_len;
static RTC_NOINIT_ATTR char s_rtc_buf[RTC_CAP];
static lr_t s_rtc;

static int hook(const char *fmt, va_list ap) {
    va_list cp;
    va_copy(cp, ap);   /* before the chained vprintf consumes ap */
    int rv = s_chain ? s_chain(fmt, ap) : vprintf(fmt, ap);
    /* Cheap filter on the format string first: most callers (wifi, lwip)
     * log info lines from small stacks. Never block: a busy ring drops
     * the line rather than stall the caller. */
    if (s_mu && !xPortInIsrContext() && lr_keep(lr_level_of(fmt), s_level) &&
        xSemaphoreTake(s_mu, 0) == pdTRUE) {
        int n = vsnprintf(s_line, sizeof(s_line), fmt, cp);
        size_t m = lr_line_finish(s_line, sizeof(s_line), n);
        if (m) {
            if (s_ring_buf)
                lr_push(&s_ring, s_line, m);
            lr_push(&s_rtc, s_line, m);
            s_rtc_head = (uint32_t)s_rtc.head;
            s_rtc_len = (uint32_t)s_rtc.len;
        }
        xSemaphoreGive(s_mu);
    }
    va_end(cp);
    return rv;
}

void log_ring_init(void) {
    if (s_mu)
        return;
    /* The previous boot's lines, unless it ended by power loss (then the
     * RTC memory is noise even if the magic happened to match). */
    esp_reset_reason_t rr = esp_reset_reason();
    /* Only a crash story counts: panic, watchdogs, lockup, software
     * restart. Power-on / brownout leave noise; deep-sleep, USB, EXT
     * resets are no crash, and a stale log would look current. */
    bool keep = rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT ||
                rr == ESP_RST_WDT || rr == ESP_RST_CPU_LOCKUP || rr == ESP_RST_SW;
    if (lr_rtc_valid(s_rtc_magic, RTC_MAGIC, s_rtc_head, s_rtc_len, RTC_CAP, keep)) {
        lr_t old = {.buf = s_rtc_buf, .cap = RTC_CAP, .head = s_rtc_head, .len = s_rtc_len};
        s_prev = heap_caps_malloc(RTC_CAP + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_prev)
            s_prev = malloc(RTC_CAP + 1);
        if (s_prev)
            s_prev_len = lr_dump(&old, s_prev, RTC_CAP + 1);
    }
    lr_init(&s_rtc, s_rtc_buf, RTC_CAP);
    s_rtc_head = s_rtc_len = 0;
    s_rtc_magic = RTC_MAGIC;

    s_ring_buf = heap_caps_malloc(RING_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_ring_buf)
        lr_init(&s_ring, s_ring_buf, RING_CAP);   /* else: RTC copy only */
    s_mu = xSemaphoreCreateMutex();
    s_chain = esp_log_set_vprintf(hook);
}

void log_ring_apply_config(void) {
    int v = (int)app_config_get_int("log_ring_level");
    s_level = (v >= 1 && v <= 3) ? v : 2;
}

size_t log_ring_dump(char *out, size_t cap) {
    if (!out || !cap)
        return 0;
    out[0] = '\0';
    if (!s_mu || xSemaphoreTake(s_mu, pdMS_TO_TICKS(200)) != pdTRUE)
        return LOG_RING_BUSY;
    size_t n = s_ring_buf ? lr_dump(&s_ring, out, cap) : lr_dump(&s_rtc, out, cap);
    xSemaphoreGive(s_mu);
    return n;
}

const char *log_ring_prev(size_t *len) {
    if (len)
        *len = s_prev ? s_prev_len : 0;
    return (s_prev && s_prev_len) ? s_prev : NULL;
}
