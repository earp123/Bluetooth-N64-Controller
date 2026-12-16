// Capture Pico: polls an original N64 controller over Joybus (host role) and
// publishes its state over BLE (GATT peripheral, notify on change).
//
// Wiring: controller data -> GP16 with a 1 kOhm pull-up to 3V3, controller
// 3V3 and GND from the Pico. See docs/hardware.md.

#include <stdio.h>
#include <string.h>

#include "btstack.h"
#include "pico/btstack_cyw43.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"

#include "bridge.h"              // generated from bridge.gatt
#include "bridge_protocol.h"
#include "joybus.h"

#define POLL_PERIOD_MS      5    // controller poll rate; the link runs at 7.5 ms
#define PRESENT_TIMEOUT     4    // polls without a reply before we call it unplugged

#define STATE_VALUE_HANDLE  ATT_CHARACTERISTIC_8e4a6c91_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_VALUE_HANDLE
#define STATE_CCC_HANDLE    ATT_CHARACTERISTIC_8e4a6c91_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_CLIENT_CONFIGURATION_HANDLE
#define RUMBLE_VALUE_HANDLE ATT_CHARACTERISTIC_8e4a6c92_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_VALUE_HANDLE

// ---- joybus side (PIO IRQ context writes, BT context reads) -------------------
static joybus_t bus;
static volatile uint32_t latest_state;      // n64_state_t.word from the last good poll
static volatile uint32_t reply_count;       // bumps on every 4-byte reply
static volatile uint8_t  rumble_cmd;        // last value written to the rumble char

static void on_frame(joybus_t *jb, const joybus_frame_t *f, void *user) {
    (void)jb; (void)user;
    uint8_t bytes[JOYBUS_MAX_FRAME_BYTES];
    int n = joybus_frame_bytes(f, bytes, sizeof(bytes));
    if (n == 4) {                           // reply to 0x01
        n64_state_t s;
        memcpy(s.raw, bytes, 4);
        latest_state = s.word;
        reply_count++;
    }
    // 3-byte replies (0x00 identity) and anything else are ignored for now
}

// ---- BLE side -------------------------------------------------------------------
static btstack_packet_callback_registration_t hci_event_cb;
static btstack_timer_source_t poll_timer;
static hci_con_handle_t con_handle = HCI_CON_HANDLE_INVALID;
static bool notifications_enabled;
static n64_state_t sent_state;              // last value pushed to the central
static uint32_t    seen_reply_count;
static uint32_t    polls_without_reply;
static bool        controller_present;

static const uint8_t adv_data[] = {
    // flags: LE general discoverable, BR/EDR not supported
    0x02, BLUETOOTH_DATA_TYPE_FLAGS, 0x06,
    // complete list of 128-bit service UUIDs (little-endian on air)
    0x11, BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS,
    0x54,0x6e,0x8c,0x2b,0x1d,0x3f,0x7e,0x9a,0x5a,0x4c,0x2d,0x0b,0x90,0x6c,0x4a,0x8e,
};
static const uint8_t scan_resp_data[] = {
    0x0B, BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME, 'N','6','4',' ','B','r','i','d','g','e',
};

