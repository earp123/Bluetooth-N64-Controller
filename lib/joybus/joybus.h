// Joybus engine: one PIO state machine per bus, DMA-fed TX, IRQ-drained RX.
//
// Roles are a matter of usage, not configuration:
//   host    - call joybus_send(), the reply arrives in the RX callback
//   device  - wait for a command in the RX callback, answer with joybus_send()
//   sniffer - never send; every frame on the wire arrives in the RX callback
#ifndef JOYBUS_H
#define JOYBUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hardware/pio.h"

#define JOYBUS_MAX_FRAME_BYTES 40   // 0x03 write-pak is 35 bytes + stop bits

// Stop bit selector for joybus_send()
typedef enum {
    JOYBUS_STOP_AS_HOST,    // 1 us low: console -> controller
    JOYBUS_STOP_AS_DEVICE,  // 2 us low: controller -> console
} joybus_stop_t;

// A received frame: raw bit stream, MSB first, including stop bit(s).
// A lone command or reply is 8*n + 1 bits. On a sniffed line the console's
// command and the controller's reply usually arrive as ONE frame:
// 8*n + 1 + 8*m + 1 bits (the reply follows the command stop bit within the
// 4.5 us gap timeout). See joybus_frame_bytes() / joybus_bits_extract().
typedef struct {
    uint8_t  data[JOYBUS_MAX_FRAME_BYTES + 1];
    uint32_t nbits;
    bool     overflow;      // frame was longer than the buffer; data truncated
} joybus_frame_t;

typedef struct joybus joybus_t;
typedef void (*joybus_rx_cb_t)(joybus_t *jb, const joybus_frame_t *frame, void *user);

struct joybus {
    PIO  pio;
    uint sm;
    uint pin;
    int  dma_ch;
    uint32_t tx_words[JOYBUS_MAX_FRAME_BYTES + 2];
    joybus_frame_t rx;      // frame being assembled (ISR context)
    joybus_rx_cb_t cb;
    void *cb_user;
    uint32_t stats_frames;
    uint32_t stats_overflow;
};

// Claims a free PIO + SM (the program needs a PIO with all 32 instruction
// slots free, so call before or after cyw43_arch_init() - either order works)
// and a DMA channel. Returns false if no PIO/SM/DMA is available.
bool joybus_init(joybus_t *jb, uint pin);

// cb runs in PIO IRQ context (highest priority): keep it short.
void joybus_set_rx_callback(joybus_t *jb, joybus_rx_cb_t cb, void *user);

// Queue a frame for transmission (returns false if the previous one is still
// going out). Non-blocking: the DMA feeds the state machine.
bool joybus_send(joybus_t *jb, const uint8_t *bytes, size_t len, joybus_stop_t stop);
// True until the frame is fully on the wire and the SM is back to listening.
bool joybus_tx_busy(const joybus_t *jb);
// True when the SM is in its idle loop (not transmitting, not mid-frame).
bool joybus_idle(const joybus_t *jb);

// --- frame helpers ---------------------------------------------------------

// Copy nbytes starting at bit offset bit_off (MSB-first) out of a frame.
// Returns false if the frame is too short.
bool joybus_bits_extract(const joybus_frame_t *f, uint32_t bit_off, uint8_t *out, size_t nbytes);

// For a frame that is exactly one command or one reply (8*n + 1 bits):
// copies the n payload bytes, returns n, or -1 if the shape is wrong.
int joybus_frame_bytes(const joybus_frame_t *f, uint8_t *out, size_t max);

// Known N64 command -> expected reply length (bytes), or -1 if unknown.
int joybus_n64_reply_len(uint8_t cmd);
int joybus_n64_cmd_len(uint8_t cmd);

#endif
