/* test_ms_timeouts — #195: IDF 6.x calls whose timeout is in MILLISECONDS
 * must not be handed a tick count.
 *
 * i2s_channel_read/_write/_preload_data take `uint32_t timeout_ms`. Passing
 * pdMS_TO_TICKS(200) gave a 20 ms timeout (CONFIG_FREERTOS_HZ=100) against a
 * 16 ms mic frame: ~11 empty reads/s and ~4 % of the audio lost. This scans
 * every source in firmware/main for such a call whose argument list contains
 * pdMS_TO_TICKS. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

static const char *const MS_APIS[] = {
    "i2s_channel_read(", "i2s_channel_write(", "i2s_channel_preload_data(",
};

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    if (b) b[n] = '\0';
    fclose(f);
    return b;
}

/* End of the call's argument list: the ')' that balances the opening '('. */
static const char *call_end(const char *open) {
    int depth = 0;
    for (const char *p = open; *p; p++) {
        if (*p == '(') depth++;
        else if (*p == ')' && --depth == 0) return p;
    }
    return NULL;
}

static int scan(const char *path, const char *name) {
    char *src = slurp(path);
    if (!src) { printf("FAIL cannot read %s\n", path); fails++; return 0; }
    int calls = 0;
    for (size_t i = 0; i < sizeof MS_APIS / sizeof *MS_APIS; i++) {
        for (const char *p = strstr(src, MS_APIS[i]); p; p = strstr(p + 1, MS_APIS[i])) {
            const char *open = p + strlen(MS_APIS[i]) - 1;
            const char *end = call_end(open);
            if (!end) continue;
            calls++;
            const char *bad = strstr(open, "pdMS_TO_TICKS");
            if (bad && bad < end) {
                int line = 1;
                for (const char *q = src; q < p; q++) line += (*q == '\n');
                printf("FAIL %s:%d: %.*s… takes milliseconds, not pdMS_TO_TICKS()\n", name, line,
                       (int)strlen(MS_APIS[i]) - 1, MS_APIS[i]);
                fails++;
            }
        }
    }
    free(src);
    return calls;
}

int main(void) {
    DIR *d = opendir(FW_MAIN_DIR);
    if (!d) { printf("FAIL cannot open %s\n", FW_MAIN_DIR); return 1; }
    int calls = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || (strcmp(dot, ".c") && strcmp(dot, ".cpp") && strcmp(dot, ".h"))) continue;
        char path[512];
        snprintf(path, sizeof path, "%s/%s", FW_MAIN_DIR, e->d_name);
        calls += scan(path, e->d_name);
    }
    closedir(d);
    /* The scan must actually see the mic read and the PCM writes. */
    if (calls < 3) { printf("FAIL only %d i2s calls found — scan broken?\n", calls); fails++; }
    if (fails) { printf("test_ms_timeouts: %d FAILED\n", fails); return 1; }
    printf("test_ms_timeouts: all passed (%d calls)\n", calls);
    return 0;
}
