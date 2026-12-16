#include "link.h"

#include <stdio.h>
#include <string.h>

#include "btstack.h"
#include "bridge_protocol.h"

#define CONNECT_TIMEOUT_MS   3000    // capture board vanished mid-connect
#define SETUP_TIMEOUT_MS     8000    // pairing + discovery must finish by then

static link_callbacks_t s_cb;
static btstack_packet_callback_registration_t s_hci_cb, s_sm_cb;
static btstack_timer_source_t s_timer;

static link_state_t s_state = LINK_SCANNING;
static hci_con_handle_t s_con = HCI_CON_HANDLE_INVALID;
static bd_addr_t s_peer;
static bd_addr_type_t s_peer_type;
static bool s_peer_pairing;           // peer advertised an open pairing window

static const uint8_t UUID_SERVICE[16] = { BRIDGE_UUID_SERVICE };
static const uint8_t UUID_REPORT[16]  = { BRIDGE_UUID_REPORT };
static const uint8_t UUID_RUMBLE[16]  = { BRIDGE_UUID_RUMBLE };
static const uint8_t UUID_INFO[16]    = { BRIDGE_UUID_INFO };

static gatt_client_service_t        s_service;
static gatt_client_characteristic_t s_report, s_rumble, s_info;
static gatt_client_notification_t   s_listener;
static bool s_have_service, s_have_report, s_have_rumble, s_have_info, s_listening;

static enum {
    D_IDLE, D_SERVICE, D_CHARS, D_INFO, D_SUBSCRIBE, D_READ, D_DONE,
} s_disc;

static uint8_t s_rumble_want, s_rumble_sent = 0xFF;

static void gatt_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size);

// ---- helpers --------------------------------------------------------------------------
static void set_state(link_state_t st) {
    if (s_state == st) return;
    s_state = st;
    if (s_cb.on_state) s_cb.on_state(st);
}

static void arm_timer(uint32_t ms) {
    btstack_run_loop_remove_timer(&s_timer);
    btstack_run_loop_set_timer(&s_timer, ms);
    btstack_run_loop_add_timer(&s_timer);
}

static void start_scan(void) {
    btstack_run_loop_remove_timer(&s_timer);
    set_state(LINK_SCANNING);
    gap_set_scan_params(0 /*passive*/, 0x0030, 0x0030, 0);
    gap_start_scan();
}

static void fail(const char *why) {
    printf("link: %s\n", why);
    if (s_con != HCI_CON_HANDLE_INVALID) gap_disconnect(s_con);   // -> disconnection event -> rescan
    else start_scan();
}

bool link_has_bond(void) {
    return le_device_db_count() > 0;
}

void link_forget_bonds(void) {
    int max = le_device_db_max_count();
    for (int i = 0; i < max; i++) {
        int type; bd_addr_t addr; sm_key_t irk;
        le_device_db_info(i, &type, addr, irk);
        if (type != BD_ADDR_TYPE_UNKNOWN) le_device_db_remove(i);
    }
    printf("link: bonds cleared\n");
}

static bool is_bonded(bd_addr_type_t type, const bd_addr_t addr) {
    int max = le_device_db_max_count();
    for (int i = 0; i < max; i++) {
        int t; bd_addr_t a; sm_key_t irk;
        le_device_db_info(i, &t, a, irk);
        if (t != BD_ADDR_TYPE_UNKNOWN && t == (int)type && bd_addr_cmp(a, addr) == 0) return true;
    }
    return false;
}

// Central accepts exactly one bonded peer: drop all others.
static void keep_only(bd_addr_type_t type, const bd_addr_t addr) {
    int max = le_device_db_max_count();
    for (int i = 0; i < max; i++) {
        int t; bd_addr_t a; sm_key_t irk;
        le_device_db_info(i, &t, a, irk);
        if (t == BD_ADDR_TYPE_UNKNOWN) continue;
        if (t == (int)type && bd_addr_cmp(a, addr) == 0) continue;
        le_device_db_remove(i);
    }
}

// Our manufacturer data: company id (LE), protocol version, adv flags.
static bool parse_adv(const uint8_t *data, uint8_t len, uint8_t *version, uint8_t *flags) {
    if (!ad_data_contains_uuid128(len, data, UUID_SERVICE)) return false;
    ad_context_t ctx;
    for (ad_iterator_init(&ctx, len, data); ad_iterator_has_more(&ctx); ad_iterator_next(&ctx)) {
        if (ad_iterator_get_data_type(&ctx) != BLUETOOTH_DATA_TYPE_MANUFACTURER_SPECIFIC_DATA) continue;
        const uint8_t *d = ad_iterator_get_data(&ctx);
        if (ad_iterator_get_data_len(&ctx) < 4) continue;
        if (little_endian_read_16(d, 0) != BRIDGE_ADV_COMPANY_ID) continue;
        *version = d[2];
        *flags = d[3];
        return true;
    }
    return false;
}

static void flush_rumble(void) {
    if (s_state != LINK_LIVE || !s_have_rumble || s_rumble_want == s_rumble_sent) return;
    uint8_t v = s_rumble_want;
    if (gatt_client_write_value_of_characteristic_without_response(s_con, s_rumble.value_handle, 1, &v) == ERROR_CODE_SUCCESS) {
        s_rumble_sent = v;
    }
}

