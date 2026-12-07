/* cb_mdns.c — see cb_mdns.h.
 *
 * Why a knob, default off (#152): at home the boards resolve as cb-<id>.lan
 * through DHCP DNS, and the manager + MQTT cover remote use. mDNS only helps
 * on a network without local DNS (a phone hotspot, someone else's Wi-Fi). It
 * costs a task, multicast wake-ups that work against the power modes, and
 * memory (in PSRAM here, sdkconfig.defaults). The TLS certificate already
 * carries cb-<id>.local as a SAN, so https://cb-<id>.local verifies. */
#include "cb_mdns.h"

#include <stdbool.h>
#include <stdio.h>

#include "app_config.h"
#include "device_id.h"
#include "esp_log.h"
#include "mdns.h"
#include "wifi_mgr.h"

static const char *TAG = "mdns";
static bool s_up;
static int s_backoff;   /* sensor ticks (10 s) to wait after a failed start */

void cb_mdns_tick(void) {
    bool want = app_config_get_bool("mdns_enabled");
    if (s_backoff > 0) {
        s_backoff--;
        return;
    }
    if (want && !s_up && wifi_mgr_is_connected()) {
        esp_err_t e = mdns_init();
        if (e == ESP_OK) e = mdns_hostname_set(device_id());
        if (e == ESP_OK) {
            char inst[48];
            snprintf(inst, sizeof(inst), "Chytra budka %s", device_id_suffix());
            (void)mdns_instance_name_set(inst);
            e = mdns_service_add(NULL, "_https", "_tcp", 443, NULL, 0);
        }
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "mDNS start failed: %s", esp_err_to_name(e));
            mdns_free();
            s_backoff = 6;   /* 6 ticks of 10 s: try again in a minute */
            return;
        }
        s_up = true;
        ESP_LOGI(TAG, "answering as %s.local (_https._tcp 443)", device_id());
    } else if (!want && s_up) {
        mdns_free();
        s_up = false;
        ESP_LOGI(TAG, "mDNS off");
    }
}
