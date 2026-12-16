// Joybus engine: one PIO state machine per port, polled from a dedicated core.
//
// The PIO program (joybus.pio) receives the first byte of a frame and then
// waits for the CPU to say how many bits are left. That answer is due within
// ~2 us, so the bus is driven from a tight polling loop (core 1, code in RAM),
// not from an interrupt:
//
//   host   - joybus_host_xfer(): send a command, receive a reply of known length
//   device - joybus_device_service(): answer commands via a handler
//
// Several ports can share one PIO block (one SM each, program loaded once).
#ifndef JOYBUS_H
#define JOYBUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hardware/pio.h"

#include "joybus_crc.h"
#include "joybus_n64.h"

#define JOYBUS_MAX_FRAME_BYTES 40    // 0x03 write-pak command is 35 bytes

typedef enum {
    JOYBUS_OK = 0,
    JOYBUS_NO_REPLY,      // nothing on the wire before the timeout
    JOYBUS_SHORT,         // reply stopped early (no edge for 8 us mid-frame)
    JOYBUS_LONG,          // bus still active after the expected reply
    JOYBUS_ERR_ARG,
} joybus_result_t;

typedef struct {
    PIO      pio;              // NULL: any PIO block with room
    uint     pin;
    uint8_t  host_stop_loops;  // 0: default (JOYBUS_STOP_LOOPS_HOST, 1 us)
    uint8_t  device_stop_loops;// 0: default (JOYBUS_STOP_LOOPS_DEVICE, 2 us)
} joybus_config_t;

typedef struct {
    uint32_t frames;           // complete frames received
    uint32_t aborts;           // frames cut off mid-way (noise, short replies)
    uint32_t no_reply;         // host: device silent
    uint32_t long_replies;     // host: extra bits after the expected reply
    uint32_t unknown;          // device: command the handler didn't know
    uint32_t replies;          // device: replies sent
} joybus_stats_t;

typedef struct {
    PIO      pio;
    uint     sm;
    uint     pin;
    uint     offset;
    uint32_t hdr_host, hdr_device_stop;
    joybus_stats_t stats;
} joybus_t;

// Claims an SM (loading the program into a PIO block if needed). Call from the
// core that will run the bus loop. Returns false if no PIO/SM is free.
bool joybus_init(joybus_t *jb, const joybus_config_t *cfg);
void joybus_deinit(joybus_t *jb);

// ---- host ---------------------------------------------------------------------
// Sends tx (1..JOYBUS_MAX_FRAME_BYTES bytes, 1 us stop bit) and receives
// exactly rx_len bytes (the device's stop bit is consumed and dropped).
// timeout_us counts from the end of our stop bit to the reply's first edge.
// Blocking, busy-waits; call from the bus core.
joybus_result_t joybus_host_xfer(joybus_t *jb, const uint8_t *tx, size_t tx_len,
                                 uint8_t *rx, size_t rx_len, uint32_t timeout_us);

// ---- device -------------------------------------------------------------------
typedef struct {
    // Full command length in bytes for this command byte, or <= 0 if unknown
    // (the frame is then received to its end and ignored).
    int (*cmd_len)(void *ctx, uint8_t cmd);
    // Fill reply (JOYBUS_MAX_FRAME_BYTES) for a complete command; return its
    // length, or 0 for no reply.
    int (*handle)(void *ctx, const uint8_t *cmd, size_t len, uint8_t *reply);
    void *ctx;
} joybus_device_ops_t;

// Non-blocking until a frame starts; then blocks until it is answered
// (<= ~200 us). Call in a tight loop. Returns true if a frame was handled.
bool joybus_device_service(joybus_t *jb, const joybus_device_ops_t *ops);

// Ready-made ops for an emulated N64 controller (see joybus_n64.h).
joybus_device_ops_t joybus_n64_controller_ops(n64_controller_t *c);

#endif
