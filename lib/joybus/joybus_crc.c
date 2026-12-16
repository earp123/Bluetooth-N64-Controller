#include "joybus_crc.h"

// XOR contribution of address bits 15..5 (n64brew "Joybus Protocol").
static uint8_t addr_xor[11] = {           // non-const: lives in RAM on the target
    0x01, 0x1A, 0x0D, 0x1C, 0x0E, 0x07, 0x19, 0x16, 0x0B, 0x1F, 0x15,
};

JOYBUS_RAMFUNC uint8_t joybus_addr_crc(uint16_t addr) {
    uint8_t c = 0;
    for (int i = 0; i < 11; i++) {
        if (addr & (0x8000u >> i)) c ^= addr_xor[i];
    }
    return c;
}

JOYBUS_RAMFUNC uint16_t joybus_addr_encode(uint16_t addr) {
    addr &= 0xFFE0u;
    return (uint16_t)(addr | joybus_addr_crc(addr));
}

JOYBUS_RAMFUNC bool joybus_addr_decode(uint16_t word, uint16_t *addr) {
    uint16_t a = word & 0xFFE0u;
    if (addr) *addr = a;
    return (word & 0x1Fu) == joybus_addr_crc(a);
}

JOYBUS_RAMFUNC uint8_t joybus_data_crc(const uint8_t block[JOYBUS_PAK_BLOCK]) {
    uint8_t crc = 0;
    for (int i = 0; i <= JOYBUS_PAK_BLOCK; i++) {          // one extra zero byte flushes the register
        uint8_t b = i < JOYBUS_PAK_BLOCK ? block[i] : 0;
        for (int bit = 7; bit >= 0; bit--) {
            uint8_t tap = (crc & 0x80) ? 0x85 : 0x00;
            crc = (uint8_t)((crc << 1) | ((b >> bit) & 1));
            crc ^= tap;
        }
    }
    return crc;
}
