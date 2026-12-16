// Applies BLE reports from the capture board to the emulated controller.
// Pure C (no Pico/BTstack headers): unit-tested on the host (tests/emulator).
#ifndef EMULATOR_REPORT_H
#define EMULATOR_REPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge_protocol.h"
#include "joybus_n64.h"

typedef struct {
    bool     have_seq;
    uint8_t  last_seq;
    uint32_t reports;
    uint32_t seq_gaps;      // notifications we never saw (should stay 0: BLE notifies are acked)
    uint32_t bad_len;
} report_rx_t;

void report_rx_init(report_rx_t *r);

// Validate one report value (from a notification or a read) and publish it to
// the controller model. Returns false (and changes nothing) if malformed.
bool report_apply(report_rx_t *r, n64_controller_t *c, const uint8_t *value, size_t len);

// Link lost / not yet up: neutral controller, no pak.
void report_neutral(report_rx_t *r, n64_controller_t *c);

#endif
