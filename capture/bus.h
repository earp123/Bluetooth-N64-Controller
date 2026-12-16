// Joybus host transport used by the controller task (core 1).
//
// Thin adapter so the controller task does not care which engine is underneath.
// TODO: switch bus.c to joybus_host_xfer() when the reworked lib/joybus lands.
#ifndef BUS_H
#define BUS_H

#include <stdbool.h>
#include <stdint.h>

bool bus_init(unsigned pin);

// One host transaction: send tx, wait for a reply of exactly rx_len bytes.
// Blocking. Returns the reply length (== rx_len) or -1 on no/short/long reply.
int  bus_xfer(const uint8_t *tx, int tx_len, uint8_t *rx, int rx_len);

#endif
