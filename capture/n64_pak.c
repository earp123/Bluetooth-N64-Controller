#include "n64_pak.h"

#include <string.h>

#include "joybus_crc.h"

uint16_t n64_pak_addr_with_crc(uint16_t addr) {
    return joybus_addr_encode(addr);
}

bool n64_pak_addr_crc_ok(uint16_t field) {
    uint16_t addr;
    return joybus_addr_decode(field, &addr);
}

uint8_t n64_pak_data_crc(const uint8_t data[N64_PAK_BLOCK]) {
    return joybus_data_crc(data);
}

int n64_pak_build_read(uint8_t out[N64_PAK_READ_CMD_LEN], uint16_t addr) {
    uint16_t f = n64_pak_addr_with_crc(addr);
    out[0] = 0x02;
    out[1] = (uint8_t)(f >> 8);
    out[2] = (uint8_t)f;
    return N64_PAK_READ_CMD_LEN;
}

int n64_pak_build_write(uint8_t out[N64_PAK_WRITE_CMD_LEN], uint16_t addr, const uint8_t data[N64_PAK_BLOCK]) {
    uint16_t f = n64_pak_addr_with_crc(addr);
    out[0] = 0x03;
    out[1] = (uint8_t)(f >> 8);
    out[2] = (uint8_t)f;
    memcpy(&out[3], data, N64_PAK_BLOCK);
    return N64_PAK_WRITE_CMD_LEN;
}

int n64_pak_build_write_fill(uint8_t out[N64_PAK_WRITE_CMD_LEN], uint16_t addr, uint8_t fill) {
    uint8_t block[N64_PAK_BLOCK];
    memset(block, fill, sizeof(block));
    return n64_pak_build_write(out, addr, block);
}
