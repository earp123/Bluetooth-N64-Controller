// Emulator (console-side) firmware: looks like an N64 controller (with an
// optional rumble pak) to the console and takes its state from the capture
// board over BLE.
//
//   core 1: Joybus device loop, from RAM, nothing else. Answers every console
//           command from the controller model ~1.5 us after the stop bit.
//   core 0: BTstack + CYW43 (link.c), status LED, watchdog, stats.
//
// The console sees a neutral controller from power-up, before and between
// BLE links, so it never reports "no controller".
//
// Wiring: console DATA -> BOARD_JOYBUS_PIN, GND -> GND, console 3V3 -> VSYS
// through a Schottky diode (or USB power). See docs/hardware.md.

#include <stdio.h>
#include <string.h>

#include "btstack.h"
#include "hardware/watchdog.h"
#include "pico/btstack_cyw43.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "board.h"
#include "bridge_protocol.h"
#include "joybus.h"
#include "link.h"
#include "report.h"
#include "version.h"

#define WATCHDOG_MS        2000
#define TICK_MS            4      // rumble forwarding + watchdog + LED
#define STATS_PERIOD_MS    5000
#define FORGET_HOLD_MS     3000

// ---- shared between cores -----------------------------------------------------------
static joybus_t          s_bus;          // core 1 only
static n64_controller_t  s_ctrl;         // state/pak written by core 0, read by core 1
static report_rx_t       s_rx;           // core 0 only
static volatile uint32_t s_core1_beat;   // core 1 liveness
static volatile bool     s_rumble;       // core 1 -> core 0

// ---- core 1: the bus ----------------------------------------------------------------------
#define CORE1_READY 0x4a42u   // "JB"
#define CORE1_FAIL  0xdeadu

static void __not_in_flash_func(on_rumble)(n64_controller_t *c, bool on, void *user) {
    (void)c; (void)user;
    s_rumble = on;
}

static void __no_inline_not_in_flash_func(bus_loop)(const joybus_device_ops_t *ops) {
    while (true) {
        joybus_device_service(&s_bus, ops);
        s_core1_beat++;
    }
}

static void core1_main(void) {
    // BTstack persists bonds with flash_safe_execute(), which parks this core
    // for the duration; without this it would refuse the write.
    multicore_lockout_victim_init();
    joybus_config_t cfg = { .pin = BOARD_JOYBUS_PIN };
    bool ok = joybus_init(&s_bus, &cfg);
    multicore_fifo_push_blocking(ok ? CORE1_READY : CORE1_FAIL);
    if (!ok) while (true) __wfi();
    joybus_device_ops_t ops = joybus_n64_controller_ops(&s_ctrl);
    bus_loop(&ops);
}

// ---- status LED ------------------------------------------------------------------------------
static void led(bool on) {
#if defined(BOARD_LED_CYW43)
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
#elif defined(BOARD_LED_GPIO)
#ifdef BOARD_LED_ACTIVE_LOW
    on = !on;
#endif
    gpio_put(BOARD_LED_GPIO, on);
#else
    (void)on;
#endif
}

// off = scanning with a bond, slow blink = waiting to pair, fast blink =
// connecting, solid = live
static void led_update(uint32_t now_ms) {
    switch (link_state()) {
        case LINK_LIVE:       led(true); break;
        case LINK_CONNECTING: led((now_ms / 100) & 1); break;
        case LINK_SCANNING:   led(link_has_bond() ? false : ((now_ms / 500) & 1)); break;
    }
}

// ---- forget-bond button --------------------------------------------------------------------
#if defined(BOARD_FORGET_BOOTSEL)
#include "hardware/gpio.h"
#include "hardware/structs/ioqspi.h"
#include "hardware/structs/sio.h"
#include "hardware/sync.h"
// Reads BOOTSEL by briefly floating the flash chip-select. Must run from RAM
// with interrupts off; only called at boot, before core 1 starts.
static bool __no_inline_not_in_flash_func(bootsel_pressed)(void) {
    const uint CS_PIN_INDEX = 1;
    uint32_t flags = save_and_disable_interrupts();
    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_LOW << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    for (volatile int i = 0; i < 1000; ++i) ;
#if PICO_RP2040
    bool pressed = !(sio_hw->gpio_hi_in & (1u << CS_PIN_INDEX));
#else
    bool pressed = !(sio_hw->gpio_hi_in & SIO_GPIO_HI_IN_QSPI_CSN_BITS);
#endif
    hw_write_masked(&ioqspi_hw->io[CS_PIN_INDEX].ctrl,
                    GPIO_OVERRIDE_NORMAL << IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_LSB,
                    IO_QSPI_GPIO_QSPI_SS_CTRL_OEOVER_BITS);
    restore_interrupts(flags);
    return pressed;
}
static bool forget_button(void) { return bootsel_pressed(); }
#elif defined(BOARD_FORGET_GPIO)
static bool forget_button(void) {
    gpio_init(BOARD_FORGET_GPIO);
    gpio_pull_up(BOARD_FORGET_GPIO);
    sleep_us(10);
    return !gpio_get(BOARD_FORGET_GPIO);
}
#else
static bool forget_button(void) { return false; }
#endif

