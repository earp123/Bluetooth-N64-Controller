// Capture firmware: wireless side of the N64 bridge, attached to an OEM
// controller and running on battery.
//
//   core 1: controller task, Joybus host (ctrl_task.c / controller.c)
//   core 0: BTstack peripheral (link.c), battery, power policy, LED, watchdog
//
// Two boot modes, selected by a watchdog scratch register:
//   awake - radio on, streaming to the receiver
//   sleep - radio off, low clock, controller polled slowly; Start wakes it
//
// Board specifics live in boards/<name>.h (see board.h / hal.c).

#include <stdio.h>
#include <string.h>

#include "btstack.h"
#include "hardware/clocks.h"
#include "hardware/watchdog.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"

#include "battery.h"
#include "board.h"
#include "bridge_protocol.h"
#include "combo.h"
#include "ctrl_task.h"
#include "hal.h"
#include "link.h"
#include "power.h"
#include "version.h"

#define TICK_MS              5
#define POLL_MS_LINKED       2
#define POLL_MS_UNLINKED     20
#define POLL_MS_SLEEP        100
#define BATTERY_PERIOD_MS    5000
#define STATS_PERIOD_MS      10000
#define WATCHDOG_MS          1000
#define CORE1_STALL_MS       500     // no controller transactions for this long => reset
#define SLEEP_MAGIC          0x534C5050u   // "SLPP" in watchdog scratch[0]

// ---- shared helpers ----------------------------------------------------------------
static battery_t s_batt;

static uint8_t report_flags(const ctrl_snapshot_t *s) {
    uint8_t f = 0;
    if (s->present) f |= BRIDGE_FLAG_CONTROLLER;
    if (s->pak != PAK_NONE) {
        f |= BRIDGE_FLAG_PAK;
        f |= (uint8_t)((s->pak << BRIDGE_FLAG_PAK_TYPE_SHIFT) & BRIDGE_FLAG_PAK_TYPE_MASK);
    }
    if (s_batt.low) f |= BRIDGE_FLAG_LOW_BATTERY;
    return f;
}

static void reboot_into(bool sleep) {
    watchdog_hw->scratch[0] = sleep ? SLEEP_MAGIC : 0;
    watchdog_reboot(0, 0, 10);
    while (true) tight_loop_contents();
}

// ---- sleep mode ---------------------------------------------------------------------------
static void sleep_mode(void) {
    set_sys_clock_48mhz();                 // PIO divider is derived from clk_sys at init
    stdio_init_all();
    hal_init(false);
    hal_led(false);
    printf("capture %d.%d: sleeping (press Start to wake)\n", CAPTURE_FW_MAJOR, CAPTURE_FW_MINOR);

    hal_power_off();                       // boards with a power latch end here

    ctrl_task_init_local(BOARD_JOYBUS_PIN);
    battery_init(&s_batt);
    watchdog_enable(2000, true);

    uint32_t n = 0;
    while (true) {
        watchdog_update();
        ctrl_task_step();
        ctrl_snapshot_t s;
        ctrl_task_snapshot(&s);

        if ((n++ % 50) == 0) {             // every ~5 s
            uint16_t mv = hal_vsys_mv();
            if (mv) battery_sample(&s_batt, mv);
        }
        bool battery_ok = !s_batt.primed || s_batt.mv >= BATTERY_WAKE_MIN_MV;
        if (s.present && s.state.b.start && battery_ok) {
            printf("wake\n");
            reboot_into(false);
        }
        sleep_ms(POLL_MS_SLEEP);
    }
}

// ---- awake mode ----------------------------------------------------------------------------
static btstack_timer_source_t s_tick;
static power_t s_power;
static combo_t s_combo;
static uint32_t s_last_state_word;
static uint32_t s_core1_xfers, s_core1_seen_ms;
static uint32_t s_next_battery, s_next_stats;
static int      s_sleep_countdown = -1;    // ticks until reboot into sleep, -1 = not going

static void on_rumble(bool on) {
    ctrl_task_set_rumble(on);
}

static void led_update(uint32_t now, const ctrl_snapshot_t *s) {
    static int led = -1;
    bool want;
    if (link_pairing_open())         want = (now % 200) < 100;                  // fast blink
    else if (!link_connected())      want = (now % 1000) < 60;                  // heartbeat
    else if (!s->present)            want = (now % 1000) < 500;                 // slow flash
    else if (s_batt.low)             want = (now % 2000) > 300;                 // dip every 2 s
    else                             want = true;                               // solid
    if ((int)want != led) {
        led = want;
        hal_led(want);
    }
}

