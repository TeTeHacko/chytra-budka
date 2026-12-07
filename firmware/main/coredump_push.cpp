// coredump_push.cpp — see coredump_push.h (#214).
#include "coredump_push.h"
#include "coredump_push_core.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "cb/transport.h"
#include "dev_auth.h"
#include "device_id.h"
#include "diag.h"
#include "esp_core_dump.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt.h"
#include "stream_push.h"
#include "transport_idf.h"
#include "transport_tls.h"

extern "C" {
void mqtt_pub_state(const char *topic, const char *value);  // mqtt.c, retained
}

namespace {

const char *TAG = "coredump_push";

constexpr size_t CDP_MAX_BYTES = 64 * 1024;   // the manager refuses more
constexpr int64_t CDP_DEADLINE_S = 60;    // the upload itself
constexpr int64_t CDP_ANSWER_S = 150;     // the manager decodes + reports before answering

std::atomic<bool> s_running{false};

struct Job {
    ingest_target_t t;
    uint8_t *buf;   // PSRAM copy of the dump
    size_t len;
    char sha[24];
    char crc[12];
};

void status(const char *st, int http = 0, size_t bytes = 0) {
    char topic[80], msg[96];
    std::snprintf(topic, sizeof(topic), "%s/diag/coredump_send", mqtt_topic_base());
    std::snprintf(msg, sizeof(msg), "{\"status\":\"%s\",\"http\":%d,\"bytes\":%u}", st, http,
                  static_cast<unsigned>(bytes));
    mqtt_pub_state(topic, msg);
    ESP_LOGI(TAG, "%s", msg);
}

// PSRAM stack: network + PSRAM buffer only. No flash access on this task
// (a flash read disables the cache, which asserts on a PSRAM stack, #117) —
// the dump was copied before the task started.
void push_task(void *arg) {
    std::unique_ptr<Job> job(static_cast<Job *>(arg));
    const int64_t deadline = esp_timer_get_time() + CDP_DEADLINE_S * 1000000;
    std::unique_ptr<cb::Transport> tx;
    if (job->t.tls)
        tx = std::make_unique<cb::TlsTransport>();
    else
        tx = std::make_unique<cb::IdfTransport>();
    const char *result = "connect";
    int http = 0;
    size_t sent = 0;
    char *auth = dev_auth_header_lines("POST", job->t.path);
    // CB-Sig carries the device cert + CA in base64 (a few KB): size the
    // head from it, not a fixed buffer (a 640 B one failed every sign).
    size_t cap = auth ? cdp_head_cap(auth) : 0;
    char *head = cap ? static_cast<char *>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM)) : nullptr;
    int hn = head ? cdp_head(head, cap, job->t.host, job->t.path, auth, job->sha, job->crc,
                             job->len)
                  : -1;
    std::free(auth);
    if (!auth) {
        result = "no-cert";   // signing failed: no cert, or the clock isn't set yet
    } else if (hn <= 0) {
        result = "nomem";
    } else if (tx->connect(job->t.host, job->t.port) && tx->write(head, hn) == hn) {
        status("sending", 0, 0);
        auto send = [](void *p, const uint8_t *b, size_t n) {
            return static_cast<cb::Transport *>(p)->write(b, n) == static_cast<int>(n);
        };
        auto now = []() -> int64_t { return esp_timer_get_time(); };
        cdp_result_t r = cdp_send_all(send, tx.get(), job->buf, job->len, now, deadline, &sent);
        result = r == CDP_TIMEOUT ? "timeout" : "io";
        if (r == CDP_SENT_ALL) {
            // The manager decodes + reports inside the request: up to ~2 min.
            char resp[160];
            size_t got = 0;
            const int64_t answer_by = esp_timer_get_time() + CDP_ANSWER_S * 1000000;
            resp[0] = '\0';
            result = "timeout";
            while (esp_timer_get_time() < answer_by && got < sizeof(resp) - 1) {
                int n = tx->read(resp + got, sizeof(resp) - 1 - got);
                if (n < 0) {
                    result = "io";
                    break;
                }
                got += static_cast<size_t>(n);
                resp[got] = '\0';
                if ((http = cdp_status(resp)) != 0) {
                    result = (http >= 200 && http < 300) ? "sent" : "http";
                    break;
                }
                if (n == 0) vTaskDelay(pdMS_TO_TICKS(200));
            }
        }
    }
    tx->close();
    heap_caps_free(head);
    // A partial or refused upload changes nothing on the board: the dump is
    // only ever erased by an explicit {"erase":true}.
    status(result, http, sent);
    heap_caps_free(job->buf);
    job.reset();
    s_running.store(false);
    vTaskDeleteWithCaps(nullptr);
}

}  // namespace

extern "C" void coredump_push_command(void) {
    if (s_running.load()) {
        status("busy");
        return;
    }
    if (stream_push_active()) {
        status("busy");   // one TLS upload at a time (RAM, the weak link)
        return;
    }
    if (!dev_auth_ready()) {
        status("no-cert");
        return;
    }
    size_t addr = 0, size = 0;
    if (esp_core_dump_image_get(&addr, &size) != ESP_OK || size == 0) {
        status("none");
        return;
    }
    if (size > CDP_MAX_BYTES) {
        status("too-big", 0, size);
        return;
    }
    std::unique_ptr<Job> job(new (std::nothrow) Job());
    if (!job) {
        status("nomem");
        return;
    }
    if (!diag_coredump_id(job->sha, sizeof(job->sha), job->crc, sizeof(job->crc))) {
        status("none");
        return;
    }
    // NVS + flash reads here, on the caller's internal-RAM stack (#117).
    char leaf[48];
    std::snprintf(leaf, sizeof(leaf), "%s/coredump", device_id());
    if (!ingest_resolve(&job->t, leaf)) {
        status("no-url");
        return;
    }
    job->buf = static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM));
    if (!job->buf) {
        status("nomem", 0, size);
        return;
    }
    for (size_t off = 0; off < size; off += CDP_CHUNK) {
        size_t n = size - off < CDP_CHUNK ? size - off : CDP_CHUNK;
        if (esp_flash_read(nullptr, job->buf + off, addr + off, n) != ESP_OK) {
            heap_caps_free(job->buf);
            status("io", 0, off);
            return;
        }
    }
    job->len = size;
    if (s_running.exchange(true)) {
        heap_caps_free(job->buf);
        status("busy");
        return;
    }
    Job *raw = job.release();
    if (xTaskCreatePinnedToCoreWithCaps(push_task, "cd_push", 8192, raw, 4, nullptr,
                                        tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
        heap_caps_free(raw->buf);
        delete raw;
        s_running.store(false);
        status("nomem");
    }
}
