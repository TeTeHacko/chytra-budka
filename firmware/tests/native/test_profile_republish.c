/* test_profile_republish — #202: state/profile must be right after a hibernate wake.
 *
 * The wake reboots; profile_tick goes boot → active ~0.4 s before MQTT
 * connects, pub() drops it, and the broker kept the retained "hibernate"
 * (HIL test_hibernate_cycle). mqtt.c now remembers the last tier and the
 * MQTT_EVENT_CONNECTED handler republishes it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return NULL; }
    b[n] = '\0';
    fclose(f);
    return b;
}

int main(void) {
    char *src = slurp(FW_MAIN_DIR "/mqtt.c");
    CHECK(src, "read mqtt.c");
    if (src) {
        const char *fn = strstr(src, "void mqtt_publish_profile(const char *profile) {");
        CHECK(fn && strstr(fn, "s_profile_name = profile") &&
                  strstr(fn, "s_profile_name = profile") < strstr(fn, "\n}\n"),
              "mqtt_publish_profile must remember the tier");
        const char *conn = strstr(src, "case MQTT_EVENT_CONNECTED:");
        const char *disc = conn ? strstr(conn, "case MQTT_EVENT_DISCONNECTED:") : NULL;
        const char *rep = conn ? strstr(conn, "pub(T.profile, s_profile_name") : NULL;
        CHECK(conn && disc && rep && rep < disc, "MQTT_EVENT_CONNECTED must republish state/profile");
        free(src);
    }
    if (fails) {
        printf("test_profile_republish: %d FAILED\n", fails);
        return 1;
    }
    printf("test_profile_republish: OK\n");
    return 0;
}