void link_set_rumble(bool on) {
    s_rumble_want = on ? 1 : 0;
    flush_rumble();
}

link_state_t link_state(void) { return s_state; }

// ---- GATT discovery ------------------------------------------------------------------
static void start_discovery(void) {
    s_have_service = s_have_report = s_have_rumble = s_have_info = false;
    s_disc = D_SERVICE;
    gatt_client_discover_primary_services_by_uuid128(gatt_handler, s_con, UUID_SERVICE);
}

static void gatt_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)packet_type; (void)channel; (void)size;
    switch (hci_event_packet_get_type(packet)) {
        case GATT_EVENT_SERVICE_QUERY_RESULT:
            gatt_event_service_query_result_get_service(packet, &s_service);
            s_have_service = true;
            break;

        case GATT_EVENT_CHARACTERISTIC_QUERY_RESULT: {
            gatt_client_characteristic_t c;
            gatt_event_characteristic_query_result_get_characteristic(packet, &c);
            if (memcmp(c.uuid128, UUID_REPORT, 16) == 0)      { s_report = c; s_have_report = true; }
            else if (memcmp(c.uuid128, UUID_RUMBLE, 16) == 0) { s_rumble = c; s_have_rumble = true; }
            else if (memcmp(c.uuid128, UUID_INFO, 16) == 0)   { s_info = c;   s_have_info = true; }
            break;
        }

        case GATT_EVENT_CHARACTERISTIC_VALUE_QUERY_RESULT: {
            uint16_t len = gatt_event_characteristic_value_query_result_get_value_length(packet);
            const uint8_t *v = gatt_event_characteristic_value_query_result_get_value(packet);
            if (s_disc == D_INFO) {
                bridge_info_t info;
                if (len != sizeof(info)) { fail("bad info length"); break; }
                memcpy(&info, v, sizeof(info));
                printf("link: capture fw %u.%u board %u, protocol %u\n",
                       info.fw_major, info.fw_minor, info.board_id, info.protocol_version);
                if (info.protocol_version != BRIDGE_PROTOCOL_VERSION) { fail("protocol version mismatch"); break; }
            } else if (s_disc == D_READ && s_cb.on_report) {
                s_cb.on_report(v, len);
            }
            break;
        }

        case GATT_EVENT_NOTIFICATION:
            if (gatt_event_notification_get_value_handle(packet) == s_report.value_handle && s_cb.on_report) {
                s_cb.on_report(gatt_event_notification_get_value(packet),
                               gatt_event_notification_get_value_length(packet));
            }
            break;

        case GATT_EVENT_QUERY_COMPLETE: {
            uint8_t st = gatt_event_query_complete_get_att_status(packet);
            if (st != ATT_ERROR_SUCCESS) { printf("link: gatt error 0x%02x\n", st); fail("discovery failed"); break; }
            switch (s_disc) {
                case D_SERVICE:
                    if (!s_have_service) { fail("no bridge service"); break; }
                    s_disc = D_CHARS;
                    gatt_client_discover_characteristics_for_service(gatt_handler, s_con, &s_service);
                    break;
                case D_CHARS:
                    if (!s_have_report || !s_have_info) { fail("missing characteristics"); break; }
                    s_disc = D_INFO;
                    gatt_client_read_value_of_characteristic(gatt_handler, s_con, &s_info);
                    break;
                case D_INFO:
                    s_disc = D_SUBSCRIBE;
                    gatt_client_listen_for_characteristic_value_updates(&s_listener, gatt_handler, s_con, &s_report);
                    s_listening = true;
                    gatt_client_write_client_characteristic_configuration(gatt_handler, s_con, &s_report,
                        GATT_CLIENT_CHARACTERISTICS_CONFIGURATION_NOTIFICATION);
                    break;
                case D_SUBSCRIBE:
                    // notifications only carry changes: fetch what is current now
                    s_disc = D_READ;
                    gatt_client_read_value_of_characteristic(gatt_handler, s_con, &s_report);
                    break;
                case D_READ:
                    s_disc = D_DONE;
                    btstack_run_loop_remove_timer(&s_timer);
                    s_rumble_sent = 0xFF;                       // resend current rumble state
                    printf("link: live\n");
                    set_state(LINK_LIVE);
                    flush_rumble();
                    break;
                default:
                    break;
            }
            break;
        }
        default:
            break;
    }
}

// ---- security ----------------------------------------------------------------------------
static void secured(void) {
    keep_only(s_peer_type, s_peer);
    start_discovery();
}

