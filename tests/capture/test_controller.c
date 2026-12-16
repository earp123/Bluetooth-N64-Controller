// Drives controller.c against a behavioural model of an OEM controller.
#include <string.h>
#include "check.h"
#include "controller.h"

typedef struct {
    bool plugged;
    pak_type_t pak;
    bool pak_removed_latch;
    uint8_t id_reg;          // last value written to 0x8000
    bool motor;
    n64_state_t buttons;
    int drop_next;           // drop this many replies (line noise)
} fake_t;

// returns reply length or -1
static int fake_xfer(fake_t *f, const controller_xfer_t *x, uint8_t *r) {
    if (!f->plugged) return -1;
    if (f->drop_next > 0) { f->drop_next--; return -1; }
    switch (x->cmd[0]) {
        case 0x00: case 0xFF:
            r[0] = 0x05; r[1] = 0x00;
            r[2] = (uint8_t)((f->pak != PAK_NONE ? 0x01 : 0x02) | (f->pak_removed_latch ? 0x04 : 0));
            f->pak_removed_latch = false;
            return 3;
        case 0x01:
            memcpy(r, f->buttons.raw, 4);
            return 4;
        case 0x03: {
            uint16_t field = (uint16_t)(x->cmd[1] << 8 | x->cmd[2]);
            uint8_t crc = n64_pak_data_crc(&x->cmd[3]);
            if (f->pak == PAK_NONE) { r[0] = (uint8_t)~crc; return 1; }
            uint16_t addr = field & 0xFFE0;
            if (addr == 0x8000) f->id_reg = x->cmd[3];
            if (addr == 0xC000 && f->pak == PAK_RUMBLE) f->motor = x->cmd[3] != 0;
            r[0] = crc;
            return 1;
        }
        case 0x02: {
            uint16_t addr = (uint16_t)(x->cmd[1] << 8 | x->cmd[2]) & 0xFFE0;
            uint8_t v = 0;
            if (addr == 0x8000) {
                if (f->pak == PAK_RUMBLE && f->id_reg == 0x80) v = 0x80;
                if (f->pak == PAK_TRANSFER && f->id_reg == 0x84) v = 0x84;
            }
            memset(r, v, 32);
            r[32] = n64_pak_data_crc(r);
            return 33;
        }
    }
    return -1;
}

static void run(controller_t *c, fake_t *f, int ticks) {
    for (int i = 0; i < ticks; i++) {
        controller_xfer_t x;
        uint8_t r[CONTROLLER_MAX_REPLY];
        controller_next(c, &x);
        CHECK(x.cmd_len >= 1 && x.cmd_len <= CONTROLLER_MAX_CMD);
        int n = fake_xfer(f, &x, r);
        controller_result(c, r, n);
    }
}

static void test_plug_poll_unplug(void) {
    controller_t c; fake_t f = {0};
    controller_init(&c);
    run(&c, &f, 10);
    CHECK(!c.present);

    f.plugged = true;
    f.buttons.b.a = 1; f.buttons.b.stick_x = 42;
    run(&c, &f, 3);
    CHECK(c.present);
    CHECK_EQ(c.pak, PAK_NONE);
    CHECK(c.state.b.a);
    CHECK_EQ(c.state.b.stick_x, 42);

    // a couple of dropped replies are tolerated
    f.drop_next = CONTROLLER_MISSES_TO_ABSENT - 1;
    run(&c, &f, CONTROLLER_MISSES_TO_ABSENT);
    CHECK(c.present);
    CHECK(c.state.b.a);

    f.plugged = false;
    run(&c, &f, CONTROLLER_MISSES_TO_ABSENT);
    CHECK(!c.present);
    CHECK_EQ(c.state.word, 0);
    CHECK_EQ(c.unplug_events, 1);
}

static void test_rumble_pak(void) {
    controller_t c; fake_t f = { .plugged = true, .pak = PAK_RUMBLE };
    controller_init(&c);
    run(&c, &f, 10);
    CHECK(c.present);
    CHECK_EQ(c.pak, PAK_RUMBLE);
    CHECK(!f.motor);

    controller_set_rumble(&c, true);
    run(&c, &f, 2);
    CHECK(f.motor);
    CHECK(c.rumble_on);
    controller_set_rumble(&c, false);
    run(&c, &f, 2);
    CHECK(!f.motor);

    // pak pulled: next status check notices, rumble requests are dropped
    f.pak = PAK_NONE; f.pak_removed_latch = true;
    run(&c, &f, CONTROLLER_IDENT_EVERY + 5);
    CHECK_EQ(c.pak, PAK_NONE);
    controller_set_rumble(&c, true);
    CHECK(!c.rumble_req);
    CHECK(c.present);
}

static void test_other_paks(void) {
    controller_t c; fake_t f = { .plugged = true, .pak = PAK_OTHER };
    controller_init(&c);
    run(&c, &f, 15);
    CHECK_EQ(c.pak, PAK_OTHER);
    controller_set_rumble(&c, true);
    CHECK(!c.rumble_req);

    controller_init(&c);
    fake_t g = { .plugged = true, .pak = PAK_TRANSFER };
    run(&c, &g, 15);
    CHECK_EQ(c.pak, PAK_TRANSFER);
    CHECK_EQ(g.id_reg, 0xFE);    // left powered down
}

static void test_pak_inserted_later(void) {
    controller_t c; fake_t f = { .plugged = true };
    controller_init(&c);
    run(&c, &f, 5);
    CHECK_EQ(c.pak, PAK_NONE);
    f.pak = PAK_RUMBLE;
    run(&c, &f, CONTROLLER_IDENT_EVERY + 15);
    CHECK_EQ(c.pak, PAK_RUMBLE);
}

static void test_polls_dominate(void) {
    controller_t c; fake_t f = { .plugged = true };
    controller_init(&c);
    run(&c, &f, 5);
    int polls = 0;
    for (int i = 0; i < 1000; i++) {
        controller_xfer_t x; uint8_t r[CONTROLLER_MAX_REPLY];
        controller_next(&c, &x);
        if (x.cmd[0] == 0x01) polls++;
        controller_result(&c, r, fake_xfer(&f, &x, r));
    }
    CHECK(polls >= 985);
}

static void test_garbage_reply(void) {
    controller_t c; fake_t f = { .plugged = true };
    controller_init(&c);
    run(&c, &f, 3);
    controller_xfer_t x; uint8_t r[4] = { 1, 2, 3, 4 };
    controller_next(&c, &x);
    controller_result(&c, r, 2);      // wrong length
    CHECK_EQ(c.xfers_bad, 1);
    CHECK(c.present);
    controller_result(&c, r, 4);      // no pending transaction: ignored
    CHECK_EQ(c.xfers_bad, 1);
}

int main(void) {
    test_plug_poll_unplug();
    test_rumble_pak();
    test_other_paks();
    test_pak_inserted_later();
    test_polls_dominate();
    test_garbage_reply();
    CHECK_DONE();
}
