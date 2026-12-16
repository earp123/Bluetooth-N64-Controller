#include "power.h"

void power_init(power_t *p, uint32_t now_ms) {
    p->last_link_ms = now_ms;
    p->last_input_ms = now_ms;
}

void power_note_link(power_t *p, uint32_t now_ms)  { p->last_link_ms = now_ms; }
void power_note_input(power_t *p, uint32_t now_ms) { p->last_input_ms = now_ms; }

power_verdict_t power_check(const power_t *p, uint32_t now_ms, bool linked,
                            bool battery_critical, bool external_power) {
    if (external_power) return POWER_STAY_AWAKE;
    if (battery_critical) return POWER_SLEEP_BATTERY;
    if (!linked && (uint32_t)(now_ms - p->last_link_ms) >= POWER_UNLINKED_SLEEP_MS) return POWER_SLEEP_UNLINKED;
    if (linked && (uint32_t)(now_ms - p->last_input_ms) >= POWER_IDLE_SLEEP_MS) return POWER_SLEEP_IDLE;
    return POWER_STAY_AWAKE;
}
