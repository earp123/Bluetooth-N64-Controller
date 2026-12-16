// BLE peripheral: bridge service (contract v2), battery service, bonding to a
// single receiver, pairing window. Runs on core 0 in the BTstack run loop.
#ifndef LINK_H
#define LINK_H

#include <stdbool.h>
#include <stdint.h>
#include "bridge_protocol.h"

#define LINK_PAIRING_WINDOW_MS 60000

typedef struct {
    void (*on_rumble)(bool on);       // receiver asked for rumble on/off
} link_callbacks_t;

void link_init(const link_callbacks_t *cb, uint8_t battery_percent);  // call before hci_power_control
void link_start(void);                // on HCI_STATE_WORKING (handled internally)

// Publish the current report (seq is filled in by the link). Cheap; call every tick.
void link_set_report(uint8_t flags, const uint8_t state[4], uint8_t battery_percent);
void link_set_battery(uint8_t percent);

void link_open_pairing_window(void);  // also drops the current receiver
void link_tick(uint32_t now_ms);

bool link_connected(void);            // encrypted + subscribed: data is flowing
bool link_pairing_open(void);
bool link_has_bond(void);
void link_shutdown(void);             // disconnect before sleep

#endif
