/* board.c — rev4 / garden board glue. See board.h. */

#include "board.h"

#include <string.h>
#include "board_detect_core.h"

#include "app_config.h"
#include "app_main_exports.h"
#include "battery.h"
#include "bq25798.h"
#include "driver/gpio.h"
#include "config.h"
#include "esp_log.h"
#include "i2c_bb.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "log_throttle.h"
#include "pins.h"
#include "power.h"
#include "pump.h"
#include "sc16is740.h"
#include "tca9534.h"

static const char *TAG = "board";

#define LINK_BAUD      115200

static int s_irq_pin = -1;
static TaskHandle_t s_irq_task;
static bool s_partial;   /* this boot's auto-detect saw some rev4/garden chips, not all */

bool board_detect_partial(void) { return s_partial; }

/* A XIAO still on its classic map (bus0 on D4/D5) plugged into a rev4
 * carrier runs bus0 over the carrier's button (D4) and shared-IRQ (D5)
 * lines and never sees the rev4 chips, which sit on D6/D7. The field unit
 * crash-looped exactly so (#174). Before settling on "classic", look at
 * D6/D7 with the bit-bang master — identity READS only (BQ25798 part number,
 * TCA9534 reset defaults), nothing is written — and report what answers. */
static bool tca_at_bb(uint8_t addr) {
    uint8_t reg = 0x02, pol = 0xAA, cfg = 0;
    bool t = i2c_bb_transmit_receive(addr, &reg, 1, &pol, 1) == ESP_OK;
    reg = 0x03;
    return t && i2c_bb_transmit_receive(addr, &reg, 1, &cfg, 1) == ESP_OK &&
           bd_is_tca9534(pol, cfg);
}

static bool rev4_pads_have(bool *bq, bool *tca20, bool *tca21) {
    *bq = *tca20 = *tca21 = false;
    char v6[24] = "none", v7[24] = "none";
    (void)app_config_value_str("pin_d6", v6, sizeof(v6));
    (void)app_config_value_str("pin_d7", v7, sizeof(v7));
    if (!bd_should_look(app_config_pin_for_first("i2c0_sda") == I2C1_SDA_PIN,
                        strcmp(v6, "none") != 0, strcmp(v7, "none") != 0))
        return false;   /* bus0 is there already, or the pads are in use */
    if (i2c_bb_init(I2C1_SDA_PIN, I2C1_SCL_PIN) != ESP_OK)
        return false;
    uint8_t reg = 0x48, part = 0;   /* BQ25798 REG48: PN[5:3] = 3 */
    *bq = i2c_bb_transmit_receive(BQ25798_ADDR, &reg, 1, &part, 1) == ESP_OK &&
          bd_is_bq25798(part);
    *tca20 = tca_at_bb(BD_TCA_ADDR);
    *tca21 = tca_at_bb(BD_TCA_ADDR_R44);
    i2c_bb_release();   /* D6/D7 may be a classic board's buzzer / LED (review) */
    return *bq || *tca20 || *tca21;
}

void board_detect(void) {
    if (app_config_board() != APP_BOARD_AUTO)
        return;
    /* Identity reads, not address ACKs: part number (BQ25798), a scratch
     * register echo (SC16IS740), reset-default registers (TCA9534). */
    bool tca20 = tca9534_probe(TCA9534_ADDR) == ESP_OK;
    bool tca21 = tca9534_probe(TCA9534_ADDR_R44) == ESP_OK;
    bool bq = bq25798_init() == ESP_OK;
    bool uart = sc16is740_init(LINK_BAUD) == ESP_OK;
    const char *board = bd_main(tca20, tca21, bq, uart, &s_partial);
    if (!board) {
        if (s_partial) {
            ESP_LOGW(TAG, "board auto-detect: partial match (TCA9534 0x20 %d / 0x21 %d, "
                          "BQ25798 %d, SC16IS740 %d) — set `board` by hand",
                     tca20, tca21, bq, uart);
            return;
        }
        bool bq6 = false, tca6 = false, tca6r = false;
        if (rev4_pads_have(&bq6, &tca6, &tca6r)) {
            board = bd_rev4_pads(bq6, tca6, tca6r);
            if (board) {
                ESP_LOGW(TAG, "board auto-detect: %s chips on D6/D7 while bus0 runs on "
                              "the classic pads — switching to the %s preset", board, board);
            } else {
                ESP_LOGW(TAG, "board auto-detect: on D6/D7 BQ25798 %d, TCA9534 0x20 %d / "
                              "0x21 %d — not a sure rev4 match, set `board` by hand",
                         bq6, tca6, tca6r);
                return;
            }
        } else {
            ESP_LOGI(TAG, "board auto-detect: no rev4/garden chips — classic wiring");
            return;
        }
    }
    if (app_config_set_from_string("board", board) != ESP_OK) {
        ESP_LOGE(TAG, "board auto-detect: storing board=%s failed", board);
        return;
    }
    ESP_LOGW(TAG, "board auto-detect: %s — pin preset stored, rebooting onto it", board);
    vTaskDelay(pdMS_TO_TICKS(200));   /* let the log line out */
    esp_restart();
}

/* ── shared IRQ (rev4 D5) ─────────────────────────────────────────────── */

/* Every falling edge on the shared line, counted in the ISR: a BQ25798
 * STAT change pulses it 256 µs, so an INT storm shows without any I²C
 * traffic (#211, hw 5239). With bus0_quiet the SC16/TCA stay quiet. */
