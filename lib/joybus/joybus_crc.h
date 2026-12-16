// Joybus accessory (pak) checksums. Pure C, no Pico headers: unit-tested on
// the host (tests/joybus).
#ifndef JOYBUS_CRC_H
#define JOYBUS_CRC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The firmware build defines JOYBUS_RAMFUNC to place these in RAM (they run
// in the time-critical bus loop); host builds leave it empty.
#ifndef JOYBUS_RAMFUNC
#define JOYBUS_RAMFUNC
#endif

#define JOYBUS_PAK_BLOCK 32     // bytes per 0x02 read / 0x03 write

// 5-bit address checksum over address bits 15..5 (the console sends
// (addr & 0xFFE0) | checksum).
uint8_t  joybus_addr_crc(uint16_t addr);
// Full 16-bit address word as sent on the wire.
uint16_t joybus_addr_encode(uint16_t addr);
// Split a received address word; returns true if the checksum matches.
bool     joybus_addr_decode(uint16_t word, uint16_t *addr);

// 8-bit data CRC (poly 0x85, seed 0) over a 32-byte block, as returned by the
// pak after a read (byte 33) or a write (the single reply byte).
uint8_t  joybus_data_crc(const uint8_t block[JOYBUS_PAK_BLOCK]);

#endif
