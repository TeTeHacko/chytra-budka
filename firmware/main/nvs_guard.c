/* Guard: no NVS from a task whose stack is in PSRAM (#117).
 *
 * A flash read or write disables the cache, and IDF then asserts that the
 * running task's stack is in internal RAM (esp_task_stack_is_sane_cache_
 * disabled). A PSRAM-stack task that opens NVS panics, but only once the
 * key exists: NVS answers a missing key from its RAM hash list without
 * touching flash, so the bug can hide on a bench and fire in the field
 * (#117: stream_push read net_store). Every NVS access in this firmware
 * opens a handle first, so the check sits on nvs_open
 * (-Wl,--wrap=nvs_open, CMakeLists.txt). A bench build (debug endpoints
 * on) aborts at once so HIL catches it; other builds log an error, which
 * also reaches GlitchTip. */
#include <stdlib.h>

#include "esp_log.h"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"

esp_err_t __real_nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out);

esp_err_t __wrap_nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out) {
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING &&
        esp_ptr_external_ram(xTaskGetStackStart(NULL))) {
        ESP_LOGE("nvs_guard", "nvs_open(\"%s\") on task \"%s\", whose stack is in PSRAM — "
                              "a flash access here panics (#117)",
                 ns ? ns : "?", pcTaskGetName(NULL));
#if CONFIG_CHYTRA_BUDKA_DEBUG_ENDPOINTS
        abort();
#endif
    }
    return __real_nvs_open(ns, mode, out);
}
