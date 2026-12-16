// Capture Pico: polls an original N64 controller over Joybus (host role) and
// publishes its state over BLE (GATT peripheral, notify on change).
//
// Battery powered. Also exposes the standard Battery Service (VSYS voltage,
// 1S LiPo curve) and drives the on-board LED as a status light.
//
// Wiring: controller data -> GP16 with a 1 kOhm pull-up to 3V3, controller
// 3V3 and GND from the Pico, battery into VSYS. See docs/hardware.md.

#include <stdio.h>
#include <string.h>

#include "btstack.h"
#include "ble/gatt-service/battery_service_server.h"
#include "hardware/adc.h"
#include "hardware/watchdog.h"
#include "pico/btstack_cyw43.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"

#include "bridge.h"              // generated from bridge.gatt
#include "bridge_protocol.h"
#include "joybus.h"

// ---- tuning -----------------------------------------------------------------------
#define POLL_MS_LINKED      2    // controller poll period while a central is subscribed
#define POLL_MS_IDLE        20   // ... otherwise (only to track plug/unplug)
#define MISSES_TO_UNPLUG    5    // consecutive unanswered polls before "unplugged"
#define BATTERY_PERIOD_MS   10000
#define STATS_PERIOD_MS     10000
#define WATCHDOG_MS         1000

// 1S LiPo on VSYS: piecewise-linear discharge curve, mV -> %.
static const uint16_t lipo_mv[]  = { 3300, 3600, 3700, 3750, 3800, 3900, 4000, 4100, 4200 };
static const uint8_t  lipo_pct[] = {    0,    5,   15,   25,   40,   60,   75,   90,  100 };

#define STATE_VALUE_HANDLE  ATT_CHARACTERISTIC_8e4a6c91_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_VALUE_HANDLE
#define STATE_CCC_HANDLE    ATT_CHARACTERISTIC_8e4a6c91_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_CLIENT_CONFIGURATION_HANDLE
#define RUMBLE_VALUE_HANDLE ATT_CHARACTERISTIC_8e4a6c92_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_VALUE_HANDLE

// ---- joybus side (PIO IRQ writes, run loop reads) --------------------------------
// The run loop sends one command per tick and records it in pending_cmd; the IRQ
// accepts only a reply of the right length for that command.
static joybus_t bus;
static volatile uint8_t  pending_cmd = 0xFE;   // none
static volatile bool     reply_ok;             // set by the IRQ, cleared by the run loop
static volatile uint32_t latest_state;         // n64_state_t.word from the last good poll
static volatile uint8_t  pak_status;           // 3rd byte of the 0x00 reply
static volatile uint32_t bad_replies;

static void on_frame(joybus_t *jb, const joybus_frame_t *f, void *user) {
    (void)jb; (void)user;
    uint8_t b[JOYBUS_MAX_FRAME_BYTES];
    int n = joybus_frame_bytes(f, b, sizeof(b));
    uint8_t cmd = pending_cmd;
    pending_cmd = 0xFE;

    if (!f->overflow && cmd == N64_CMD_POLL && n == 4) {
        n64_state_t s;
        memcpy(s.raw, b, 4);
        latest_state = s.word;
        reply_ok = true;
    } else if (!f->overflow && (cmd == N64_CMD_INFO || cmd == N64_CMD_RESET) && n == 3
               && b[0] == N64_ID_HI && b[1] == N64_ID_LO) {
        pak_status = b[2];
        reply_ok = true;
    } else {
        bad_replies++;
    }
}

// ---- controller state machine (run loop) -----------------------------------------
static bool     controller_present;
static uint32_t misses;
static uint32_t polls_sent, polls_ok;

static void controller_tick(void) {
    if (reply_ok) {
        reply_ok = false;
        misses = 0;
        polls_ok++;
        if (!controller_present) {
            controller_present = true;
            printf("controller: present (pak status 0x%02x)\n", pak_status);
        }
    } else if (polls_sent && ++misses >= MISSES_TO_UNPLUG && controller_present) {
        controller_present = false;
        latest_state = 0;                  // neutral
        printf("controller: unplugged\n");
    }

    if (joybus_tx_busy(&bus)) return;      // still mid-frame; try next tick
    // Absent: identify (0x00) until a real controller answers, then poll (0x01).
    uint8_t cmd = controller_present ? N64_CMD_POLL : N64_CMD_INFO;
    pending_cmd = cmd;
    if (joybus_send(&bus, &cmd, 1, JOYBUS_STOP_AS_HOST)) polls_sent++;
    else pending_cmd = 0xFE;
}

// ---- battery (VSYS on ADC3; GPIO29 is shared with the CYW43 SPI clock) ------------
static uint16_t vsys_mv;

static uint16_t read_vsys_mv(void) {
    cyw43_thread_enter();                  // keep the CYW43 driver off GPIO29
    adc_gpio_init(PICO_VSYS_PIN);
    adc_select_input(PICO_VSYS_PIN - 26);
    (void)adc_read(); (void)adc_read();    // first conversions after a mux change read low
    uint32_t sum = 0;
    for (int i = 0; i < 8; i++) sum += adc_read();
    cyw43_thread_exit();                   // the driver reclaims the pin on its next transfer
    // VSYS / 3 divider, 3.3 V reference, 12 bit
    return (uint16_t)((sum / 8) * 3u * 3300u / 4096u);
}

static uint8_t lipo_percent(uint16_t mv) {
    if (mv <= lipo_mv[0]) return 0;
    for (size_t i = 1; i < sizeof(lipo_mv) / sizeof(lipo_mv[0]); i++) {
        if (mv <= lipo_mv[i]) {
            uint32_t span = lipo_mv[i] - lipo_mv[i - 1];
            return (uint8_t)(lipo_pct[i - 1] + (lipo_pct[i] - lipo_pct[i - 1]) * (mv - lipo_mv[i - 1]) / span);
        }
    }
    return 100;
}

