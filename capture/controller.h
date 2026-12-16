// OEM N64 controller driver (Joybus host side).
//
// Pure state machine, no hardware access, so it runs in host unit tests. The
// caller owns the bus: once per tick it asks controller_next() for one
// transaction, puts it on the wire, and reports the outcome with
// controller_result() (reply bytes, or len < 0 for no / malformed reply).
//
//   ABSENT ──0x00 ok──▶ (pak present? PROBE) ──▶ RUN
//   RUN: 0x01 every tick; 0x00 every IDENT_EVERY ticks to track the pak;
//        rumble writes take a tick when the requested state changes.
//   any phase: MISSES_TO_ABSENT bad transactions in a row ──▶ ABSENT (neutral)
#ifndef CONTROLLER_H
#define CONTROLLER_H

#include <stdbool.h>
#include <stdint.h>

#include "bridge_protocol.h"
#include "n64_pak.h"

#define CONTROLLER_MAX_CMD       N64_PAK_WRITE_CMD_LEN
#define CONTROLLER_MAX_REPLY     N64_PAK_READ_REPLY_LEN
#define CONTROLLER_MISSES_TO_ABSENT 5
#define CONTROLLER_IDENT_EVERY   100      // ticks between 0x00 status checks in RUN

typedef enum {
    PAK_NONE     = 0,
    PAK_RUMBLE   = 1,
    PAK_OTHER    = 2,   // memory pak, or anything we could not identify
    PAK_TRANSFER = 3,
} pak_type_t;

typedef struct {
    uint8_t cmd[CONTROLLER_MAX_CMD];
    uint8_t cmd_len;
    uint8_t reply_len;          // expected reply length in bytes
} controller_xfer_t;

typedef enum {
    CTRL_ABSENT,
    CTRL_PROBE,
    CTRL_RUN,
} controller_phase_t;

typedef struct {
    // ---- outputs (read freely) ----
    bool        present;
    n64_state_t state;          // last good 0x01 reply; neutral (0) when absent
    pak_type_t  pak;
    bool        rumble_on;      // what the motor is actually set to

    // ---- statistics ----
    uint32_t xfers, xfers_ok, xfers_bad, crc_errors, unplug_events;

    // ---- internal ----
    controller_phase_t phase;
    uint8_t  probe_step;
    uint8_t  misses;
    uint16_t ticks_to_ident;
    bool     rumble_req;
    bool     pending_valid;
    controller_xfer_t pending;  // the transaction last handed out
} controller_t;

void controller_init(controller_t *c);

// Request the rumble motor on/off. Ignored (and reset) when no rumble pak.
void controller_set_rumble(controller_t *c, bool on);

// Fill in the next transaction. Always produces one.
void controller_next(controller_t *c, controller_xfer_t *out);

// Outcome of the transaction last returned by controller_next().
// reply: received bytes (stop bit stripped); len < 0: nothing valid received.
void controller_result(controller_t *c, const uint8_t *reply, int len);

#endif