// True if the button is held for FORGET_HOLD_MS right after power-up.
static bool forget_requested(void) {
    if (!forget_button()) return false;
    uint32_t t0 = to_ms_since_boot(get_absolute_time());
    while (to_ms_since_boot(get_absolute_time()) - t0 < FORGET_HOLD_MS) {
        if (!forget_button()) return false;
        sleep_ms(20);
    }
    return true;
}

// ---- BLE glue ---------------------------------------------------------------------------------
static void on_report(const uint8_t *value, size_t len) {
    if (!report_apply(&s_rx, &s_ctrl, value, len)) printf("bad report (%u bytes)\n", (unsigned)len);
}

static void on_link_state(link_state_t st) {
    if (st != LINK_LIVE) report_neutral(&s_rx, &s_ctrl);
}

// ---- periodic --------------------------------------------------------------------------------
static btstack_timer_source_t s_tick, s_stats;
static uint32_t s_last_beat;

static void tick(btstack_timer_source_t *ts) {
    uint32_t now = btstack_run_loop_get_time_ms();
    // feed the watchdog only while the bus core is still turning
    uint32_t beat = s_core1_beat;
    if (beat != s_last_beat) watchdog_update();
    s_last_beat = beat;

    link_set_rumble(s_rumble);
    led_update(now);
    btstack_run_loop_set_timer(ts, TICK_MS);
    btstack_run_loop_add_timer(ts);
}

static void stats(btstack_timer_source_t *ts) {
    const joybus_stats_t *b = &s_bus.stats;
    printf("bus: %lu frames, %lu replies, %lu aborts, %lu unknown | ctrl: %lu poll %lu info %lu rd %lu wr"
           " | ble: %lu reports, %lu gaps | %s\n",
           (unsigned long)b->frames, (unsigned long)b->replies, (unsigned long)b->aborts, (unsigned long)b->unknown,
           (unsigned long)s_ctrl.n_poll, (unsigned long)s_ctrl.n_info, (unsigned long)s_ctrl.n_read,
           (unsigned long)s_ctrl.n_write, (unsigned long)s_rx.reports, (unsigned long)s_rx.seq_gaps,
           link_state() == LINK_LIVE ? "live" : "no link (neutral)");
    btstack_run_loop_set_timer(ts, STATS_PERIOD_MS);
    btstack_run_loop_add_timer(ts);
}

int main(void) {
    stdio_init_all();
    bool forget = forget_requested();          // before core 1: BOOTSEL read floats the flash

    n64_controller_init(&s_ctrl);              // neutral, no pak
    s_ctrl.rumble_cb = on_rumble;
    report_rx_init(&s_rx);

    multicore_launch_core1(core1_main);
    if (multicore_fifo_pop_blocking() != CORE1_READY) {
        while (true) { printf("joybus_init failed\n"); sleep_ms(1000); }
    }

    if (cyw43_arch_init()) {
        while (true) { printf("cyw43_arch_init failed\n"); sleep_ms(1000); }
    }
#if defined(BOARD_LED_GPIO)
    gpio_init(BOARD_LED_GPIO);
    gpio_set_dir(BOARD_LED_GPIO, GPIO_OUT);
#endif
    printf("n64 bridge emulator %d.%d (%s)%s\n", EMULATOR_FW_MAJOR, EMULATOR_FW_MINOR, BOARD_NAME,
           watchdog_caused_reboot() ? " [watchdog reset]" : "");

    link_callbacks_t cb = { .on_report = on_report, .on_state = on_link_state };
    link_init(&cb);
    if (forget) link_forget_bonds();

    btstack_run_loop_set_timer_handler(&s_tick, tick);
    btstack_run_loop_set_timer(&s_tick, TICK_MS);
    btstack_run_loop_add_timer(&s_tick);
    btstack_run_loop_set_timer_handler(&s_stats, stats);
    btstack_run_loop_set_timer(&s_stats, STATS_PERIOD_MS);
    btstack_run_loop_add_timer(&s_stats);

    watchdog_enable(WATCHDOG_MS, true);
    link_start();
    btstack_run_loop_execute();
    return 0;
}
