#include "report.h"

#include <string.h>

void report_rx_init(report_rx_t *r) {
    memset(r, 0, sizeof(*r));
}

bool report_apply(report_rx_t *r, n64_controller_t *c, const uint8_t *value, size_t len) {
    if (len != sizeof(bridge_report_t)) { r->bad_len++; return false; }
    bridge_report_t rep;
    memcpy(&rep, value, sizeof(rep));

    if (r->have_seq && (uint8_t)(rep.seq - r->last_seq) > 1) r->seq_gaps += (uint8_t)(rep.seq - r->last_seq) - 1u;
    r->have_seq = true;
    r->last_seq = rep.seq;
    r->reports++;

    n64_state_t s;
    if (rep.flags & BRIDGE_FLAG_CONTROLLER) memcpy(s.raw, rep.state, 4);
    else s.word = 0;                                    // controller unplugged: neutral

    bridge_pak_t pak = (bridge_pak_t)((rep.flags & BRIDGE_FLAG_PAK_TYPE_MASK) >> BRIDGE_FLAG_PAK_TYPE_SHIFT);
    bool pak_in = (rep.flags & BRIDGE_FLAG_PAK) && (rep.flags & BRIDGE_FLAG_CONTROLLER);
    // Only the rumble pak is emulated; a memory/transfer pak reads as "no pak".
    c->pak = (pak_in && pak == BRIDGE_PAK_RUMBLE) ? N64_PAK_RUMBLE : N64_PAK_NONE;
    c->state = s.word;                                  // single 32-bit store: atomic for the bus core
    return true;
}

void report_neutral(report_rx_t *r, n64_controller_t *c) {
    c->state = 0;
    c->pak = N64_PAK_NONE;
    r->have_seq = false;
}
