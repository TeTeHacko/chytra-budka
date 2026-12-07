idf_component_register(
    SRCS
        "main.cpp"
        "app_config.c"
        "dev_auth.c"
        "device_id.c"
        "diag.c"
        "wifi_mgr.c"
        "mqtt.c" "mqtt_sync.c"
        "stream_push.cpp"
        "coredump_push.cpp" "nvs_guard.c"
        "http_server.c"
        "dns_hijack.c"
        "i18n.c"
        "i2c_bus.c"
        "i2c_bb.c"
        "i2c_xport.c"
        "i2c_scope.c"
        "battery.c"
        "max17048.c"
        "sht41.c"
        "ina226.c"
        "ina_fast.c"
        "pinmap_guard.c" "boot_journal.c" "boot_journal_core.c" "log_ring.c" "i2c_inventory.c"
        "bmp388.c"
        "bmp280_comp.c"
        "spl07.c"
        "spl07_comp.c"
        "bq25798.c"
        "sc16is740.c"
        "tca9534.c"
        "board.c"
        "fw_id.c"
        "pinmap.c"
        "pinio.c"
        "pins.c"
        "pump.c"
        "sensors.c"
        "oled.c"
        "audio.cpp"
        "camera.c"
        "photo_queue.c"
        "jpeg_stamp.c"
        "exif_read.c"
        "sd_storage.c"
        "sd_layout.c"
        "knob_desc.c"
        "ble_parse.c"
        "ble.c"
        "ble_store.c"
        "factory_reset.c"
        "power.c"
        "power_model.c"
        "water_model.c"
        "ota.c"
        "ota_version.c"
        "ota_diag.c"
        "aes_bounce.c"
        "pir.c"
        "reed.c"
        "sonar.c"
        "soil.c"
        "uart_servo.c"
        "mc_link.c"
        "speaker.c"
        "pcm.c"
        "audiofx.c"
        "melody.c"
        "glitchtip.c"
        "status_led.c"
        "tls_enroll.c"
        "tls_store.c"
        "wifi_store.c"
        "net_store.c"
        "nvs_boot.c"
        "flat_json.c"
        "auth_store.c"
        "web_token.c"
        "cb_pm.c"
        "cb_ds.c"
        "cb_mdns.c"
    INCLUDE_DIRS
        "."
    REQUIRES
        cb_core
        nvs_flash
        esp_wifi
        esp_event
        esp_netif
        esp_http_client
        esp_http_server
        esp_https_ota
        esp_https_server
        app_update
        espcoredump
        espressif__mqtt
        driver
        esp_adc
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_sdmmc
        esp_driver_ledc
        esp_driver_tsens
        esp_driver_uart
        fatfs
        sdmmc
        vfs
        espressif__esp32-camera
        mbedtls
    PRIV_REQUIRES
        efuse
        nvs_sec_provider
        spi_flash
        esp_timer
        esp_pm
        bt
        esp_coex
        espressif__mdns
    EMBED_FILES
        # SMB "coin" SFX — 16-bit/16 kHz mono s16le PCM (from smb_coin.wav),
        # streamed by pcm.c over I2S PDM TX. Symbols: _binary_coin_pcm_{start,end}.
        "coin.pcm"
        # Web favicon (binary .ico), the manager's file — one brand for both
        # UIs (#90). Served by /favicon.ico. Symbols: _binary_favicon_ico_{start,end}.
        "../../server/manager/web/public/favicon.ico"
    EMBED_TXTFILES
        # Primary budka sub-CA cert (PEM) — the broker trust anchor (mqtt.c).
        # NUL-terminated by EMBED_TXTFILES so mbedtls_x509_crt_parse can
        # consume it directly. Refresh on sub-CA rotation (every ~10 y) by
        # re-running budka_ca.yml in the Ansible repo and copying the
        # resulting ssl/sub_ca_budka.pem here.
        "budka_sub_ca.pem"
        # rfa root CA cert (public; ssl/internal-root-ca.pem in the Ansible repo).
        # Trust anchor for issued leaves: any "Chytra Budka Sub-CA*" under it
        # is accepted, so a sub-CA for a new network needs no OTA.
        "rfa_root_ca.pem"
        # The boot-screen logo's mark (house + camera + bird, no lettering) in
        # every page header — the manager's file, so both UIs carry the same one
        # (#90). NUL-terminated (EMBED_TXTFILES) so it serves with
        # HTTPD_RESP_USE_STRLEN. Fill is a fixed light colour (dark-only UI)
        # since currentColor can't cascade into an <img>-referenced SVG.
        # Symbol: _binary_logo_svg_start.
        "../../server/manager/web/src/logo.svg"
        # The palette + header/nav/button chrome shared with the manager UI
        # (#72/#76); first part of /style.css. It lives with the manager because
        # the manager's Docker build context is server/manager. Symbol:
        # _binary_tokens_css_start (NUL-terminated).
        "../../server/manager/web/src/tokens.css"
)
# i2c_bus.c clears a stale flag in IDF's I2C master bus struct after every
# bus0 transaction (#174: StoreProhibited in the I2C ISR after a failed
# read); the struct lives in the driver's private header.
idf_component_get_property(cb_i2c_dir esp_driver_i2c COMPONENT_DIR)
idf_component_get_property(cb_ringbuf_dir esp_ringbuf COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${cb_i2c_dir}" "${cb_ringbuf_dir}/include")

target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=nvs_open")
# aes_bounce.c (#120): hardware-AES DMA bounce from a static buffer.
# -u: libmain is scanned before mbedtls, so pull the wrapper in explicitly.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_aes_process_dma"
                      "-u __wrap_esp_aes_process_dma")
