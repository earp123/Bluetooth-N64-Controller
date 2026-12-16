// report.c: BLE report -> controller model.
#include <stdio.h>
#include <string.h>

#include "report.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static bridge_report_t rep(uint8_t seq, uint8_t flags, uint8_t s0, uint8_t s1, int8_t x, int8_t y) {
    bridge_report_t r = { .seq = seq, .flags = flags, .state = { s0, s1, (uint8_t)x, (uint8_t)y },
                          .battery_percent = 80, .reserved = 0 };
    return r;
}

int main(void) {
    n64_controller_t c; report_rx_t rx;
    n64_controller_init(&c); report_rx_init(&rx);
    uint8_t out[40], poll = N64_CMD_POLL, info = N64_CMD_INFO;

    // controller present: state reaches the console byte for byte
    bridge_report_t r = rep(1, BRIDGE_FLAG_CONTROLLER, 0x80, 0x10, -5, 100);
    CHECK(report_apply(&rx, &c, (uint8_t *)&r, sizeof(r)));
    CHECK(n64_controller_handle(&c, &poll, 1, out) == 4);
    CHECK(memcmp(out, r.state, 4) == 0);
    CHECK(c.pak == N64_PAK_NONE);

    // controller unplugged on the far side: neutral
    r = rep(2, 0, 0x80, 0x10, -5, 100);
    CHECK(report_apply(&rx, &c, (uint8_t *)&r, sizeof(r)));
    CHECK(c.state == 0);

    // rumble pak present -> emulated; memory pak -> reported as no pak
    r = rep(3, BRIDGE_FLAG_CONTROLLER | BRIDGE_FLAG_PAK | (BRIDGE_PAK_RUMBLE << BRIDGE_FLAG_PAK_TYPE_SHIFT), 0, 0, 0, 0);
    CHECK(report_apply(&rx, &c, (uint8_t *)&r, sizeof(r)));
    CHECK(c.pak == N64_PAK_RUMBLE);
    CHECK(n64_controller_handle(&c, &info, 1, out) == 3 && out[2] == N64_STATUS_PAK_PRESENT);
    r = rep(4, BRIDGE_FLAG_CONTROLLER | BRIDGE_FLAG_PAK | (BRIDGE_PAK_OTHER << BRIDGE_FLAG_PAK_TYPE_SHIFT), 0, 0, 0, 0);
    CHECK(report_apply(&rx, &c, (uint8_t *)&r, sizeof(r)));
    CHECK(c.pak == N64_PAK_NONE);

    // sequence gaps are counted, wrap-around is not a gap
    CHECK(rx.seq_gaps == 0);
    r = rep(7, BRIDGE_FLAG_CONTROLLER, 0, 0, 0, 0);
    report_apply(&rx, &c, (uint8_t *)&r, sizeof(r));
    CHECK(rx.seq_gaps == 2);
    r = rep(255, BRIDGE_FLAG_CONTROLLER, 0, 0, 0, 0); report_neutral(&rx, &c);
    report_apply(&rx, &c, (uint8_t *)&r, sizeof(r));
    r = rep(0, BRIDGE_FLAG_CONTROLLER, 0, 0, 0, 0);
    report_apply(&rx, &c, (uint8_t *)&r, sizeof(r));
    CHECK(rx.seq_gaps == 2);

    // malformed length: rejected, state untouched
    uint32_t before = c.state; uint8_t junk[4] = { 1, 2, 3, 4 };
    CHECK(!report_apply(&rx, &c, junk, sizeof(junk)));
    CHECK(c.state == before && rx.bad_len == 1);

    // link loss: neutral and no pak
    r = rep(1, BRIDGE_FLAG_CONTROLLER | BRIDGE_FLAG_PAK | (BRIDGE_PAK_RUMBLE << BRIDGE_FLAG_PAK_TYPE_SHIFT), 0xFF, 0xFF, 1, 1);
    report_apply(&rx, &c, (uint8_t *)&r, sizeof(r));
    report_neutral(&rx, &c);
    CHECK(c.state == 0 && c.pak == N64_PAK_NONE);

    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("all report tests passed\n");
    return 0;
}
