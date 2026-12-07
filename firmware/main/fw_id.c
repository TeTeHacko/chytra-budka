/* fw_id.c — print the FW-ID line once on UART0 TX at boot (#238, fw_id.h). */
#include "fw_id.h"

#include "app_config.h"
#include "driver/uart.h"
#include "esp_app_desc.h"
#include "esp_log.h"

#define FW_ID_UART   UART_NUM_0
#define FW_ID_TX_GPIO 43   /* XIAO D6 = U0TXD, its reset function anyway */

static const char *TAG = "fw_id";

void fw_id_emit(void) {
    char line[FW_ID_LINE_MAX];
    size_t n = fw_id_format(line, sizeof line, esp_app_get_description()->version,
                            app_config_board_label(app_config_board()));
    if (!n) return;

    const uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    /* tx buffer 0: the ≤56-byte line goes straight into the 128-byte FIFO.
     * RX is left untouched (UART_PIN_NO_CHANGE) — nothing is read. */
    esp_err_t e = uart_driver_install(FW_ID_UART, UART_HW_FIFO_LEN(FW_ID_UART) * 2, 0, 0, NULL, 0);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "uart0 install: %s — no FW-ID line", esp_err_to_name(e));
        return;
    }
    if (uart_param_config(FW_ID_UART, &cfg) == ESP_OK &&
        uart_set_pin(FW_ID_UART, FW_ID_TX_GPIO, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE,
                     UART_PIN_NO_CHANGE) == ESP_OK) {
        uart_write_bytes(FW_ID_UART, line, n);
        /* ~5 ms at 115200; the pin layer must not take D6 mid-byte */
        uart_wait_tx_done(FW_ID_UART, pdMS_TO_TICKS(50));
    }
    /* Releases the driver; GPIO43 stays U0TXD idling high (its reset state)
     * until pins_init() gives D6 its mapped function. */
    uart_driver_delete(FW_ID_UART);
    line[n - 2] = '\0';
    ESP_LOGI(TAG, "uart0: %s", line);
}
