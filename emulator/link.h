// BLE central: finds the bonded capture board (or pairs with one that has
// its pairing window open), subscribes to its report characteristic and
// forwards rumble. Core 0, BTstack run loop.
#ifndef EMULATOR_LINK_H
#define EMULATOR_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    LINK_SCANNING,       // looking for the capture board
    LINK_CONNECTING,     // connecting / securing / discovering
    LINK_LIVE,           // reports flowing
} link_state_t;

typedef struct {
    void (*on_report)(const uint8_t *value, size_t len);   // report char value (8 bytes)
    void (*on_state)(link_state_t s);
} link_callbacks_t;

void link_init(const link_callbacks_t *cb);
void link_start(void);                 // after HCI is up (call before hci_power_control)
link_state_t link_state(void);
bool link_has_bond(void);
void link_forget_bonds(void);
// Queue a rumble change for the capture board (no-op unless live).
void link_set_rumble(bool on);

#endif
