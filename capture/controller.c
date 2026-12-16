#include "controller.h"

#include <string.h>

// pak probe sequence (see n64brew "Controller Pak" / libdragon identify_accessory)
enum {
    PROBE_RESET_ID,         // write 0xFE -> 0x8000 (turns a transfer pak off, harmless elsewhere)
    PROBE_WRITE_RUMBLE,     // write 0x80 -> 0x8000
    PROBE_READ_RUMBLE,      // read 0x8000: all 0x80 => rumble pak
    PROBE_WRITE_TRANSFER,   // write 0x84 -> 0x8000
    PROBE_READ_TRANSFER,    // read 0x8000: all 0x84 => transfer pak
    PROBE_RESET_ID_AGAIN,   // write 0xFE -> 0x8000 (power the transfer pak back down)
    PROBE_RUMBLE_OFF,       // rumble pak: make sure the motor starts off
};

static void go_absent(controller_t *c) {
    if (c->present) c->unplug_events++;
    c->present = false;
    c->state.word = 0;
    c->pak = PAK_NONE;
    c->rumble_on = false;
    c->rumble_req = false;
    c->phase = CTRL_ABSENT;
    c->misses = 0;
}

static void start_probe(controller_t *c) {
    c->pak = PAK_NONE;
    c->rumble_on = false;
    c->phase = CTRL_PROBE;
    c->probe_step = PROBE_RESET_ID;
}

static void finish_probe(controller_t *c, pak_type_t t) {
    c->pak = t;
    c->phase = CTRL_RUN;
    c->ticks_to_ident = CONTROLLER_IDENT_EVERY;
    if (t != PAK_RUMBLE) c->rumble_req = false;
}

void controller_init(controller_t *c) {
    memset(c, 0, sizeof(*c));
    go_absent(c);
    c->unplug_events = 0;
}

void controller_set_rumble(controller_t *c, bool on) {
    c->rumble_req = on && c->pak == PAK_RUMBLE;
}

static void xfer_simple(controller_xfer_t *x, uint8_t cmd) {
    x->cmd[0] = cmd;
    x->cmd_len = 1;
    x->reply_len = (uint8_t)(cmd == N64_CMD_POLL ? 4 : 3);
}

static void xfer_write_fill(controller_xfer_t *x, uint16_t addr, uint8_t fill) {
    x->cmd_len = (uint8_t)n64_pak_build_write_fill(x->cmd, addr, fill);
    x->reply_len = N64_PAK_WRITE_REPLY_LEN;
}

static void xfer_read(controller_xfer_t *x, uint16_t addr) {
    x->cmd_len = (uint8_t)n64_pak_build_read(x->cmd, addr);
    x->reply_len = N64_PAK_READ_REPLY_LEN;
}

void controller_next(controller_t *c, controller_xfer_t *x) {
    switch (c->phase) {
        case CTRL_ABSENT:
            xfer_simple(x, N64_CMD_INFO);
            break;

        case CTRL_PROBE:
            switch (c->probe_step) {
                case PROBE_RESET_ID:
                case PROBE_RESET_ID_AGAIN:  xfer_write_fill(x, N64_PAK_ADDR_ID, N64_PAK_ID_RESET); break;
                case PROBE_WRITE_RUMBLE:    xfer_write_fill(x, N64_PAK_ADDR_ID, N64_PAK_ID_RUMBLE); break;
                case PROBE_WRITE_TRANSFER:  xfer_write_fill(x, N64_PAK_ADDR_ID, N64_PAK_ID_TRANSFER); break;
                case PROBE_READ_RUMBLE:
                case PROBE_READ_TRANSFER:   xfer_read(x, N64_PAK_ADDR_ID); break;
                case PROBE_RUMBLE_OFF:      xfer_write_fill(x, N64_PAK_ADDR_RUMBLE, 0x00); break;
                default:                    xfer_simple(x, N64_CMD_INFO); break;
            }
            break;

        case CTRL_RUN:
        default:
            if (c->ticks_to_ident == 0) {
                xfer_simple(x, N64_CMD_INFO);
            } else if (c->pak == PAK_RUMBLE && c->rumble_req != c->rumble_on) {
                xfer_write_fill(x, N64_PAK_ADDR_RUMBLE, c->rumble_req ? 0x01 : 0x00);
            } else {
                xfer_simple(x, N64_CMD_POLL);
            }
            break;
    }
    c->pending = *x;
    c->pending_valid = true;
}

