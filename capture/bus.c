// bus.h on top of the v1 lib/joybus engine (IRQ RX, DMA TX).
#include "bus.h"

#include <string.h>

#include "joybus.h"
#include "pico/stdlib.h"

static joybus_t s_bus;
static volatile int     s_rx_len = -2;     // -2: waiting
static uint8_t          s_rx[JOYBUS_MAX_FRAME_BYTES];

static void on_frame(joybus_t *jb, const joybus_frame_t *f, void *user) {
    (void)jb; (void)user;
    if (s_rx_len != -2) return;            // not waiting: stray frame
    int n = f->overflow ? -1 : joybus_frame_bytes(f, s_rx, sizeof(s_rx));
    s_rx_len = n < 0 ? -1 : n;
}

bool bus_init(unsigned pin) {
    if (!joybus_init(&s_bus, pin)) return false;
    s_rx_len = -1;
    joybus_set_rx_callback(&s_bus, on_frame, NULL);
    return true;
}

int __not_in_flash_func(bus_xfer)(const uint8_t *tx, int tx_len, uint8_t *rx, int rx_len) {
    // command + stop, ~3 us turnaround, reply + stop, 4.5 us end-of-frame gap, margin
    uint32_t budget_us = (uint32_t)(tx_len * 8 + 1) * 4u + (uint32_t)(rx_len * 8 + 1) * 4u + 100u;

    uint64_t t0 = time_us_64();
    while (joybus_tx_busy(&s_bus)) {
        if (time_us_64() - t0 > 2000) return -1;
    }
    s_rx_len = -2;
    if (!joybus_send(&s_bus, tx, (size_t)tx_len, JOYBUS_STOP_AS_HOST)) { s_rx_len = -1; return -1; }

    t0 = time_us_64();
    while (s_rx_len == -2) {
        if (time_us_64() - t0 > budget_us) {
            s_rx_len = -1;
            return -1;
        }
    }
    int n = s_rx_len;
    if (n != rx_len) return -1;
    memcpy(rx, s_rx, (size_t)n);
    return n;
}
