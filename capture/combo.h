// "Hold a button combo for N ms" detector (pairing gesture). Pure C.
#ifndef COMBO_H
#define COMBO_H

#include <stdbool.h>
#include <stdint.h>
#include "bridge_protocol.h"

// Re-pair gesture: hold L + R + Z + D-pad up for 3 s. (L+R+Start is avoided
// on purpose: the controller itself uses it to re-zero the stick.)
#define COMBO_PAIR_HOLD_MS 3000

typedef struct {
    bool     armed;     // combo currently held
    bool     fired;     // already reported for this hold
    uint32_t since_ms;
} combo_t;

bool combo_pair_pressed(const n64_state_t *s);

// Returns true once per hold, when the combo has been held for hold_ms.
bool combo_update(combo_t *c, bool held, uint32_t now_ms, uint32_t hold_ms);

#endif
