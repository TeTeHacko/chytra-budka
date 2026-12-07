// stream_push.cpp — see stream_push.h (#67).
#include "stream_push.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "camera.h"
#include "cb/chunked_poster.h"
#include "dev_auth.h"
#include "device_id.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "flat_json.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_server.h"  // the stream-profile slot (claim/release)
#include "mqtt.h"
#include "net_store.h"
#include "transport_idf.h"
#include "transport_tls.h"

extern "C" {
void mqtt_pub(const char *topic, const char *value);  // mqtt.c
}

namespace {

const char *TAG = "stream_push";

constexpr int TTL_MAX_S = 300;
constexpr int FRAME_GAP_MS = 200;  // ~5 fps: a field uplink, not a LAN

// Deadline (esp_timer µs) the push runs until; 0 = stop. Written by the MQTT
// task, read by the push task.
std::atomic<int64_t> s_until_us{0};
std::atomic<bool> s_running{false};
// Bumped by every {"on":true}: tells the task whether a renewal arrived
// during the session it just finished.
std::atomic<uint32_t> s_renewals{0};

void publish_status(const char *status, const char *detail = nullptr) {
    char topic[64], msg[128];
    std::snprintf(topic, sizeof(topic), "%s/state/stream", mqtt_topic_base());
    if (detail)
        std::snprintf(msg, sizeof(msg), "{\"status\":\"%s\",\"detail\":\"%s\"}", status, detail);
    else
        std::snprintf(msg, sizeof(msg), "{\"status\":\"%s\"}", status);
    mqtt_pub(topic, msg);
}

struct Target {
    bool tls = true;
    char host[96] = {0};
    uint16_t port = 443;
    char path[128] = {0};
};

// The push target, resolved by stream_push_command() on the caller's task
// before the push task starts; the task only reads it (#117).
Target s_target;

// "https://host[:port][/base]" → host/port/tls, path = <base>/<leaf>
// (leaf = the device id for the stream).
bool parse_url(const char *url, Target &t, const char *leaf) {
    const char *p = url;
    if (std::strncmp(p, "https://", 8) == 0) {
        t.tls = true;
        t.port = 443;
        p += 8;
    } else if (std::strncmp(p, "http://", 7) == 0) {
        t.tls = false;
        t.port = 80;
        p += 7;
    } else {
        return false;
    }
    const char *slash = std::strchr(p, '/');
    size_t hostlen = slash ? static_cast<size_t>(slash - p) : std::strlen(p);
    if (hostlen == 0 || hostlen >= sizeof(t.host)) return false;
    std::memcpy(t.host, p, hostlen);
    t.host[hostlen] = '\0';
    if (char *colon = std::strchr(t.host, ':')) {
        *colon = '\0';
        int port = std::atoi(colon + 1);
        if (port <= 0 || port > 65535) return false;
        t.port = static_cast<uint16_t>(port);
    }
    const char *base = slash ? slash : "";
    size_t blen = std::strlen(base);
    while (blen && base[blen - 1] == '/') blen--;
    int n = std::snprintf(t.path, sizeof(t.path), "%.*s/%s", static_cast<int>(blen), base, leaf);
    return n > 0 && n < static_cast<int>(sizeof(t.path));
}

// stream_url, or the enroll URL's origin + "/ingest" (the manager is what
// signs the board's certificate, so it is the right default address).
// Reads NVS (net_store): never call it on the push task. Its stack is in
// PSRAM, and a flash read disables the cache, which asserts in
// esp_task_stack_is_sane_cache_disabled() → panic (#117).
bool resolve_target(Target &t, const char *leaf) {
    // net_cfg_t is ~2 KB: heap, not the push task's stack
    std::unique_ptr<net_cfg_t> cfg(new (std::nothrow) net_cfg_t());
    if (!cfg || net_store_get_effective(cfg.get(), nullptr) != ESP_OK) return false;
    if (cfg->stream_url[0]) return parse_url(cfg->stream_url, t, leaf);
    char url[NET_STORE_URI_CAP];
    const char *e = cfg->enroll_url;
    const char *after = std::strstr(e, "://");
    if (!after) return false;
    const char *slash = std::strchr(after + 3, '/');
    int olen = slash ? static_cast<int>(slash - e) : static_cast<int>(std::strlen(e));
    std::snprintf(url, sizeof(url), "%.*s/ingest", olen, e);
    return parse_url(url, t, leaf);
}

bool push_once(const Target &t) {
    std::unique_ptr<cb::Transport> tx;
    if (t.tls)
        tx = std::make_unique<cb::TlsTransport>();
    else
        tx = std::make_unique<cb::IdfTransport>();
    cb::ChunkedPoster poster(*tx);
    char *auth = dev_auth_header_lines("POST", t.path);
    if (!auth) {
        publish_status("error", "sign");
        return false;
    }
    bool ok = poster.begin(t.host, t.port, t.path, "multipart/x-mixed-replace; boundary=frame", auth);
    std::free(auth);
    if (!ok) {
        publish_status("error", "connect");
        return false;
    }
    publish_status("pushing");
    ESP_LOGI(TAG, "push → %s:%u%s", t.host, static_cast<unsigned>(t.port), t.path);
    uint32_t frames = 0;
    char hdr[96];
    while (esp_timer_get_time() < s_until_us.load()) {
        uint8_t *jpg = nullptr;
        size_t len = camera_grab_jpeg_copy(&jpg);
        if (!len) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        int hn = std::snprintf(hdr, sizeof(hdr),
                               "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",
                               static_cast<unsigned>(len));
        bool sent = poster.send(hdr, hn) && poster.send(jpg, len) && poster.send("\r\n", 2);
        std::free(jpg);
        if (!sent) {
            ESP_LOGW(TAG, "push: send failed after %u frames", static_cast<unsigned>(frames));
            publish_status("error", "send");
            return false;
        }
        frames++;
        vTaskDelay(pdMS_TO_TICKS(FRAME_GAP_MS));
    }
    poster.end();
    ESP_LOGI(TAG, "push ended: %u frames, HTTP %d", static_cast<unsigned>(frames), poster.status_code());
    // the manager's answer is the only proof the push was accepted (204) —
    // 401 = CB-Sig refused, 403 = pushed as another id
    // + the start of the server's answer (its reason when it refused),
    // flattened to stay valid JSON: " → ', control chars → space
    char why[100];
    std::snprintf(why, sizeof(why), "%s", poster.response_body());
    for (char *c = why; *c; c++) {
        if (*c == '"' || *c == '\\') *c = '\'';
        else if (static_cast<unsigned char>(*c) < 0x20) *c = ' ';
    }
    char topic[64], msg[200];
    std::snprintf(topic, sizeof(topic), "%s/state/stream", mqtt_topic_base());
    std::snprintf(msg, sizeof(msg), "{\"status\":\"ended\",\"http\":%d,\"frames\":%u,\"body\":\"%s\"}",
                  poster.status_code(), static_cast<unsigned>(frames), why);
    mqtt_pub(topic, msg);
    return true;
}

void push_session() {
    const Target t = s_target;
    if (!http_server_mjpg_claim()) {
        publish_status("busy", "local /stream.mjpg is open");
    } else {
        esp_err_t pe = ESP_FAIL;
        for (int i = 0; i < 5 && pe != ESP_OK; i++) {  // a capture may hold the sensor
            pe = camera_apply_stream_profile();
            if (pe != ESP_OK) vTaskDelay(pdMS_TO_TICKS(600));
        }
        if (pe != ESP_OK) {
            publish_status("error", "profile");
        } else {
            // reconnect within the TTL after a dropped connection, with backoff
            int backoff_ms = 1000;
            while (esp_timer_get_time() < s_until_us.load()) {
                if (push_once(t)) break;
                vTaskDelay(pdMS_TO_TICKS(backoff_ms));
                backoff_ms = backoff_ms < 8000 ? backoff_ms * 2 : 8000;
            }
        }
        (void)camera_apply_capture_profile();
        http_server_mjpg_release();
    }
    publish_status("stopped");
}

void push_task(void *) {
    for (;;) {
        uint32_t seen = s_renewals.load();
        push_session();
        // A renewal that landed while this session ran saw s_running and did
        // not start a task — honour it here (else the viewer waits for the
        // next renewal, TTL/2). Only a NEW renewal: a session that ended at
        // once (busy, no-url, …) must not spin until its old deadline.
        s_running.store(false);
        if (s_renewals.load() == seen || esp_timer_get_time() >= s_until_us.load() ||
            s_running.exchange(true))
            break;
    }
    vTaskDeleteWithCaps(nullptr);
}

int ttl_of(const char *json) {
    const char *p = std::strstr(json, "\"ttl\"");
    if (!p) return 60;
    p = std::strchr(p, ':');
    int ttl = p ? std::atoi(p + 1) : 60;
    if (ttl < 5) ttl = 5;
    if (ttl > TTL_MAX_S) ttl = TTL_MAX_S;
    return ttl;
}

}  // namespace