static volatile uint32_t s_irq_edges;
uint32_t board_irq_edges(void) { return s_irq_edges; }

static void IRAM_ATTR irq_isr(void *arg) {
    (void)arg;
    s_irq_edges++;
    BaseType_t woken = pdFALSE;
    if (s_irq_task)
        vTaskNotifyGiveFromISR(s_irq_task, &woken);
    portYIELD_FROM_ISR(woken);
}

/* Poll every source: the line is open-drain and stays low until each one
 * is cleared. The BQ25798 only pulses (256 µs), the SC16IS740 and TCA9534
 * hold it. A line still low after servicing = a source we can't clear
 * (TCA input floating with JP4 bridged): back off instead of spinning. */
static void irq_task(void *arg) {
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (int round = 0;; round++) {
            bq25798_service_irq();
            sc16is740_service_irq();
            pins_irq();   /* expanders with xpK_irq: refresh their input cache (clears ~INT) */
            if (gpio_get_level((gpio_num_t)s_irq_pin))
                break;
            if (round >= 5) {
                LOG_THROTTLED_W(TAG, 600000, "shared IRQ stuck low after servicing every "
                                             "source (JP4 bridged with floating EXT inputs?)");
                vTaskDelay(pdMS_TO_TICKS(10000));
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

static void irq_start(void) {
    s_irq_pin = app_config_pin_for_first("irq");
    if (s_irq_pin < 0) {
        ESP_LOGW(TAG, "no pad mapped to \"irq\" — charger/bridge events only polled");
        return;
    }
    /* Board pull-up (10 k) only; the internal one would stack on it. */
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << s_irq_pin,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    esp_err_t e = gpio_config(&cfg);
    if (e == ESP_OK) {
        e = gpio_install_isr_service(0);
        if (e == ESP_ERR_INVALID_STATE)
            e = ESP_OK;
    }
    if (e == ESP_OK &&
        xTaskCreatePinnedToCore(irq_task, "board_irq", 3072, NULL, 3, &s_irq_task, 0) != pdPASS)
        e = ESP_ERR_NO_MEM;
    if (e == ESP_OK)
        e = gpio_isr_handler_add((gpio_num_t)s_irq_pin, irq_isr, NULL);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "shared IRQ on GPIO%d: %s — events only polled", s_irq_pin,
                 esp_err_to_name(e));
        return;
    }
    ESP_LOGI(TAG, "shared IRQ armed on GPIO%d", s_irq_pin);
    if (!gpio_get_level((gpio_num_t)s_irq_pin))
        xTaskNotifyGive(s_irq_task);   /* already low at boot: service it now */
}

/* ── radio supply (rev4: power.<mc_pwr>, TCA P7 in the preset) ─────────── */

/* The rail's hooks (PINMAP_V2 §6.4, REV4_PORT.md §4): the bridge TX must not
 * idle high into an unpowered nRF (it back-powers it through R28), so the
 * UART break goes on before the rail goes off and comes off 50 ms after it is
 * back. init: a reset is not a switch — after a wake with the rail off, the
 * break is re-asserted first (mc_link does it again after its bridge init,
 * which clears it). Modes, cmd/power and hibernate are the rail's (power.c);
 * `radio_power` / `cmd/radio` are gone. */
static void radio_pre_off(int ch) {
    (void)ch;
    (void)sc16is740_set_break(true);
}
static void radio_post_on(int ch) {
    (void)ch;
    vTaskDelay(pdMS_TO_TICKS(50));
    (void)sc16is740_set_break(false);
}
static void radio_init(int ch, bool on) {
    if (!on) (void)sc16is740_set_break(true);
    ESP_LOGI(TAG, "radio supply on power.%d: %s", ch, on ? "on" : "off (TX held in break)");
}
static const power_hooks_t RADIO_HOOKS = {radio_pre_off, radio_post_on, radio_init};

bool board_radio_is_off(void) {
    int r = (int)app_config_get_int("mc_pwr");
    return r > 0 && power_mapped(r) && !power_is_on(r);
}

void board_before_sleep(void) {
    /* Garden: no pump may run through the sleep — the expander would hold
     * it on for all of ds_sleep_s (#88). */
    if (!pump_safe_off())   /* no-op without a mapped pump */
        ESP_LOGE(TAG, "hibernate: pump-off write FAILED (expander not answering)");
    /* rev4 radio: its rail's mode decides (power_before_sleep). */
}

/* ── init + tick ──────────────────────────────────────────────────────── */

esp_err_t board_init(void) {
    int b = app_config_board();
    int mc = (int)app_config_get_int("mc_pwr");
    if (mc > 0)
        (void)power_register_hooks(mc, &RADIO_HOOKS);
    if (app_board_is_rev4(b)) {
        if (bq25798_init() != ESP_OK)
            ESP_LOGW(TAG, "rev4: BQ25798 missing — no charger control/telemetry; "
                          "the chip keeps its power-on defaults (1 A, MPPT off)");
        irq_start();
    }
    /* Garden pumps: pins_init already drove every pump slot off (§3.5 rule 1)
     * before this, and the pin layer retries an expander that isn't proven. */
    return ESP_OK;
}

void board_tick(void) {
    int b = app_config_board();
    if (!app_board_is_rev4(b))
        return;
    if (bq25798_ready())
        (void)bq25798_poll();
    else
        (void)bq25798_init();
}
