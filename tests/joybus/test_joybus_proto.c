// Unit tests for lib/joybus pure-C code: pak checksums and the N64
// controller device model.
#include <stdio.h>
#include <string.h>

#include "joybus_crc.h"
#include "joybus_n64.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)
#define CHECK_EQ(a, b) do { long _a = (long)(a), _b = (long)(b); \
    if (_a != _b) { printf("FAIL %s:%d: %s = 0x%lx, want 0x%lx\n", __FILE__, __LINE__, #a, _a, _b); failures++; } } while (0)

static void fill(uint8_t *b, uint8_t v) { memset(b, v, JOYBUS_PAK_BLOCK); }

static void test_addr_crc(void) {
    CHECK_EQ(joybus_addr_encode(0x0000), 0x0000);
    CHECK_EQ(joybus_addr_encode(0x8000), 0x8001);
    CHECK_EQ(joybus_addr_encode(0xC000), 0xC01B);
    CHECK_EQ(joybus_addr_encode(0xC01F), 0xC01B);              // low 5 bits are not address
    uint16_t a;
    CHECK(joybus_addr_decode(0xC01B, &a) && a == 0xC000);
    CHECK(!joybus_addr_decode(0xC01A, &a));
    // every address round-trips, and any single-bit error in the checksum is caught
    for (uint32_t x = 0; x < 0x10000; x += 0x20) {
        uint16_t w = joybus_addr_encode((uint16_t)x);
        CHECK(joybus_addr_decode(w, &a) && a == x);
        for (int bit = 0; bit < 5; bit++) CHECK(!joybus_addr_decode(w ^ (1u << bit), &a));
    }
}

static void test_data_crc(void) {
    uint8_t b[JOYBUS_PAK_BLOCK];
    fill(b, 0x00); CHECK_EQ(joybus_data_crc(b), 0x00);
    fill(b, 0x01); CHECK_EQ(joybus_data_crc(b), 0xEB);
    fill(b, 0x80); CHECK_EQ(joybus_data_crc(b), 0xB8);
    fill(b, 0x00); b[31] = 0x01;
    CHECK(joybus_data_crc(b) != 0x00);                         // single bit change detected
}

static void test_lengths(void) {
    CHECK_EQ(n64_cmd_len(0x00), 1);  CHECK_EQ(n64_reply_len(0x00), 3);
    CHECK_EQ(n64_cmd_len(0x01), 1);  CHECK_EQ(n64_reply_len(0x01), 4);
    CHECK_EQ(n64_cmd_len(0x02), 3);  CHECK_EQ(n64_reply_len(0x02), 33);
    CHECK_EQ(n64_cmd_len(0x03), 35); CHECK_EQ(n64_reply_len(0x03), 1);
    CHECK_EQ(n64_cmd_len(0xFF), 1);  CHECK_EQ(n64_reply_len(0xFF), 3);
    CHECK_EQ(n64_cmd_len(0x42), -1); CHECK_EQ(n64_reply_len(0x42), -1);
}

static void test_state_layout(void) {
    n64_state_t s = {0};
    s.b.a = 1; s.b.start = 1; s.b.dpad_right = 1;
    s.b.l = 1; s.b.c_right = 1; s.b.reset = 1;
    s.b.stick_x = -128; s.b.stick_y = 127;
    CHECK_EQ(s.raw[0], 0x80 | 0x10 | 0x01);
    CHECK_EQ(s.raw[1], 0x80 | 0x20 | 0x01);
    CHECK_EQ(s.raw[2], 0x80);
    CHECK_EQ(s.raw[3], 0x7F);
}

static int rumble_calls; static bool rumble_last;
static void on_rumble(n64_controller_t *c, bool on, void *u) { (void)c; (void)u; rumble_calls++; rumble_last = on; }

static int handle(n64_controller_t *c, const uint8_t *cmd, size_t len, uint8_t *out) {
    return n64_controller_handle(c, cmd, len, out);
}

static void pak_write(n64_controller_t *c, uint16_t addr, uint8_t v, uint8_t *out) {
    uint8_t cmd[35] = { N64_CMD_WRITE_PAK };
    uint16_t w = joybus_addr_encode(addr);
    cmd[1] = (uint8_t)(w >> 8); cmd[2] = (uint8_t)w;
    memset(&cmd[3], v, 32);
    CHECK_EQ(handle(c, cmd, 35, out), 1);
}

static int pak_read(n64_controller_t *c, uint16_t addr, uint8_t *out) {
    uint16_t w = joybus_addr_encode(addr);
    uint8_t cmd[3] = { N64_CMD_READ_PAK, (uint8_t)(w >> 8), (uint8_t)w };
    return handle(c, cmd, 3, out);
}

static void test_controller(void) {
    n64_controller_t c;
    n64_controller_init(&c);
    uint8_t out[40], blk[32];

    // info / reset, no pak
    uint8_t info = N64_CMD_INFO, rst = N64_CMD_RESET, poll = N64_CMD_POLL;
    CHECK_EQ(handle(&c, &info, 1, out), 3);
    CHECK(out[0] == 0x05 && out[1] == 0x00 && out[2] == N64_STATUS_NO_PAK);
    CHECK_EQ(handle(&c, &rst, 1, out), 3);
    CHECK_EQ(out[2], N64_STATUS_NO_PAK);

    // poll returns the state bytes in wire order
    n64_state_t s = { .raw = { 0x81, 0x20, 0xF0, 0x10 } };
    c.state = s.word;
    CHECK_EQ(handle(&c, &poll, 1, out), 4);
    CHECK(memcmp(out, s.raw, 4) == 0);

    // no pak: reads give zeros with an inverted CRC, writes an inverted CRC
    CHECK_EQ(pak_read(&c, 0x8000, out), 33);
    fill(blk, 0); CHECK(memcmp(out, blk, 32) == 0);
    CHECK_EQ(out[32], 0xFF);
    pak_write(&c, 0xC000, 0x01, out);
    CHECK_EQ(out[0], (uint8_t)~0xEB);

    // wrong lengths and unknown commands are ignored
    CHECK_EQ(handle(&c, &poll, 2, out), 0);
    uint8_t unk = 0x42;
    CHECK_EQ(handle(&c, &unk, 1, out), 0);

    // rumble pak
    c.pak = N64_PAK_RUMBLE; c.rumble_cb = on_rumble;
    CHECK_EQ(handle(&c, &info, 1, out), 3);
    CHECK_EQ(out[2], N64_STATUS_PAK_PRESENT);
    pak_write(&c, 0x8000, 0xFE, out);                          // games probe with 0xFE first
    CHECK_EQ(pak_read(&c, 0x8000, out), 33);
    CHECK_EQ(out[0], 0x00);
    pak_write(&c, 0x8000, 0x80, out);                          // then 0x80: reads back 0x80
    CHECK_EQ(out[0], 0xB8);                                    // CRC of 32 x 0x80, not inverted
    CHECK_EQ(pak_read(&c, 0x8000, out), 33);
    fill(blk, 0x80); CHECK(memcmp(out, blk, 32) == 0);
    CHECK_EQ(out[32], 0xB8);
    pak_write(&c, 0xC000, 0x01, out);
    CHECK_EQ(out[0], 0xEB);
    CHECK(rumble_calls == 1 && rumble_last && c.rumble);
    pak_write(&c, 0xC000, 0x01, out);                          // no duplicate callback
    CHECK_EQ(rumble_calls, 1);
    pak_write(&c, 0xC000, 0x00, out);
    CHECK(rumble_calls == 2 && !rumble_last);

    // pak pulled while the motor runs: motor stops
    pak_write(&c, 0xC000, 0x01, out);
    c.pak = N64_PAK_NONE;
    CHECK_EQ(handle(&c, &poll, 1, out), 4);
    CHECK(!c.rumble && !rumble_last);

    // bad address checksum: flagged in the next status byte, then cleared
    c.pak = N64_PAK_RUMBLE;
    uint8_t bad[3] = { N64_CMD_READ_PAK, 0x80, 0x00 };         // correct would be 0x8001
    CHECK_EQ(handle(&c, bad, 3, out), 33);
    CHECK_EQ(handle(&c, &info, 1, out), 3);
    CHECK_EQ(out[2], N64_STATUS_PAK_PRESENT | N64_STATUS_ADDR_CRC_ERR);
    CHECK_EQ(handle(&c, &info, 1, out), 3);
    CHECK_EQ(out[2], N64_STATUS_PAK_PRESENT);
    CHECK_EQ(c.n_bad_addr, 1);
}

int main(void) {
    test_addr_crc();
    test_data_crc();
    test_lengths();
    test_state_layout();
    test_controller();
    if (failures) { printf("%d failure(s)\n", failures); return 1; }
    printf("all joybus proto tests passed\n");
    return 0;
}
