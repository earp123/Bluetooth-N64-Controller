// Shared between the two Picos: N64 wire protocol constants and the BLE
// contract the capture side publishes / the emulator side consumes.
#ifndef BRIDGE_PROTOCOL_H
#define BRIDGE_PROTOCOL_H

#include <stdint.h>

// ---- pins -------------------------------------------------------------------
#define JOYBUS_PIN              16     // GP16: the data line on both boards

// ---- N64 commands -------------------------------------------------------------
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
#define N64_STATUS_PAK_REMOVED  0x04   // "pak was pulled since last poll" latch

// ---- 0x01 poll reply, 4 bytes -----------------------------------------------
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

// ---- BLE (contract v2) ---------------------------------------------------------------
// Capture Pico = GATT server (peripheral). Emulator Pico = GATT client (central).
// Owned by the capture side; change only together with the receiver.
//
//   service  8e4a6c90-...   N64 bridge (128-bit UUID in the ADV data, not the scan response)
//   report   8e4a6c91-...   READ | NOTIFY, 8 bytes bridge_report_t. Notified on any
//                           change; seq increments on every notify. Encrypted link required.
//   rumble   8e4a6c92-...   WRITE_WITHOUT_RESPONSE, 1 byte: 0 = off, 1 = on. Ignored
//                           unless the report says a rumble pak is present.
//   info     8e4a6c93-...   READ, 4 bytes bridge_info_t. Central checks protocol_version
//                           and disconnects on mismatch.
//
// Bonding: LE Secure Connections, Just Works. After bonding each side accepts
// only its bonded peer. The capture side opens a 60 s pairing window when it
// has no bond, or when the re-pair gesture is held on the controller
// (L + R + Z + D-up for 3 s); while the window is open the ADV manufacturer
// data carries BRIDGE_ADV_PAIRING. A central with no bond connects only to an
// advertiser showing that flag.
#define BRIDGE_PROTOCOL_VERSION 2

#define BRIDGE_UUID_SERVICE  0x8e,0x4a,0x6c,0x90,0x0b,0x2d,0x4c,0x5a,0x9a,0x7e,0x3f,0x1d,0x2b,0x8c,0x6e,0x54
#define BRIDGE_UUID_REPORT   0x8e,0x4a,0x6c,0x91,0x0b,0x2d,0x4c,0x5a,0x9a,0x7e,0x3f,0x1d,0x2b,0x8c,0x6e,0x54
#define BRIDGE_UUID_STATE    BRIDGE_UUID_REPORT     // v1 name
#define BRIDGE_UUID_RUMBLE   0x8e,0x4a,0x6c,0x92,0x0b,0x2d,0x4c,0x5a,0x9a,0x7e,0x3f,0x1d,0x2b,0x8c,0x6e,0x54
#define BRIDGE_UUID_INFO     0x8e,0x4a,0x6c,0x93,0x0b,0x2d,0x4c,0x5a,0x9a,0x7e,0x3f,0x1d,0x2b,0x8c,0x6e,0x54

#define BRIDGE_DEVICE_NAME   "N64 Bridge"

// report.flags
#define BRIDGE_FLAG_CONTROLLER     0x01    // controller answering; else state is neutral
#define BRIDGE_FLAG_PAK            0x02    // something is in the pak slot
#define BRIDGE_FLAG_PAK_TYPE_SHIFT 2       // bits 2-3: bridge_pak_t
#define BRIDGE_FLAG_PAK_TYPE_MASK  0x0C
#define BRIDGE_FLAG_LOW_BATTERY    0x10

typedef enum {
    BRIDGE_PAK_NONE     = 0,
    BRIDGE_PAK_RUMBLE   = 1,
    BRIDGE_PAK_OTHER    = 2,   // memory pak or unidentified
    BRIDGE_PAK_TRANSFER = 3,
} bridge_pak_t;

typedef struct __attribute__((packed)) {
    uint8_t seq;
    uint8_t flags;
    uint8_t state[4];          // n64_state_t.raw, exactly as the controller sent it
    uint8_t battery_percent;   // 0-100, 0xFF = unknown
    uint8_t reserved;          // 0
} bridge_report_t;

typedef struct __attribute__((packed)) {
    uint8_t protocol_version;  // BRIDGE_PROTOCOL_VERSION
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t board_id;
} bridge_info_t;

_Static_assert(sizeof(bridge_report_t) == 8, "report is 8 bytes on air");
_Static_assert(sizeof(bridge_info_t) == 4, "info is 4 bytes on air");

// ADV manufacturer-specific data: AD type 0xFF, company id (LE), version, adv flags
#define BRIDGE_ADV_COMPANY_ID   0xFFFF     // "no company" test id until a real one is assigned
#define BRIDGE_ADV_PAIRING      0x01

// Connection interval, units of 1.25 ms. 6 = 7.5 ms, the BLE minimum.
#define BRIDGE_CONN_INTERVAL_MIN  6
#define BRIDGE_CONN_INTERVAL_MAX  6
#define BRIDGE_CONN_LATENCY       0
#define BRIDGE_SUPERVISION_TO     20     // units of 10 ms -> 200 ms

#endif
