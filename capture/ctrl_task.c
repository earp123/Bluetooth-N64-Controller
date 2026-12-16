#include "ctrl_task.h"

#include <string.h>

#include "bus.h"
#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "pico/sync.h"

static controller_t       s_ctrl;
static critical_section_t s_lock;
static ctrl_snapshot_t    s_snap;          // guarded by s_lock
static volatile bool      s_rumble_req;
static volatile uint32_t  s_period_ms = 20;
static unsigned           s_pin;

static void publish(void) {
    critical_section_enter_blocking(&s_lock);
    bool changed = s_snap.present != s_ctrl.present || s_snap.state.word != s_ctrl.state.word
                || s_snap.pak != s_ctrl.pak || s_snap.rumble_on != s_ctrl.rumble_on;
    s_snap.present = s_ctrl.present;
    s_snap.state = s_ctrl.state;
    s_snap.pak = s_ctrl.pak;
    s_snap.rumble_on = s_ctrl.rumble_on;
    s_snap.xfers = s_ctrl.xfers;
    s_snap.xfers_ok = s_ctrl.xfers_ok;
    s_snap.xfers_bad = s_ctrl.xfers_bad;
    s_snap.crc_errors = s_ctrl.crc_errors;
    s_snap.unplug_events = s_ctrl.unplug_events;
    if (changed) s_snap.seq++;
    critical_section_exit(&s_lock);
}

void ctrl_task_step(void) {
    controller_xfer_t x;
    uint8_t reply[CONTROLLER_MAX_REPLY];
    controller_set_rumble(&s_ctrl, s_rumble_req);
    controller_next(&s_ctrl, &x);
    // the engine needs the CPU within ~2 us of the first reply byte: no IRQs
    // on this core during the transaction (it is at most ~1.5 ms for a pak write)
    uint32_t irq = save_and_disable_interrupts();
    int n = bus_xfer(x.cmd, x.cmd_len, reply, x.reply_len);
    restore_interrupts(irq);
    controller_result(&s_ctrl, reply, n);
    publish();
}

static void core1_main(void) {
    flash_safe_execute_core_init();        // let core 0 (bond storage) pause us for flash writes
    if (!bus_init(s_pin)) {
        while (true) tight_loop_contents();  // core 0 sees no controller, ever; watchdog stays fed
    }
    absolute_time_t next = get_absolute_time();
    while (true) {
        ctrl_task_step();
        next = delayed_by_ms(next, s_period_ms);
        if (absolute_time_diff_us(get_absolute_time(), next) < 0) next = get_absolute_time();
        sleep_until(next);
    }
}

static void init_common(unsigned pin) {
    s_pin = pin;
    critical_section_init(&s_lock);
    controller_init(&s_ctrl);
    memset(&s_snap, 0, sizeof(s_snap));
}

void ctrl_task_start(unsigned pin) {
    init_common(pin);
    multicore_launch_core1(core1_main);
}

void ctrl_task_init_local(unsigned pin) {
    init_common(pin);
    bus_init(pin);
}

void ctrl_task_snapshot(ctrl_snapshot_t *out) {
    critical_section_enter_blocking(&s_lock);
    *out = s_snap;
    critical_section_exit(&s_lock);
}

void ctrl_task_set_rumble(bool on)          { s_rumble_req = on; }
void ctrl_task_set_period_ms(uint32_t ms)   { s_period_ms = ms; }
