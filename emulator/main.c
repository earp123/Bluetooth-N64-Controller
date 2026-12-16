// Emulator Pico: looks like an N64 controller to the console (Joybus device
// role) and takes its button state from the capture Pico over BLE (GATT
// central, subscribed to the state characteristic).
//
// The console's command is answered from a cached state inside the PIO IRQ, so
// BLE latency never sits in the Joybus timing path. The Joybus side runs on
// core 1 from RAM; BTstack + the CYW43 driver own core 0. Nothing core 0 does
// (radio IRQs, critical sections, flash writes aside) can delay a reply.
//
// Wiring: console data -> GP16, console GND -> GND. The console supplies the
// pull-up. Power from USB, or from the console's 3V3 into VSYS through a
// Schottky diode (never straight into the Pico's 3V3 pin). See docs/hardware.md.

#include <stdio.h>
#include <string.h>

#include "btstack.h"
#include "pico/btstack_cyw43.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "bridge_protocol.h"
#include "joybus.h"

// ---- joybus side (PIO IRQ context) -------------------------------------------
static joybus_t bus;
static volatile uint32_t cached_state;              // n64_state_t.word, written by BLE
static uint8_t identity[3] = { N64_ID_HI, N64_ID_LO, N64_STATUS_NO_PAK };   // non-const: RAM, not XIP
static volatile uint32_t polls_answered, cmds_info, cmds_unknown, tx_refused;

static void __not_in_flash_func(on_frame)(joybus_t *jb, const joybus_frame_t *f, void *user) {
    (void)user;
    uint8_t bytes[JOYBUS_MAX_FRAME_BYTES];
    int n = joybus_frame_bytes(f, bytes, sizeof(bytes));
    if (n < 1) return;

    switch (bytes[0]) {
        case N64_CMD_POLL: {
            n64_state_t s = { .word = cached_state };
            if (joybus_send(jb, s.raw, sizeof(s.raw), JOYBUS_STOP_AS_DEVICE)) polls_answered++;
            else tx_refused++;
            break;
        }
        case N64_CMD_INFO:
        case N64_CMD_RESET:
            if (joybus_send(jb, identity, sizeof(identity), JOYBUS_STOP_AS_DEVICE)) cmds_info++;
            else tx_refused++;
            break;
        default:
            // 0x02 / 0x03 pak access: we report "no pak", so these should not come
            cmds_unknown++;
            break;
    }
}

// ---- BLE central ------------------------------------------------------------
static const uint8_t service_uuid[16] = { BRIDGE_UUID_SERVICE };
static const uint8_t state_uuid[16]   = { BRIDGE_UUID_STATE };

static btstack_packet_callback_registration_t hci_event_cb;
static gatt_client_notification_t notification_listener;
static hci_con_handle_t con_handle = HCI_CON_HANDLE_INVALID;
static gatt_client_service_t        bridge_service;
static gatt_client_characteristic_t state_char;
static enum { DISC_SERVICE, DISC_CHAR, DISC_SUBSCRIBE, DISC_READ, DISC_DONE } disc_state;
static bool service_found, char_found, connecting;

static btstack_timer_source_t connect_timer, stats_timer;
#define CONNECT_TIMEOUT_MS  3000    // capture board vanished mid-connect: give up and rescan
#define STATS_PERIOD_MS     2000

static void start_scan(void) {
    printf("scanning for \"%s\"\n", BRIDGE_DEVICE_NAME);
    gap_set_scan_parameters(0 /*passive*/, 0x0030, 0x0030);
    gap_start_scan();
}

