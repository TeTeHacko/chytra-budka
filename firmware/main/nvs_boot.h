/* nvs_boot.h — NVS init with opt-in encryption (#31 step 5).
 *
 * NVS holds everything secret the board has (WiFi PSK, the enrollment TLS
 * key, the web login, the GlitchTip DSN). Encryption uses the HMAC eFuse
 * scheme: an HMAC key burned into eFuse BLOCK_KEY<CONFIG_NVS_SEC_HMAC_EFUSE_KEY_ID>
 * derives the XTS keys at runtime, so it needs neither Flash Encryption nor a
 * new bootloader and can be switched on over OTA + MQTT.
 *
 * Burning the key is irreversible, so the image never does it on its own:
 * nvs_boot_request_encrypt() (cmd/nvs_encrypt) sets a flag in plaintext NVS
 * and the next boot migrates — snapshot every entry, burn the key, erase the
 * partition, write everything back encrypted. A boot interrupted after the
 * burn finds the plaintext flag still on flash and resumes. */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Replaces nvs_flash_init() in app_main. Never burns anything unless a
 * migration was requested. */
esp_err_t nvs_boot_init(void);

/* "plain", "encrypted" or "error" (migration failed, NVS left plaintext). */
const char *nvs_boot_state(void);

/* Purpose of eFuse key block i (0..5), esp_efuse_purpose_t as int — lets the
 * operator check that the configured block is free before requesting. */
int nvs_boot_key_purpose(int i);

/* Ask for encryption on the next boot. ESP_ERR_INVALID_STATE when NVS is
 * already encrypted. The caller reboots. */
esp_err_t nvs_boot_request_encrypt(void);

#ifdef __cplusplus
}
#endif
