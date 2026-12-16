// bus.h on top of lib/joybus (count-based PIO engine, polled from core 1).
#include "bus.h"

#include "joybus.h"

static joybus_t s_bus;

// Generous: a real controller answers within a few us; a slow pak access
// still starts within ~62.5 us.
#define REPLY_TIMEOUT_US 100u

bool bus_init(unsigned pin) {
    joybus_config_t cfg = { .pin = pin };
    return joybus_init(&s_bus, &cfg);
}

int __not_in_flash_func(bus_xfer)(const uint8_t *tx, int tx_len, uint8_t *rx, int rx_len) {
    if (tx_len <= 0 || rx_len <= 0) return -1;
    joybus_result_t r = joybus_host_xfer(&s_bus, tx, (size_t)tx_len, rx, (size_t)rx_len, REPLY_TIMEOUT_US);
    return r == JOYBUS_OK ? rx_len : -1;
}
