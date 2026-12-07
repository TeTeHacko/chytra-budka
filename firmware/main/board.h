/* board.h — per-PCB glue for the rev4 all-in-one and the garden board.
 *
 * The classic boards (field ex02, bench) have none of this hardware and
 * every call is a cheap no-op there. See firmware/REV4_PORT.md and
 * firmware/hw/garden/PLAN.md for what each board carries.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* While `board` is still `auto`: look for the board's chips on bus0 by
 * their identity registers (rev4 = BQ25798 + SC16IS740 + TCA9534, garden
 * = TCA9534 alone). A hit stores the board, writes its pin preset and
 * REBOOTS so every module comes up on the new pin map — call it before
 * any pin-map consumer is initialised. Nothing found → stays `auto`. */
void board_detect(void);
/* True when this boot's auto-detect found some rev4/garden chips but not all —
 * typically a rev4 on XIAO USB only (no BQ25798). The pin map is then still
 * the classic default, which on rev4 puts the buzzer on the shared IRQ pad
 * (d5): drivers that would toggle a pad on a guess hold off (#57). */
bool board_detect_partial(void);

/* Bring up the board's own chips: rev4 = TCA9534 (radio power), BQ25798,
 * shared-IRQ service; garden = TCA9534. Call after cb_sensors_init(). */
esp_err_t board_init(void);

/* 10 s housekeeping from the main loop's sensor tick: charger poll +
 * self-heal, late detection of a chip that was absent at boot. */
void board_tick(void);

/* Falling edges seen on the shared IRQ line (rev4 D5) since boot (#211). */
uint32_t board_irq_edges(void);

/* True while the MeshCore radio's supply rail (`mc_pwr`) is mapped and off. */
bool board_radio_is_off(void);

/* Right before deep sleep (cb_ds.c): garden pumps off. Rails, including the
 * rev4 radio supply, are power_before_sleep()'s. */
void board_before_sleep(void);

#ifdef __cplusplus
}
#endif
