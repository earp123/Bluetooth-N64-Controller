#include "combo.h"

bool combo_pair_pressed(const n64_state_t *s) {
    return s->b.l && s->b.r && s->b.z && s->b.dpad_up;
}

bool combo_update(combo_t *c, bool held, uint32_t now_ms, uint32_t hold_ms) {
    if (!held) {
        c->armed = false;
        c->fired = false;
        return false;
    }
    if (!c->armed) {
        c->armed = true;
        c->since_ms = now_ms;
    }
    if (!c->fired && (uint32_t)(now_ms - c->since_ms) >= hold_ms) {
        c->fired = true;
        return true;
    }
    return false;
}