extern "C" void stream_push_command(const char *json) {
    if (!fj_bool_true(json, "on")) {
        s_until_us.store(0);  // the task notices within one frame
        ESP_LOGI(TAG, "cmd/stream: off");
        return;
    }
    if (!dev_auth_ready()) {
        publish_status("no-cert");
        return;
    }
    if (!camera_ready()) {
        publish_status("error", "camera");
        return;
    }
    s_until_us.store(esp_timer_get_time() + static_cast<int64_t>(ttl_of(json)) * 1000000);
    s_renewals.fetch_add(1);
    if (s_running.exchange(true)) return;  // running: the deadline moved, done
    // Resolve here, on the caller's (internal-RAM) stack: it reads NVS (#117).
    if (!resolve_target(s_target, device_id())) {
        s_running.store(false);
        publish_status("no-url");
        publish_status("stopped");  // as a session that ends at once
        return;
    }
    // 8 KB stack from PSRAM, like the local MJPEG task: TLS writes + heap
    // copies, no flash-cache-disable work — so no NVS, no esp_partition, no
    // OTA writes on this task (resolve_target ran above for that reason)
    if (xTaskCreatePinnedToCoreWithCaps(push_task, "stream_push", 8192, nullptr, 4, nullptr,
                                        tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
        s_running.store(false);
        publish_status("error", "task");
    }
}

extern "C" bool stream_push_active(void) { return s_running.load(); }

extern "C" bool ingest_resolve(ingest_target_t *out, const char *leaf) {
    Target t;
    if (!out || !leaf || !resolve_target(t, leaf)) return false;
    out->tls = t.tls;
    out->port = t.port;
    std::snprintf(out->host, sizeof(out->host), "%s", t.host);
    std::snprintf(out->path, sizeof(out->path), "%s", t.path);
    return true;
}
