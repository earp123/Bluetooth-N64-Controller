#include "n64_pak.h"

#include <string.h>

uint16_t n64_pak_addr_with_crc(uint16_t addr) {
    // xor contribution of address bits 15..5 (bit 15 -> 0x01 ... bit 5 -> 0x15)
    static const uint8_t xor_table[16] = {
        0, 0, 0, 0, 0, 0x15, 0x1F, 0x0B, 0x16, 0x19, 0x07, 0x0E, 0x1C, 0x0D, 0x1A, 0x01,
    };
    addr &= (uint16_t)~0x1Fu;
    uint8_t crc = 0;
    for (int i = 15; i >= 5; i--) {
        if ((addr >> i) & 1u) crc ^= xor_table[i];
    }
    return (uint16_t)(addr | (crc & 0x1Fu));
}

bool n64_pak_addr_crc_ok(uint16_t field) {
    return n64_pak_addr_with_crc(field) == field;
}

uint8_t n64_pak_data_crc(const uint8_t data[N64_PAK_BLOCK]) {
    uint8_t crc = 0;
    for (int i = 0; i <= N64_PAK_BLOCK; i++) {
        for (int j = 7; j >= 0; j--) {
            uint8_t x = (crc & 0x80u) ? 0x85u : 0u;
            crc = (uint8_t)(crc << 1);
            if (i < N64_PAK_BLOCK && (data[i] & (1u << j))) crc |= 1u;
            crc ^= x;
        }
    }
    return crc;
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
