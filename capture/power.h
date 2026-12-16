// Sleep policy. Pure C, host-tested. The caller feeds events and asks whether
// to go to sleep; what "sleep" means is board code (radio off, slow poll,
// wake on Start).
#ifndef POWER_H
#define POWER_H

#include <stdbool.h>
#include <stdint.h>

#define POWER_UNLINKED_SLEEP_MS  (5u * 60u * 1000u)    // no receiver (console off)
#define POWER_IDLE_SLEEP_MS      (20u * 60u * 1000u)   // linked, nobody touching it

typedef enum {
    POWER_STAY_AWAKE,
    POWER_SLEEP_UNLINKED,
    POWER_SLEEP_IDLE,
    POWER_SLEEP_BATTERY,
} power_verdict_t;

typedef struct {
    uint32_t last_link_ms;      // last time a receiver was linked
    uint32_t last_input_ms;     // last controller input change
} power_t;

void power_init(power_t *p, uint32_t now_ms);
void power_note_link(power_t *p, uint32_t now_ms);
void power_note_input(power_t *p, uint32_t now_ms);
power_verdict_t power_check(const power_t *p, uint32_t now_ms, bool linked,
                            bool battery_critical, bool external_power);

#endif
