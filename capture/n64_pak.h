// Controller pak bus helpers: address/data CRCs and 0x02/0x03 frame builders.
// Pure C (no Pico headers) so it builds and is unit-tested on the host.
//
// TODO: move into lib/joybus once the shared library rework lands, so the
// receiver (which emulates paks to the console) uses the same code.
#ifndef N64_PAK_H
#define N64_PAK_H

#include <stdbool.h>
#include <stdint.h>

#define N64_PAK_BLOCK           32
#define N64_PAK_READ_CMD_LEN    3                       // 0x02 addr_hi addr_lo
#define N64_PAK_READ_REPLY_LEN  (N64_PAK_BLOCK + 1)     // data + data CRC
#define N64_PAK_WRITE_CMD_LEN   (3 + N64_PAK_BLOCK)     // 0x03 addr_hi addr_lo data
#define N64_PAK_WRITE_REPLY_LEN 1                       // data CRC

// Well-known pak addresses
#define N64_PAK_ADDR_ID         0x8000   // accessory identify / enable
#define N64_PAK_ADDR_RUMBLE     0xC000   // rumble motor: all 0x01 = on, all 0x00 = off

// Accessory identify bytes written to / read back from 0x8000
#define N64_PAK_ID_RESET        0xFE
#define N64_PAK_ID_RUMBLE       0x80
#define N64_PAK_ID_TRANSFER     0x84

// Address field: 32-byte aligned address in the top 11 bits, 5-bit CRC below.
uint16_t n64_pak_addr_with_crc(uint16_t addr);
bool     n64_pak_addr_crc_ok(uint16_t field);

// Data CRC over a 32-byte block (poly 0x85, 8 zero bits flushed).
uint8_t  n64_pak_data_crc(const uint8_t data[N64_PAK_BLOCK]);

// Frame builders; return the command length.
int n64_pak_build_read(uint8_t out[N64_PAK_READ_CMD_LEN], uint16_t addr);
int n64_pak_build_write(uint8_t out[N64_PAK_WRITE_CMD_LEN], uint16_t addr, const uint8_t data[N64_PAK_BLOCK]);
int n64_pak_build_write_fill(uint8_t out[N64_PAK_WRITE_CMD_LEN], uint16_t addr, uint8_t fill);

#endif