static void sm_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel; (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;
    switch (hci_event_packet_get_type(packet)) {
        case SM_EVENT_JUST_WORKS_REQUEST:
            // only pair with a board that has its window open
            if (s_peer_pairing) sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
            else sm_bonding_decline(sm_event_just_works_request_get_handle(packet));
            break;

        case SM_EVENT_PAIRING_COMPLETE:
            if (sm_event_pairing_complete_get_handle(packet) != s_con) break;
            if (sm_event_pairing_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
                printf("link: paired\n");
                secured();
            } else {
                printf("link: pairing failed (0x%02x, reason 0x%02x)\n",
                       sm_event_pairing_complete_get_status(packet), sm_event_pairing_complete_get_reason(packet));
                fail("pairing failed");
            }
            break;

        case SM_EVENT_REENCRYPTION_COMPLETE:
            if (sm_event_reencryption_complete_get_handle(packet) != s_con) break;
            if (sm_event_reencryption_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
                secured();
            } else if (s_peer_pairing) {
                // the capture board re-paired (lost our keys): drop ours and pair again
                printf("link: stale bond, re-pairing\n");
                gap_delete_bonding(s_peer_type, s_peer);
                sm_request_pairing(s_con);
            } else {
                fail("encryption with bonded peer failed");
            }
            break;
        default:
            break;
    }
}

// ---- GAP ------------------------------------------------------------------------------------
static void on_timeout(btstack_timer_source_t *ts) {
    (void)ts;
    if (s_con == HCI_CON_HANDLE_INVALID) {
        printf("link: connect timed out\n");
        gap_connect_cancel();          // completes with an error status -> rescan
    } else {
        fail("setup timed out");
    }
}

static void hci_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel; (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    switch (hci_event_packet_get_type(packet)) {
        case BTSTACK_EVENT_STATE:
            if (btstack_event_state_get_state(packet) != HCI_STATE_WORKING) break;
            // every connection we initiate asks for the minimum interval
            gap_set_connection_parameters(0x0030, 0x0030,
                BRIDGE_CONN_INTERVAL_MIN, BRIDGE_CONN_INTERVAL_MAX,
                BRIDGE_CONN_LATENCY, BRIDGE_SUPERVISION_TO, 0, 0);
            printf("link: %s\n", link_has_bond() ? "bonded, looking for our capture board"
                                                 : "no bond, waiting for a capture board in pairing mode");
            start_scan();
            break;

        case GAP_EVENT_ADVERTISING_REPORT: {
            if (s_state != LINK_SCANNING) break;    // reports still queued after gap_stop_scan()
            uint8_t ver, flags;
            if (!parse_adv(gap_event_advertising_report_get_data(packet),
                           gap_event_advertising_report_get_data_length(packet), &ver, &flags)) break;
            bd_addr_t addr;
            gap_event_advertising_report_get_address(packet, addr);
            bd_addr_type_t type = (bd_addr_type_t)gap_event_advertising_report_get_address_type(packet);
            if (ver != BRIDGE_PROTOCOL_VERSION) break;
            bool pairing = flags & BRIDGE_ADV_PAIRING;
            if (link_has_bond() ? !is_bonded(type, addr) : !pairing) break;

            printf("link: found %s%s, connecting\n", bd_addr_to_str(addr), pairing ? " (pairing)" : "");
            memcpy(s_peer, addr, sizeof(bd_addr_t));
            s_peer_type = type;
            s_peer_pairing = pairing;
            gap_stop_scan();
            set_state(LINK_CONNECTING);
            gap_connect(addr, type);
            arm_timer(CONNECT_TIMEOUT_MS);
            break;
        }

        case HCI_EVENT_META_GAP:
            if (hci_event_gap_meta_get_subevent_code(packet) != GAP_SUBEVENT_LE_CONNECTION_COMPLETE) break;
            if (gap_subevent_le_connection_complete_get_status(packet) != ERROR_CODE_SUCCESS) {
                printf("link: connect failed (0x%02x)\n", gap_subevent_le_connection_complete_get_status(packet));
                start_scan();
                break;
            }
            s_con = gap_subevent_le_connection_complete_get_connection_handle(packet);
            printf("link: connected, interval %u x 1.25 ms\n",
                   gap_subevent_le_connection_complete_get_conn_interval(packet));
            s_disc = D_IDLE;
            arm_timer(SETUP_TIMEOUT_MS);
            sm_request_pairing(s_con);   // re-encrypts with a bond, else pairs (Just Works)
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            if (hci_event_disconnection_complete_get_connection_handle(packet) != s_con) break;
            printf("link: disconnected (reason 0x%02x)\n", hci_event_disconnection_complete_get_reason(packet));
            if (s_listening) gatt_client_stop_listening_for_characteristic_value_updates(&s_listener);
            s_listening = false;
            s_con = HCI_CON_HANDLE_INVALID;
            s_disc = D_IDLE;
            start_scan();
            break;

        default:
            break;
    }
}

void link_init(const link_callbacks_t *cb) {
    s_cb = *cb;
    l2cap_init();
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_SECURE_CONNECTION | SM_AUTHREQ_BONDING);
    sm_set_secure_connections_only_mode(true);
    gatt_client_init();

    s_hci_cb.callback = &hci_handler;
    hci_add_event_handler(&s_hci_cb);
    s_sm_cb.callback = &sm_handler;
    sm_add_event_handler(&s_sm_cb);
    btstack_run_loop_set_timer_handler(&s_timer, on_timeout);
}

void link_start(void) {
    hci_power_control(HCI_POWER_ON);
}
