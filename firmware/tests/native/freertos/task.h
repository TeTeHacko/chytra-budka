/* Native-test shim — the host test runs on one thread, so "the current task"
 * is a fixed non-NULL handle. */
#pragma once

#include "freertos/FreeRTOS.h"

static inline TaskHandle_t xTaskGetCurrentTaskHandle(void) { return (TaskHandle_t)1; }
