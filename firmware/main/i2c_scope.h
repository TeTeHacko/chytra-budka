/* i2c_scope.h — ADC-sampled SDA trace of bus0 transfers. See i2c_scope.c. */
#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*i2c_scope_emit_fn)(void *ctx, const char *s, int len);

void i2c_scope_set_gpio_mode(int m);
esp_err_t i2c_scope_run(int addr, int hz, int n, i2c_scope_emit_fn emit, void *ctx);

#ifdef __cplusplus
}
#endif
