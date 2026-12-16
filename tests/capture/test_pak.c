#include <string.h>
#include "check.h"
#include "n64_pak.h"

int main(void) {
    // reference values seen on real hardware / in libdragon
    CHECK_EQ(n64_pak_addr_with_crc(0x8000), 0x8001);
    CHECK_EQ(n64_pak_addr_with_crc(0xC000), 0xC01B);
    CHECK_EQ(n64_pak_addr_with_crc(0x0000), 0x0000);
    CHECK_EQ(n64_pak_addr_with_crc(0x8001), 0x8001);    // low bits are replaced
    CHECK(n64_pak_addr_crc_ok(0xC01B));
    CHECK(!n64_pak_addr_crc_ok(0xC01A));

    // every aligned address round-trips
    for (uint32_t a = 0; a < 0x10000; a += 32) CHECK(n64_pak_addr_crc_ok(n64_pak_addr_with_crc((uint16_t)a)));

    uint8_t b[32];
    memset(b, 0x00, 32); CHECK_EQ(n64_pak_data_crc(b), 0x00);
    memset(b, 0x01, 32); CHECK_EQ(n64_pak_data_crc(b), 0xEB);   // rumble on
    memset(b, 0x80, 32); CHECK_EQ(n64_pak_data_crc(b), 0xB8);   // rumble identify

    uint8_t cmd[N64_PAK_WRITE_CMD_LEN];
    CHECK_EQ(n64_pak_build_write_fill(cmd, 0xC000, 0x01), 35);
    CHECK_EQ(cmd[0], 0x03); CHECK_EQ(cmd[1], 0xC0); CHECK_EQ(cmd[2], 0x1B);
    CHECK_EQ(cmd[3], 0x01); CHECK_EQ(cmd[34], 0x01);
    CHECK_EQ(n64_pak_build_read(cmd, 0x8000), 3);
    CHECK_EQ(cmd[0], 0x02); CHECK_EQ(cmd[1], 0x80); CHECK_EQ(cmd[2], 0x01);
    CHECK_DONE();
}