static bool block_is(const uint8_t *b, uint8_t v) {
    for (int i = 0; i < N64_PAK_BLOCK; i++) if (b[i] != v) return false;
    return true;
}

// Validates the reply shape for the pending command. Returns false on a bad
// transaction (counts toward going absent).
static bool reply_valid(controller_t *c, const uint8_t *r, int len) {
    const controller_xfer_t *p = &c->pending;
    if (len != p->reply_len) return false;
    switch (p->cmd[0]) {
        case N64_CMD_INFO:
        case N64_CMD_RESET:
            return r[0] == N64_ID_HI && r[1] == N64_ID_LO;
        case N64_CMD_READ_PAK:
            if (n64_pak_data_crc(r) != r[N64_PAK_BLOCK]) { c->crc_errors++; return false; }
            return true;
        case N64_CMD_WRITE_PAK:
            // a controller with no pak answers the inverted CRC
            if (n64_pak_data_crc(&p->cmd[3]) != r[0]) { c->crc_errors++; return false; }
            return true;
        default:
            return true;
    }
}

static void on_ident(controller_t *c, uint8_t status) {
    bool pak_in = (status & N64_STATUS_PAK_PRESENT) != 0;
    bool pulled = (status & N64_STATUS_PAK_REMOVED) != 0;
    if (!pak_in) {
        c->pak = PAK_NONE;
        c->rumble_on = false;
        c->rumble_req = false;
        c->phase = CTRL_RUN;
        c->ticks_to_ident = CONTROLLER_IDENT_EVERY;
    } else if (c->pak == PAK_NONE || pulled || c->phase == CTRL_ABSENT) {
        start_probe(c);
    } else {
        c->phase = CTRL_RUN;
        c->ticks_to_ident = CONTROLLER_IDENT_EVERY;
    }
}

void controller_result(controller_t *c, const uint8_t *r, int len) {
    if (!c->pending_valid) return;
    c->pending_valid = false;
    c->xfers++;

    if (len < 0 || !reply_valid(c, r, len)) {
        c->xfers_bad++;
        // a failed pak access with the controller still answering polls is a
        // pak problem, not an unplug: abandon the probe / rumble write
        if (c->phase == CTRL_PROBE && c->pending.cmd[0] != N64_CMD_INFO) {
            finish_probe(c, PAK_OTHER);
        }
        if (++c->misses >= CONTROLLER_MISSES_TO_ABSENT) go_absent(c);
        return;
    }
    c->xfers_ok++;
    c->misses = 0;

    switch (c->pending.cmd[0]) {
        case N64_CMD_INFO:
        case N64_CMD_RESET:
            c->present = true;
            on_ident(c, r[2]);
            return;

        case N64_CMD_POLL:
            if (c->phase == CTRL_RUN) {
                memcpy(c->state.raw, r, 4);
                if (c->ticks_to_ident) c->ticks_to_ident--;
            }
            return;

        case N64_CMD_WRITE_PAK:
            if (c->phase == CTRL_PROBE) {
                if (c->probe_step == PROBE_RESET_ID_AGAIN) { finish_probe(c, PAK_TRANSFER); return; }
                if (c->probe_step == PROBE_RUMBLE_OFF)     { c->rumble_on = false; finish_probe(c, PAK_RUMBLE); return; }
                c->probe_step++;
            } else {
                c->rumble_on = c->pending.cmd[3] != 0;
            }
            return;

        case N64_CMD_READ_PAK:
            if (c->probe_step == PROBE_READ_RUMBLE) {
                if (block_is(r, N64_PAK_ID_RUMBLE)) c->probe_step = PROBE_RUMBLE_OFF;
                else c->probe_step = PROBE_WRITE_TRANSFER;
            } else if (c->probe_step == PROBE_READ_TRANSFER) {
                if (block_is(r, N64_PAK_ID_TRANSFER)) c->probe_step = PROBE_RESET_ID_AGAIN;
                else finish_probe(c, PAK_OTHER);
            }
            return;

        default:
            return;
    }
}