static void handle_gatt_client_event(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)packet_type; (void)channel; (void)size;
    switch (hci_event_packet_get_type(packet)) {
        case GATT_EVENT_SERVICE_QUERY_RESULT:
            gatt_event_service_query_result_get_service(packet, &bridge_service);
            service_found = true;
            break;

        case GATT_EVENT_CHARACTERISTIC_QUERY_RESULT:
            gatt_event_characteristic_query_result_get_characteristic(packet, &state_char);
            char_found = true;
            break;

        case GATT_EVENT_QUERY_COMPLETE:
            if (gatt_event_query_complete_get_att_status(packet) != ATT_ERROR_SUCCESS) {
                printf("gatt query failed: 0x%02x\n", gatt_event_query_complete_get_att_status(packet));
                gap_disconnect(con_handle);
                break;
            }
            switch (disc_state) {
                case DISC_SERVICE:
                    if (!service_found) { printf("no bridge service\n"); gap_disconnect(con_handle); break; }
                    disc_state = DISC_CHAR;
                    gatt_client_discover_characteristics_for_service_by_uuid128(
                        handle_gatt_client_event, con_handle, &bridge_service, state_uuid);
                    break;
                case DISC_CHAR:
                    if (!char_found) { printf("no state characteristic\n"); gap_disconnect(con_handle); break; }
                    disc_state = DISC_SUBSCRIBE;
                    gatt_client_listen_for_characteristic_value_updates(
                        &notification_listener, handle_gatt_client_event, con_handle, &state_char);
                    gatt_client_write_client_characteristic_configuration(
                        handle_gatt_client_event, con_handle, &state_char,
                        GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION);
                    break;
                case DISC_SUBSCRIBE:
                    // notifications only carry changes: fetch whatever is held right now
                    disc_state = DISC_READ;
                    gatt_client_read_value_of_characteristic(handle_gatt_client_event, con_handle, &state_char);
                    break;
                case DISC_READ:
                    disc_state = DISC_DONE;
                    printf("subscribed; bridge live\n");
                    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
                    break;
                default:
                    break;
            }
            break;

        case GATT_EVENT_CHARACTERISTIC_VALUE_QUERY_RESULT:
            if (gatt_event_characteristic_value_query_result_get_value_length(packet) == 4) {
                n64_state_t s;
                memcpy(s.raw, gatt_event_characteristic_value_query_result_get_value(packet), 4);
                cached_state = s.word;
            }
            break;

        case GATT_EVENT_NOTIFICATION: {
            const uint8_t *v = gatt_event_notification_get_value(packet);
            if (gatt_event_notification_get_value_length(packet) == 4) {
                n64_state_t s;
                memcpy(s.raw, v, 4);
                cached_state = s.word;      // single 32-bit store: atomic vs the PIO IRQ
            }
            break;
        }

        default:
            break;
    }
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel; (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING) break;
            // every connection we initiate uses the minimum interval
            gap_set_connection_parameters(0x0060, 0x0030,
                BRIDGE_CONN_INTERVAL_MIN, BRIDGE_CONN_INTERVAL_MAX,
                BRIDGE_CONN_LATENCY, BRIDGE_SUPERVISION_TO, 0, 0);
            start_scan();
            break;

        case GAP_EVENT_ADVERTISING_REPORT: {
            if (connecting) break;          // reports still queued after gap_stop_scan()
            uint8_t len = gap_event_advertising_report_get_data_length(packet);
            const uint8_t *data = gap_event_advertising_report_get_data(packet);
            if (!ad_data_contains_uuid128(len, (uint8_t *)data, (uint8_t *)service_uuid)) break;
            bd_addr_t addr;
            gap_event_advertising_report_get_address(packet, addr);
            bd_addr_type_t addr_type = gap_event_advertising_report_get_address_type(packet);
            printf("found bridge at %s, connecting\n", bd_addr_to_str(addr));
            gap_stop_scan();
            connecting = true;
            gap_connect(addr, addr_type);
            btstack_run_loop_set_timer(&connect_timer, CONNECT_TIMEOUT_MS);
            btstack_run_loop_add_timer(&connect_timer);
            break;
        }

        case HCI_EVENT_META_GAP:
            if (hci_event_gap_meta_get_subevent_code(packet) != GAP_SUBEVENT_LE_CONNECTION_COMPLETE) break;
            btstack_run_loop_remove_timer(&connect_timer);
            connecting = false;
            if (gap_subevent_le_connection_complete_get_status(packet) != ERROR_CODE_SUCCESS) {
                printf("connect failed: 0x%02x\n", gap_subevent_le_connection_complete_get_status(packet));
                start_scan();
                break;
            }
            con_handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
            printf("connected, interval %u x 1.25 ms\n",
                   gap_subevent_le_connection_complete_get_conn_interval(packet));
            service_found = char_found = false;
            disc_state = DISC_SERVICE;
            gatt_client_discover_primary_services_by_uuid128(handle_gatt_client_event, con_handle, service_uuid);
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            printf("disconnected\n");
            if (disc_state >= DISC_SUBSCRIBE) {
                gatt_client_stop_listening_for_characteristic_value_updates(&notification_listener);
            }
            disc_state = DISC_SERVICE;
            con_handle = HCI_CON_HANDLE_INVALID;
            cached_state = 0;               // neutral: nothing pressed, stick centred
            cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0);
            start_scan();
            break;

        default:
            break;
    }
}

static void connect_timeout(btstack_timer_source_t *ts) {
    (void)ts;
    printf("connect timed out\n");
    gap_connect_cancel();           // completes with an error status -> start_scan()
}

static void print_stats(btstack_timer_source_t *ts) {
    printf("joybus: %lu polls, %lu info, %lu unknown, %lu refused, %lu bad frames%s\n",
           (unsigned long)polls_answered, (unsigned long)cmds_info, (unsigned long)cmds_unknown,
           (unsigned long)tx_refused, (unsigned long)bus.stats_overflow,
           disc_state == DISC_DONE ? "" : "  [no link: neutral]");
    btstack_run_loop_set_timer(ts, STATS_PERIOD_MS);
    btstack_run_loop_add_timer(ts);
}

// ---- core 1: Joybus device ---------------------------------------------------
#define CORE1_READY 0x4a42u     // "JB"
#define CORE1_FAIL  0xdeadu

static void core1_main(void) {
    // BTstack writes its TLV store with flash_safe_execute(), which pauses this
    // core; without this it would refuse (or crash) while we run from XIP.
    multicore_lockout_victim_init();
    bool ok = joybus_init(&bus, JOYBUS_PIN);   // PIO IRQ is enabled on this core
    if (ok) joybus_set_rx_callback(&bus, on_frame, NULL);
    multicore_fifo_push_blocking(ok ? CORE1_READY : CORE1_FAIL);
    while (true) __wfi();
}

int main(void) {
    stdio_init_all();

    // console sees a neutral controller from here on, BLE or not
    multicore_launch_core1(core1_main);
    if (multicore_fifo_pop_blocking() != CORE1_READY) {
        while (true) { printf("joybus_init failed\n"); sleep_ms(1000); }
    }

    if (cyw43_arch_init()) {
        while (true) { printf("cyw43_arch_init failed\n"); sleep_ms(1000); }
    }

    l2cap_init();
    sm_init();
    gatt_client_init();

    hci_event_cb.callback = &packet_handler;
    hci_add_event_handler(&hci_event_cb);

    btstack_run_loop_set_timer_handler(&connect_timer, connect_timeout);
    btstack_run_loop_set_timer_handler(&stats_timer, print_stats);
    btstack_run_loop_set_timer(&stats_timer, STATS_PERIOD_MS);
    btstack_run_loop_add_timer(&stats_timer);

    hci_power_control(HCI_POWER_ON);

    btstack_run_loop_execute();
    return 0;
}
