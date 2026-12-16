// N64 controller-port protocol: commands, lengths, state layout and a
// complete controller (+ optional rumble pak) device model. Pure C, no Pico
// headers: unit-tested on the host (tests/joybus).
#ifndef JOYBUS_N64_H
#define JOYBUS_N64_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- commands ------------------------------------------------------------------
#define N64_CMD_INFO            0x00
#define N64_CMD_POLL            0x01
#define N64_CMD_READ_PAK        0x02
#define N64_CMD_WRITE_PAK       0x03
#define N64_CMD_RESET           0xFF

// 0x00 / 0xFF reply: 0x05 0x00 <status>
#define N64_ID_HI               0x05
#define N64_ID_LO               0x00
#define N64_STATUS_PAK_PRESENT  0x01
#define N64_STATUS_NO_PAK       0x02
#define N64_STATUS_ADDR_CRC_ERR 0x04   // previous pak command had a bad address checksum
#define N64_STATUS_PAK_REMOVED  N64_STATUS_ADDR_CRC_ERR // same bit; libraries also read it as "pak changed"

// pak address map (rumble pak)
#define N64_PAK_PROBE_ADDR      0x8000 // 0x8000-0x8FFF: write 0x80 / read back 0x80 = rumble pak
#define N64_PAK_RUMBLE_ADDR     0xC000 // 0xC000-0xCFFF: write 0x01 = motor on, 0x00 = off

// Full command length in bytes (command byte included) / reply length in
// bytes, or -1 for commands we don't know.
int n64_cmd_len(uint8_t cmd);
int n64_reply_len(uint8_t cmd);

// ---- 0x01 poll reply, 4 bytes ----------------------------------------------------
// Byte order is wire order. Bitfields are LSB-first on the RP2040 and on
// x86/ARM hosts (GCC/Clang), which is what this layout assumes.
typedef union {
    uint8_t  raw[4];
    uint32_t word;
    struct {
        // byte 0
        uint8_t dpad_right : 1;
        uint8_t dpad_left  : 1;
        uint8_t dpad_down  : 1;
        uint8_t dpad_up    : 1;
        uint8_t start      : 1;
        uint8_t z          : 1;
        uint8_t b          : 1;
        uint8_t a          : 1;
        // byte 1
        uint8_t c_right    : 1;
        uint8_t c_left     : 1;
        uint8_t c_down     : 1;
        uint8_t c_up       : 1;
        uint8_t r          : 1;
        uint8_t l          : 1;
        uint8_t reserved   : 1;
        uint8_t reset      : 1;      // L+R+Start pressed
        // bytes 2, 3
        int8_t  stick_x;
        int8_t  stick_y;
    } b;
} n64_state_t;

// ---- device model ------------------------------------------------------------------
typedef enum {
    N64_PAK_NONE = 0,
    N64_PAK_RUMBLE,
} n64_pak_t;

typedef struct n64_controller n64_controller_t;
typedef void (*n64_rumble_cb_t)(n64_controller_t *c, bool on, void *user);

struct n64_controller {
    // inputs (written by the application, read when the console polls)
    volatile uint32_t state;        // n64_state_t.word
    volatile uint8_t  pak;          // n64_pak_t
    // pak emulation state
    uint8_t  probe;                 // rumble pak: value latched by a write to 0x8000
    bool     rumble;
    bool     addr_crc_err;
    n64_rumble_cb_t rumble_cb;      // called from the bus loop: keep it short
    void    *rumble_user;
    // counters
    uint32_t n_info, n_poll, n_read, n_write, n_bad_addr, n_unknown;
};

void n64_controller_init(n64_controller_t *c);

// Device-side command handler. cmd/len is one complete command (len ==
// n64_cmd_len(cmd[0])). Writes the reply into out (>= 33 bytes) and returns
// its length, or 0 to stay silent.
int  n64_controller_handle(n64_controller_t *c, const uint8_t *cmd, size_t len, uint8_t *out);

#endif
