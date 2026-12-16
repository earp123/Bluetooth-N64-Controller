#include "joybus_n64.h"
#include "joybus_crc.h"

#include <string.h>

JOYBUS_RAMFUNC int n64_cmd_len(uint8_t cmd) {
    switch (cmd) {
        case N64_CMD_INFO: case N64_CMD_RESET: case N64_CMD_POLL: return 1;
        case N64_CMD_READ_PAK:  return 3;    // cmd + address word
        case N64_CMD_WRITE_PAK: return 35;   // cmd + address word + 32 data bytes
        default: return -1;
    }
}

JOYBUS_RAMFUNC int n64_reply_len(uint8_t cmd) {
    switch (cmd) {
        case N64_CMD_INFO: case N64_CMD_RESET: return 3;
        case N64_CMD_POLL:      return 4;
        case N64_CMD_READ_PAK:  return 33;   // 32 data bytes + CRC
        case N64_CMD_WRITE_PAK: return 1;    // CRC
        default: return -1;
    }
}

JOYBUS_RAMFUNC void n64_controller_init(n64_controller_t *c) {
    memset(c, 0, sizeof(*c));
}

JOYBUS_RAMFUNC static void set_rumble(n64_controller_t *c, bool on) {
    if (c->rumble == on) return;
    c->rumble = on;
    if (c->rumble_cb) c->rumble_cb(c, on, c->rumble_user);
}

JOYBUS_RAMFUNC int n64_controller_handle(n64_controller_t *c, const uint8_t *cmd, size_t len, uint8_t *out) {
    if (len < 1 || (int)len != n64_cmd_len(cmd[0])) { c->n_unknown++; return 0; }
    n64_pak_t pak = (n64_pak_t)c->pak;
    if (pak != N64_PAK_RUMBLE) set_rumble(c, false);   // pak pulled while buzzing

    switch (cmd[0]) {
        case N64_CMD_POLL: {
            uint32_t w = c->state;
            memcpy(out, &w, 4);
            c->n_poll++;
            return 4;
        }
        case N64_CMD_INFO:
        case N64_CMD_RESET:
            out[0] = N64_ID_HI;
            out[1] = N64_ID_LO;
            out[2] = (pak != N64_PAK_NONE ? N64_STATUS_PAK_PRESENT : N64_STATUS_NO_PAK)
                   | (c->addr_crc_err ? N64_STATUS_ADDR_CRC_ERR : 0);
            c->addr_crc_err = false;
            c->n_info++;
            return 3;

        case N64_CMD_READ_PAK:
        case N64_CMD_WRITE_PAK: {
            uint16_t addr;
            bool ok = joybus_addr_decode((uint16_t)(cmd[1] << 8 | cmd[2]), &addr);
            if (!ok) { c->addr_crc_err = true; c->n_bad_addr++; }
            bool read = cmd[0] == N64_CMD_READ_PAK;
            uint8_t *crc_out = read ? &out[JOYBUS_PAK_BLOCK] : &out[0];
            const uint8_t *block = read ? out : &cmd[3];

            if (read) {
                c->n_read++;
                uint8_t v = 0;
                if (ok && pak == N64_PAK_RUMBLE && addr >= 0x8000 && addr < 0x9000) v = c->probe;
                memset(out, v, JOYBUS_PAK_BLOCK);
            } else {
                c->n_write++;
                if (ok && pak == N64_PAK_RUMBLE) {
                    if (addr >= 0x8000 && addr < 0x9000) c->probe = cmd[3] == 0x80 ? 0x80 : 0x00;
                    else if (addr >= 0xC000 && addr < 0xD000) set_rumble(c, cmd[3] & 1);
                }
            }
            uint8_t crc = joybus_data_crc(block);
            // no pak: the CRC comes back inverted, which is how the console's
            // library tells "absent" from "present" (libdragon does the same)
            *crc_out = pak == N64_PAK_NONE ? (uint8_t)~crc : crc;
            return read ? JOYBUS_PAK_BLOCK + 1 : 1;
        }
        default:
            c->n_unknown++;
            return 0;
    }
}
