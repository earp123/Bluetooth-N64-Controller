// Battery state from VSYS samples: filtering, 1S LiPo percentage, low and
// critical flags with hysteresis. Pure C, host-tested.
#ifndef BATTERY_H
#define BATTERY_H

#include <stdbool.h>
#include <stdint.h>

#define BATTERY_LOW_MV        3450   // flag "low" below this ...
#define BATTERY_LOW_CLEAR_MV  3550   // ... clear it above this
#define BATTERY_CRIT_MV       3300   // go to sleep below this
#define BATTERY_WAKE_MIN_MV   3450   // refuse to wake from sleep below this

typedef struct {
    uint16_t mv;        // filtered
    uint8_t  percent;
    bool     low;
    bool     critical;
    bool     primed;
} battery_t;

uint8_t battery_percent(uint16_t mv);
void    battery_init(battery_t *b);
void    battery_sample(battery_t *b, uint16_t mv);

#endif
