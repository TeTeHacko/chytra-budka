/* factory_reset.c — see factory_reset.h. */
#include "factory_reset.h"

#include "boot_journal.h"

#include "app_config.h"
#include "auth_store.h"
#include "ble_store.h"
#include "esp_log.h"
#include "net_store.h"
#include "tls_store.h"
#include "wifi_store.h"

static const char *TAG = "factory";

void factory_reset_wipe(uint8_t source) {
    ESP_LOGW(TAG, "factory reset by %s — wiping config, TLS, broker, BLE allowlist, login, WiFi",
             bj_wipe_name(source));
    boot_journal_mark_wipe(source);   /* `bootj` survives the wipe (#178) */
    app_config_reset_defaults();
    tls_store_erase();
    net_store_erase();
    ble_store_erase();
    auth_store_erase();
    wifi_store_erase();   /* last: see factory_reset.h */
}
