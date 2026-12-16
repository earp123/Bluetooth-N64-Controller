// Controller task: owns the Joybus bus and the controller state machine.
// Runs on core 1 (the bus timing must not share a core with the radio stack).
// Core 0 reads snapshots and posts requests; everything crossing cores goes
// through a spinlock-protected copy.
#ifndef CTRL_TASK_H
#define CTRL_TASK_H

#include <stdbool.h>
#include <stdint.h>
#include "controller.h"

typedef struct {
    bool        present;
    n64_state_t state;
    pak_type_t  pak;
    bool        rumble_on;
    uint32_t    xfers, xfers_ok, xfers_bad, crc_errors, unplug_events;
    uint32_t    seq;        // bumps whenever present/state/pak/rumble_on changes
} ctrl_snapshot_t;

void ctrl_task_start(unsigned pin);              // launches core 1
void ctrl_task_snapshot(ctrl_snapshot_t *out);
void ctrl_task_set_rumble(bool on);
void ctrl_task_set_period_ms(uint32_t ms);       // poll period (2 linked / 20 idle / 100 sleep)

// Same loop, run on the calling core (sleep mode: radio off, core 1 parked).
void ctrl_task_step(void);
void ctrl_task_init_local(unsigned pin);

#endif
