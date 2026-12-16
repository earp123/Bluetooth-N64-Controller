#include "link.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "btstack.h"
#include "ble/gatt-service/battery_service_server.h"
#include "bridge.h"              // generated from bridge.gatt
#include "version.h"

#define REPORT_VALUE_HANDLE ATT_CHARACTERISTIC_8e4a6c91_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_VALUE_HANDLE
#define REPORT_CCC_HANDLE   ATT_CHARACTERISTIC_8e4a6c91_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_CLIENT_CONFIGURATION_HANDLE
#define RUMBLE_VALUE_HANDLE ATT_CHARACTERISTIC_8e4a6c92_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_VALUE_HANDLE
#define INFO_VALUE_HANDLE   ATT_CHARACTERISTIC_8e4a6c93_0b2d_4c5a_9a7e_3f1d2b8c6e54_01_VALUE_HANDLE

static link_callbacks_t s_cb;
static btstack_packet_callback_registration_t s_hci_cb, s_sm_cb;

static hci_con_handle_t s_con = HCI_CON_HANDLE_INVALID;
static bool s_encrypted, s_notify, s_started;

static bool     s_pairing_open;
static bool     s_pairing_timed;       // window has a deadline (we already had a bond)
static uint32_t s_pairing_deadline;

static bridge_report_t s_report;       // latest content (seq ignored)
static bridge_report_t s_sent;         // what the receiver last got
static bool s_force_send;

// ---- advertising ---------------------------------------------------------------------
static uint8_t s_adv[31];
static uint8_t s_adv_len;
static const uint8_t s_scan_resp[] = {
    0x0B, BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME, 'N','6','4',' ','B','r','i','d','g','e',
};

static void build_adv(void) {
    static const uint8_t uuid_le[16] = {
        0x54,0x6e,0x8c,0x2b,0x1d,0x3f,0x7e,0x9a,0x5a,0x4c,0x2d,0x0b,0x90,0x6c,0x4a,0x8e,
    };
    uint8_t *p = s_adv;
    *p++ = 0x02; *p++ = BLUETOOTH_DATA_TYPE_FLAGS; *p++ = 0x06;
    *p++ = 0x11; *p++ = BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS;
    memcpy(p, uuid_le, 16); p += 16;
    *p++ = 0x05; *p++ = BLUETOOTH_DATA_TYPE_MANUFACTURER_SPECIFIC_DATA;
    *p++ = (uint8_t)(BRIDGE_ADV_COMPANY_ID & 0xFF); *p++ = (uint8_t)(BRIDGE_ADV_COMPANY_ID >> 8);
    *p++ = BRIDGE_PROTOCOL_VERSION;
    *p++ = s_pairing_open ? BRIDGE_ADV_PAIRING : 0;
    s_adv_len = (uint8_t)(p - s_adv);
    gap_advertisements_set_data(s_adv_len, s_adv);
}

// ---- bonding helpers ------------------------------------------------------------------
bool link_has_bond(void) {
    return le_device_db_count() > 0;
}

static void keep_only_bond(int keep) {
    int max = le_device_db_max_count();
    for (int i = 0; i < max; i++) {
        if (i == keep) continue;
        int type; bd_addr_t addr; sm_key_t irk;
        le_device_db_info(i, &type, addr, irk);
        if (type != BD_ADDR_TYPE_UNKNOWN) le_device_db_remove(i);
    }
}

static void set_pairing(bool open, bool timed, uint32_t now_ms) {
    s_pairing_open = open;
    s_pairing_timed = timed;
    s_pairing_deadline = now_ms + LINK_PAIRING_WINDOW_MS;
    if (s_started) build_adv();
    printf("pairing window %s\n", open ? (timed ? "open (60 s)" : "open (no bond yet)") : "closed");
}