static void poll_timer_handler(btstack_timer_source_t *ts) {
    // 1. did the last poll answer?
    uint32_t rc = reply_count;
    if (rc != seen_reply_count) {
        seen_reply_count = rc;
        polls_without_reply = 0;
        if (!controller_present) {
            controller_present = true;
            printf("controller: present\n");
        }
    } else if (controller_present && ++polls_without_reply > PRESENT_TIMEOUT) {
        controller_present = false;
        latest_state = 0;               // neutral
        printf("controller: unplugged\n");
    }

    // 2. push a change to the central (one notify per connection event)
    if (con_handle != HCI_CON_HANDLE_INVALID && notifications_enabled) {
        if (latest_state != sent_state.word) {
            att_server_request_can_send_now_event(con_handle);
        }
    }

    // 3. kick off the next poll
    if (!joybus_tx_busy(&bus)) {
        const uint8_t cmd = N64_CMD_POLL;
        joybus_send(&bus, &cmd, 1, JOYBUS_STOP_AS_HOST);
    }

    btstack_run_loop_set_timer(ts, POLL_PERIOD_MS);
    btstack_run_loop_add_timer(ts);
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel; (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING) break;
            {
                bd_addr_t null_addr;
                memset(null_addr, 0, sizeof(null_addr));
                gap_advertisements_set_params(0x0030, 0x0030, 0, 0, null_addr, 0x07, 0x00);  // 30 ms, undirected
            }
            gap_advertisements_set_data(sizeof(adv_data), (uint8_t *)adv_data);
            gap_scan_response_set_data(sizeof(scan_resp_data), (uint8_t *)scan_resp_data);
            gap_advertisements_enable(1);
            printf("advertising as \"%s\"\n", BRIDGE_DEVICE_NAME);

            btstack_run_loop_set_timer_handler(&poll_timer, poll_timer_handler);
            btstack_run_loop_set_timer(&poll_timer, POLL_PERIOD_MS);
            btstack_run_loop_add_timer(&poll_timer);
            break;

        case ATT_EVENT_CONNECTED:
            con_handle = att_event_connected_get_handle(packet);
            notifications_enabled = false;
            sent_state.word = 0xFFFFFFFF;   // force a first notify
            // ask for the tightest interval; the central usually sets it anyway
            gap_request_connection_parameter_update(con_handle,
                BRIDGE_CONN_INTERVAL_MIN, BRIDGE_CONN_INTERVAL_MAX,
                BRIDGE_CONN_LATENCY, BRIDGE_SUPERVISION_TO);
            cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
            printf("central connected\n");
            break;

        case ATT_EVENT_CAN_SEND_NOW:
            sent_state.word = latest_state;
            att_server_notify(con_handle, STATE_VALUE_HANDLE, sent_state.raw, sizeof(sent_state.raw));
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            con_handle = HCI_CON_HANDLE_INVALID;
            notifications_enabled = false;
            cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0);
            printf("central disconnected\n");
            break;

        default:
            break;
    }
}

static uint16_t att_read_callback(hci_con_handle_t ch, uint16_t att_handle, uint16_t offset,
                                  uint8_t *buffer, uint16_t buffer_size) {
    (void)ch;
    if (att_handle == STATE_VALUE_HANDLE) {
        n64_state_t s = { .word = latest_state };
        return att_read_callback_handle_blob(s.raw, sizeof(s.raw), offset, buffer, buffer_size);
    }
    return 0;
}

static int att_write_callback(hci_con_handle_t ch, uint16_t att_handle, uint16_t transaction_mode,
                              uint16_t offset, uint8_t *buffer, uint16_t buffer_size) {
    (void)ch; (void)transaction_mode; (void)offset;
    if (att_handle == STATE_CCC_HANDLE) {
        notifications_enabled = little_endian_read_16(buffer, 0) == GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION;
        printf("notifications %s\n", notifications_enabled ? "on" : "off");
        if (notifications_enabled) sent_state.word = 0xFFFFFFFF;
        return 0;
    }
    if (att_handle == RUMBLE_VALUE_HANDLE && buffer_size >= 1) {
        rumble_cmd = buffer[0];             // TODO: forward to a rumble pak
        return 0;
    }
    return 0;
}

int main(void) {
    stdio_init_all();

    if (!joybus_init(&bus, JOYBUS_PIN)) {
        while (true) { printf("joybus_init failed\n"); sleep_ms(1000); }
    }
    joybus_set_rx_callback(&bus, on_frame, NULL);

    if (cyw43_arch_init()) {
        while (true) { printf("cyw43_arch_init failed\n"); sleep_ms(1000); }
    }

    l2cap_init();
    sm_init();
    att_server_init(profile_data, att_read_callback, att_write_callback);

    hci_event_cb.callback = &packet_handler;
    hci_add_event_handler(&hci_event_cb);
    att_server_register_packet_handler(packet_handler);

    hci_power_control(HCI_POWER_ON);

    // BT runs in the background (async context); the poll timer does the rest.
    btstack_run_loop_execute();
    return 0;
}
