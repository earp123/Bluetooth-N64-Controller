#include "battery.h"

#include <string.h>

// 1S LiPo resting-voltage curve under light load, mV -> %.
static const uint16_t curve_mv[]  = { 3300, 3600, 3700, 3750, 3800, 3900, 4000, 4100, 4200 };
static const uint8_t  curve_pct[] = {    0,    5,   15,   25,   40,   60,   75,   90,  100 };
#define CURVE_N (sizeof(curve_mv) / sizeof(curve_mv[0]))

uint8_t battery_percent(uint16_t mv) {
    if (mv <= curve_mv[0]) return 0;
    for (unsigned i = 1; i < CURVE_N; i++) {
        if (mv <= curve_mv[i]) {
            uint32_t span = (uint32_t)(curve_mv[i] - curve_mv[i - 1]);
            uint32_t frac = (uint32_t)(curve_pct[i] - curve_pct[i - 1]) * (uint32_t)(mv - curve_mv[i - 1]);
            return (uint8_t)(curve_pct[i - 1] + frac / span);
        }
    }
    return 100;
}

void battery_init(battery_t *b) {
    memset(b, 0, sizeof(*b));
}

void battery_sample(battery_t *b, uint16_t mv) {
    if (!b->primed) {
        b->mv = mv;
        b->primed = true;
    } else {
        // EMA, alpha = 1/4: radio TX bursts sag the cell, don't chase them
        b->mv = (uint16_t)(((uint32_t)b->mv * 3u + mv + 2u) / 4u);
    }
    b->percent = battery_percent(b->mv);
    if (b->mv < BATTERY_LOW_MV) b->low = true;
    else if (b->mv > BATTERY_LOW_CLEAR_MV) b->low = false;
    b->critical = b->mv < BATTERY_CRIT_MV;
}