// ---- events ---------------------------------------------------------------------------
static void drop_link_state(void) {
    s_con = HCI_CON_HANDLE_INVALID;
    s_encrypted = false;
    s_notify = false;
    if (s_cb.on_rumble) s_cb.on_rumble(false);
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel; (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) link_start();
            break;

        case HCI_EVENT_LE_META:
            if (hci_event_le_meta_get_subevent_code(packet) == HCI_SUBEVENT_LE_CONNECTION_COMPLETE &&
                hci_subevent_le_connection_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
                s_con = hci_subevent_le_connection_complete_get_connection_handle(packet);
                s_encrypted = false;
                s_notify = false;
                gap_request_connection_parameter_update(s_con,
                    BRIDGE_CONN_INTERVAL_MIN, BRIDGE_CONN_INTERVAL_MAX,
                    BRIDGE_CONN_LATENCY, BRIDGE_SUPERVISION_TO);
                printf("link: connected\n");
            }
            break;

        case HCI_EVENT_ENCRYPTION_CHANGE:
            if (hci_event_encryption_change_get_connection_handle(packet) == s_con) {
                s_encrypted = hci_event_encryption_change_get_status(packet) == ERROR_CODE_SUCCESS
                           && hci_event_encryption_change_get_encryption_enabled(packet);
                printf("link: encryption %s\n", s_encrypted ? "on" : "off");
            }
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            printf("link: disconnected (0x%02x)\n", hci_event_disconnection_complete_get_reason(packet));
            drop_link_state();
            break;

        case ATT_EVENT_CAN_SEND_NOW:
            if (s_con == HCI_CON_HANDLE_INVALID || !s_notify) break;
            {
                bridge_report_t r = s_report;
                r.seq = (uint8_t)(s_sent.seq + 1);
                if (att_server_notify(s_con, REPORT_VALUE_HANDLE, (uint8_t *)&r, sizeof(r)) == ERROR_CODE_SUCCESS) {
                    s_sent = r;
                    s_force_send = false;
                }
            }
            break;

        default:
            break;
    }
}

static void sm_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel; (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case SM_EVENT_IDENTITY_RESOLVING_SUCCEEDED:
            // a bonded receiver: ask it to (re-)encrypt with the stored keys
            sm_request_pairing(sm_event_identity_resolving_succeeded_get_handle(packet));
            break;

        case SM_EVENT_IDENTITY_RESOLVING_FAILED: {
            hci_con_handle_t h = sm_event_identity_resolving_failed_get_handle(packet);
            if (s_pairing_open) {
                sm_request_pairing(h);
            } else {
                printf("link: unknown peer, pairing closed: disconnecting\n");
                gap_disconnect(h);
            }
            break;
        }

        case SM_EVENT_JUST_WORKS_REQUEST: {
            hci_con_handle_t h = sm_event_just_works_request_get_handle(packet);
            if (s_pairing_open) sm_just_works_confirm(h);
            else sm_bonding_decline(h);
            break;
        }

        case SM_EVENT_PAIRING_COMPLETE: {
            hci_con_handle_t h = sm_event_pairing_complete_get_handle(packet);
            uint8_t st = sm_event_pairing_complete_get_status(packet);
            if (st == ERROR_CODE_SUCCESS) {
                int idx = sm_le_device_index(h);
                if (idx >= 0) keep_only_bond(idx);
                printf("link: bonded (slot %d)\n", idx);
                set_pairing(false, false, 0);
            } else {
                printf("link: pairing failed (0x%02x)\n", st);
                gap_disconnect(h);
            }
            break;
        }

        default:
            break;
    }
}

static uint16_t att_read_callback(hci_con_handle_t ch, uint16_t att_handle, uint16_t offset,
                                  uint8_t *buffer, uint16_t buffer_size) {
    (void)ch;
    if (att_handle == REPORT_VALUE_HANDLE) {
        bridge_report_t r = s_report;
        r.seq = s_sent.seq;
        return att_read_callback_handle_blob((const uint8_t *)&r, sizeof(r), offset, buffer, buffer_size);
    }
    if (att_handle == INFO_VALUE_HANDLE) {
        const bridge_info_t info = { BRIDGE_PROTOCOL_VERSION, CAPTURE_FW_MAJOR, CAPTURE_FW_MINOR, BOARD_ID };
        return att_read_callback_handle_blob((const uint8_t *)&info, sizeof(info), offset, buffer, buffer_size);
    }
    return 0;
}

