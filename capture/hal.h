// Board hardware the application uses, behind one small interface so a custom
// board only touches boards/<name>.h (and this file's .c if it needs to).
#ifndef HAL_H
#define HAL_H

#include <stdbool.h>
#include <stdint.h>

void     hal_init(bool radio_up);      // radio_up: CYW43 is initialised (LED/VBUS/VSYS go through it)
void     hal_led(bool on);
uint16_t hal_vsys_mv(void);            // 0 if the board has no battery sense
bool     hal_external_power(void);
void     hal_controller_power(bool on);
void     hal_power_off(void);          // true power-off if the board has a latch; returns otherwise

#endif