static void tick_handler(btstack_timer_source_t *ts) {
    uint32_t now = btstack_run_loop_get_time_ms();
    ctrl_snapshot_t s;
    ctrl_task_snapshot(&s);

    // core 1 must keep making transactions; otherwise let the watchdog bite
    if (s.xfers != s_core1_xfers) {
        s_core1_xfers = s.xfers;
        s_core1_seen_ms = now;
    }
    if ((uint32_t)(now - s_core1_seen_ms) < CORE1_STALL_MS) watchdog_update();

    if (s_sleep_countdown >= 0) {          // draining the disconnect before sleeping
        if (s_sleep_countdown-- == 0) reboot_into(true);
        goto again;
    }

    bool linked = link_connected();
    ctrl_task_set_period_ms(linked ? POLL_MS_LINKED : POLL_MS_UNLINKED);

    if ((int32_t)(now - s_next_battery) >= 0) {
        s_next_battery = now + BATTERY_PERIOD_MS;
        uint16_t mv = hal_vsys_mv();
        if (mv) {
            battery_sample(&s_batt, mv);
            link_set_battery(s_batt.percent);
        }
    }

    link_set_report(report_flags(&s), s.state.raw, s_batt.primed ? s_batt.percent : 0xFF);
    link_tick(now);

    if (s.state.word != s_last_state_word) {
        s_last_state_word = s.state.word;
        power_note_input(&s_power, now);
    }
    if (linked) power_note_link(&s_power, now);

    if (combo_update(&s_combo, s.present && combo_pair_pressed(&s.state), now, COMBO_PAIR_HOLD_MS)) {
        link_open_pairing_window();
    }

    power_verdict_t v = power_check(&s_power, now, linked, s_batt.critical, hal_external_power());
    if (v != POWER_STAY_AWAKE && !link_pairing_open()) {
        static const char *why[] = { "", "no receiver", "idle", "battery critical" };
        printf("going to sleep: %s\n", why[v]);
        ctrl_task_set_rumble(false);
        link_shutdown();
        hal_led(false);
        s_sleep_countdown = 40;            // 200 ms for the disconnect to go out
    }

    if ((int32_t)(now - s_next_stats) >= 0) {
        s_next_stats = now + STATS_PERIOD_MS;
        printf("stats: ctrl %s pak %d xfers %lu ok %lu bad %lu crc %lu unplug %lu | link %s%s | vsys %u mV %u%%%s\n",
               s.present ? "yes" : "no", s.pak,
               (unsigned long)s.xfers, (unsigned long)s.xfers_ok, (unsigned long)s.xfers_bad,
               (unsigned long)s.crc_errors, (unsigned long)s.unplug_events,
               linked ? "up" : "down", link_pairing_open() ? " (pairing)" : "",
               s_batt.mv, s_batt.percent, hal_external_power() ? " ext" : "");
    }
    if (s_sleep_countdown < 0) led_update(now, &s);

again:
    btstack_run_loop_set_timer(ts, TICK_MS);
    btstack_run_loop_add_timer(ts);
}

int main(void) {
    bool sleep_boot = watchdog_caused_reboot() && watchdog_hw->scratch[0] == SLEEP_MAGIC;
    watchdog_hw->scratch[0] = 0;
    if (sleep_boot) sleep_mode();

    stdio_init_all();
    printf("capture %d.%d on %s%s\n", CAPTURE_FW_MAJOR, CAPTURE_FW_MINOR, BOARD_NAME,
           watchdog_enable_caused_reboot() ? " (watchdog reset)" : "");

    ctrl_task_start(BOARD_JOYBUS_PIN);

    if (cyw43_arch_init()) {
        printf("cyw43_arch_init failed\n");
        sleep_ms(1000);
        reboot_into(false);
    }
    hal_init(true);

    battery_init(&s_batt);
    uint16_t mv = hal_vsys_mv();
    if (mv) battery_sample(&s_batt, mv);

    link_callbacks_t cb = { .on_rumble = on_rumble };
    link_init(&cb, s_batt.primed ? s_batt.percent : 100);

    uint32_t now = to_ms_since_boot(get_absolute_time());
    power_init(&s_power, now);
    s_core1_seen_ms = now;

    watchdog_enable(WATCHDOG_MS * 3, true);   // generous until the radio is up; tick keeps it fed
    btstack_run_loop_set_timer_handler(&s_tick, tick_handler);
    btstack_run_loop_set_timer(&s_tick, TICK_MS);
    btstack_run_loop_add_timer(&s_tick);

    hci_power_control(HCI_POWER_ON);
    btstack_run_loop_execute();
    return 0;
}
