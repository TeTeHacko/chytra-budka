/* i2c_inventory.h — retained <id>/diag/i2c (#176). See i2c_inventory.c. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Main loop, sensor tick: rebuild, publish when changed / after a reconnect. */
void i2c_inventory_tick(void);

/* Publish at the next tick even if unchanged (cmd/i2c_rescan). */
void i2c_inventory_force(void);

#ifdef __cplusplus
}
#endif