static int att_write_callback(hci_con_handle_t ch, uint16_t att_handle, uint16_t transaction_mode,
                              uint16_t offset, uint8_t *buffer, uint16_t buffer_size) {
    (void)ch; (void)transaction_mode; (void)offset;
    if (att_handle == REPORT_CCC_HANDLE && buffer_size >= 2) {
        s_notify = little_endian_read_16(buffer, 0) == GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION;
        s_force_send = s_notify;
        printf("link: notifications %s\n", s_notify ? "on" : "off");
        return 0;
    }
    if (att_handle == RUMBLE_VALUE_HANDLE && buffer_size >= 1) {
        if (s_cb.on_rumble) s_cb.on_rumble(buffer[0] != 0);
        return 0;
    }
    return 0;
}

// ---- public -----------------------------------------------------------------------------
void link_init(const link_callbacks_t *cb, uint8_t battery_percent) {
    s_cb = *cb;
    memset(&s_report, 0, sizeof(s_report));
    s_report.battery_percent = 0xFF;
    memset(&s_sent, 0, sizeof(s_sent));

    l2cap_init();
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_SECURE_CONNECTION | SM_AUTHREQ_BONDING);
    sm_set_secure_connections_only_mode(true);

    att_server_init(profile_data, att_read_callback, att_write_callback);
    battery_service_server_init(battery_percent);

    s_hci_cb.callback = &packet_handler;
    hci_add_event_handler(&s_hci_cb);
    s_sm_cb.callback = &sm_handler;
    sm_add_event_handler(&s_sm_cb);
    att_server_register_packet_handler(packet_handler);
}

void link_start(void) {
    if (s_started) return;
    s_started = true;
    // first boot / after a bond wipe: stay pairable until someone bonds
    set_pairing(!link_has_bond(), false, 0);

    bd_addr_t null_addr;
    memset(null_addr, 0, sizeof(null_addr));
    gap_advertisements_set_params(0x0030, 0x0030, 0, 0, null_addr, 0x07, 0x00);  // 30 ms, undirected
    build_adv();
    gap_scan_response_set_data(sizeof(s_scan_resp), (uint8_t *)s_scan_resp);
    gap_advertisements_enable(1);
    printf("advertising as \"%s\"\n", BRIDGE_DEVICE_NAME);
}

void link_set_report(uint8_t flags, const uint8_t state[4], uint8_t battery_percent) {
    s_report.flags = flags;
    memcpy(s_report.state, state, 4);
    s_report.battery_percent = battery_percent;
    s_report.reserved = 0;
}

void link_set_battery(uint8_t percent) {
    battery_service_server_set_battery_value(percent);
}

void link_open_pairing_window(void) {
    set_pairing(true, true, btstack_run_loop_get_time_ms());
    if (s_con != HCI_CON_HANDLE_INVALID) gap_disconnect(s_con);
}

static bool report_changed(void) {
    return s_force_send || s_report.flags != s_sent.flags || memcmp(s_report.state, s_sent.state, 4) != 0
        || s_report.battery_percent != s_sent.battery_percent;
}

void link_tick(uint32_t now_ms) {
    if (s_pairing_open && s_pairing_timed && (int32_t)(now_ms - s_pairing_deadline) >= 0) {
        set_pairing(!link_has_bond(), false, now_ms);
    }
    if (link_connected() && report_changed()) {
        att_server_request_can_send_now_event(s_con);
    }
}

bool link_connected(void)    { return s_con != HCI_CON_HANDLE_INVALID && s_encrypted && s_notify; }
bool link_pairing_open(void) { return s_pairing_open; }

void link_shutdown(void) {
    gap_advertisements_enable(0);
    if (s_con != HCI_CON_HANDLE_INVALID) gap_disconnect(s_con);
}