static void battery_update(void) {
    vsys_mv = read_vsys_mv();
    battery_service_server_set_battery_value(lipo_percent(vsys_mv));   // notifies if subscribed
}

// ---- BLE side ----------------------------------------------------------------------
static btstack_packet_callback_registration_t hci_event_cb;
static btstack_timer_source_t tick_timer;
static hci_con_handle_t con_handle = HCI_CON_HANDLE_INVALID;
static bool notifications_enabled;
static n64_state_t sent_state;              // last value pushed to the central
static uint32_t notifies_sent;
static uint8_t  rumble_cmd;                 // last value written to the rumble char (v1: unused)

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

// LED: short blink = waiting for the receiver, slow flash = linked but no
// controller, solid = linked and streaming.
static void led_update(uint32_t now) {
    static int led = -1;
    int want;
    if (!notifications_enabled)  want = (now % 1000) < 80;
    else if (!controller_present) want = (now % 500) < 250;
    else                          want = 1;
    if (want != led) {
        led = want;
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, want);
    }
}

static void tick_handler(btstack_timer_source_t *ts) {
    uint32_t now = btstack_run_loop_get_time_ms();
    static uint32_t next_battery, next_stats;

    watchdog_update();
    controller_tick();

    // push a change to the central (one notify per connection event at most)
    if (con_handle != HCI_CON_HANDLE_INVALID && notifications_enabled && latest_state != sent_state.word) {
        att_server_request_can_send_now_event(con_handle);
    }

    if ((int32_t)(now - next_battery) >= 0) {
        next_battery = now + BATTERY_PERIOD_MS;
        battery_update();
    }
    if ((int32_t)(now - next_stats) >= 0) {
        next_stats = now + STATS_PERIOD_MS;
        printf("stats: polls %lu ok %lu bad %lu notifies %lu frames %lu ovf %lu vsys %u mV\n",
               (unsigned long)polls_sent, (unsigned long)polls_ok, (unsigned long)bad_replies,
               (unsigned long)notifies_sent, (unsigned long)bus.stats_frames,
               (unsigned long)bus.stats_overflow, vsys_mv);
    }
    led_update(now);

    btstack_run_loop_set_timer(ts, notifications_enabled ? POLL_MS_LINKED : POLL_MS_IDLE);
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

            watchdog_enable(WATCHDOG_MS, true);
            btstack_run_loop_set_timer_handler(&tick_timer, tick_handler);
            btstack_run_loop_set_timer(&tick_timer, POLL_MS_IDLE);
            btstack_run_loop_add_timer(&tick_timer);
            break;

        case ATT_EVENT_CONNECTED:
            con_handle = att_event_connected_get_handle(packet);
            notifications_enabled = false;
            sent_state.word = 0xFFFFFFFF;   // force a first notify
            // ask for the tightest interval; the central usually sets it anyway
            gap_request_connection_parameter_update(con_handle,
                BRIDGE_CONN_INTERVAL_MIN, BRIDGE_CONN_INTERVAL_MAX,
                BRIDGE_CONN_LATENCY, BRIDGE_SUPERVISION_TO);
            printf("central connected\n");
            break;

        case ATT_EVENT_CAN_SEND_NOW:
            if (con_handle == HCI_CON_HANDLE_INVALID) break;
            sent_state.word = latest_state;
            if (att_server_notify(con_handle, STATE_VALUE_HANDLE, sent_state.raw, sizeof(sent_state.raw)) == ERROR_CODE_SUCCESS) {
                notifies_sent++;
            } else {
                sent_state.word = 0xFFFFFFFF;   // retry on the next tick
            }
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            con_handle = HCI_CON_HANDLE_INVALID;
            notifications_enabled = false;
            printf("central disconnected (reason 0x%02x)\n",
                   hci_event_disconnection_complete_get_reason(packet));
            // BTstack resumes advertising by itself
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
    if (att_handle == STATE_CCC_HANDLE && buffer_size >= 2) {
        notifications_enabled = little_endian_read_16(buffer, 0) == GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION;
        printf("notifications %s\n", notifications_enabled ? "on" : "off");
        if (notifications_enabled) sent_state.word = 0xFFFFFFFF;
        return 0;
    }
    if (att_handle == RUMBLE_VALUE_HANDLE && buffer_size >= 1) {
        rumble_cmd = buffer[0];             // v1: no pak support; see docs/engine.md
        return 0;
    }
    return 0;
}

int main(void) {
    stdio_init_all();

    if (watchdog_caused_reboot()) printf("rebooted by watchdog\n");

    if (!joybus_init(&bus, JOYBUS_PIN)) {
        while (true) { printf("joybus_init failed\n"); sleep_ms(1000); }
    }
    joybus_set_rx_callback(&bus, on_frame, NULL);

    if (cyw43_arch_init()) {
        while (true) { printf("cyw43_arch_init failed\n"); sleep_ms(1000); }
    }
    adc_init();

    l2cap_init();
    sm_init();
    att_server_init(profile_data, att_read_callback, att_write_callback);
    battery_service_server_init(lipo_percent(read_vsys_mv()));

    hci_event_cb.callback = &packet_handler;
    hci_add_event_handler(&hci_event_cb);
    att_server_register_packet_handler(packet_handler);

    hci_power_control(HCI_POWER_ON);

    // BT runs in the background (async context); the tick timer does the rest.
    btstack_run_loop_execute();
    return 0;
}
