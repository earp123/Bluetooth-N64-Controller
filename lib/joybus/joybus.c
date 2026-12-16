#include "joybus.h"

#include "hardware/clocks.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"
#include "joybus.pio.h"

// Everything on the bus path runs from RAM: an XIP cache miss costs more than
// the ~2 us the PIO gives us to supply the bit count.
#define RAM(fn) __not_in_flash_func(fn)

#define US_PER_BIT          4u
#define FRAME_DEADLINE_US   400u    // longest frame (35 bytes) is ~145 us
#define LONG_CHECK_US       8u      // bus must stay quiet this long after a reply
#define QUIET_US            12u     // line high this long = bus idle (recovery)

// ---------------------------------------------------------------------------
// program sharing: one copy per PIO block, refcounted
// ---------------------------------------------------------------------------
static int8_t  s_offset[NUM_PIOS] = { [0 ... NUM_PIOS - 1] = -1 };
static uint8_t s_users[NUM_PIOS];

bool joybus_init(joybus_t *jb, const joybus_config_t *cfg) {
    *jb = (joybus_t){0};
    jb->pin = cfg->pin;

    PIO pio = cfg->pio;
    int sm = -1;
    uint offset = 0;
    if (pio) {
        uint i = pio_get_index(pio);
        if (s_offset[i] < 0) {
#if PICO_PIO_USE_GPIO_BASE
            if (pio_set_gpio_base(pio, cfg->pin >= 32 ? 16 : 0) != PICO_OK) return false;
#endif
            if (!pio_can_add_program(pio, &joybus_program)) return false;
            s_offset[i] = (int8_t)pio_add_program(pio, &joybus_program);
        }
        sm = pio_claim_unused_sm(pio, false);
        if (sm < 0) return false;
        offset = (uint)s_offset[i];
    } else {
        // reuse a block that already has the program, else find one with room
        for (uint i = 0; i < NUM_PIOS && sm < 0; i++) {
            if (s_offset[i] < 0) continue;
            pio = pio_get_instance(i);
            sm = pio_claim_unused_sm(pio, false);
            offset = (uint)s_offset[i];
        }
        if (sm < 0) {
            uint usm;
            if (!pio_claim_free_sm_and_add_program_for_gpio_range(&joybus_program, &pio, &usm, &offset,
                                                                  cfg->pin, 1, true)) {
                return false;
            }
            sm = (int)usm;
            s_offset[pio_get_index(pio)] = (int8_t)offset;
        }
    }
    s_users[pio_get_index(pio)]++;
    jb->pio = pio;
    jb->sm = (uint)sm;
    jb->offset = offset;

    uint host_loops = cfg->host_stop_loops ? cfg->host_stop_loops : JOYBUS_STOP_LOOPS_HOST;
    uint dev_loops  = cfg->device_stop_loops ? cfg->device_stop_loops : JOYBUS_STOP_LOOPS_DEVICE;
    jb->hdr_host        = host_loops;
    jb->hdr_device_stop = dev_loops;

    joybus_program_init(pio, jb->sm, offset, cfg->pin);
    pio_interrupt_clear(pio, jb->sm);
    pio_sm_set_enabled(pio, jb->sm, true);
    return true;
}

void joybus_deinit(joybus_t *jb) {
    if (!jb->pio) return;
    uint i = pio_get_index(jb->pio);
    pio_sm_set_enabled(jb->pio, jb->sm, false);
    pio_sm_set_pindirs_with_mask(jb->pio, jb->sm, 0, 1u << jb->pin);   // release the line
    pio_sm_unclaim(jb->pio, jb->sm);
    if (--s_users[i] == 0) {
        pio_remove_program(jb->pio, &joybus_program, (uint)s_offset[i]);
        s_offset[i] = -1;
    }
    jb->pio = NULL;
}

// ---------------------------------------------------------------------------
// low-level helpers (RAM)
// ---------------------------------------------------------------------------
static inline bool rx_ready(const joybus_t *jb) { return !pio_sm_is_rx_fifo_empty(jb->pio, jb->sm); }
static inline bool aborted(const joybus_t *jb)  { return pio_interrupt_get(jb->pio, jb->sm); }

static inline bool in_idle(const joybus_t *jb) {
    uint pc = pio_sm_get_pc(jb->pio, jb->sm) - jb->offset;
    return pc >= joybus_offset_idle && pc < joybus_offset_idle + 3;
}

// Wait for the next RX word until deadline; false on timeout.
static bool RAM(rx_get)(joybus_t *jb, uint32_t deadline, uint32_t *w) {
    while (!rx_ready(jb)) {
        if ((int32_t)(time_us_32() - deadline) >= 0) return false;
    }
    *w = pio_sm_get(jb->pio, jb->sm);
    return true;
}

// After an abort flag: the SM pushes the partial byte right after raising
// the flag. Drain it and clear the flag.
static void RAM(abort_cleanup)(joybus_t *jb) {
    uint32_t t = time_us_32();
    while (!rx_ready(jb) && time_us_32() - t < 3) tight_loop_contents();
    while (rx_ready(jb)) (void)pio_sm_get(jb->pio, jb->sm);
    pio_interrupt_clear(jb->pio, jb->sm);
    jb->stats.aborts++;
}

// Wait for a quiet bus, then put the SM back in its idle loop with empty FIFOs.
static void RAM(recover)(joybus_t *jb) {
    uint32_t start = time_us_32(), high_since = start;
    while (time_us_32() - start < 1000) {
        if (!gpio_get(jb->pin)) high_since = time_us_32();
        else if (time_us_32() - high_since >= QUIET_US) break;
    }
    pio_sm_set_enabled(jb->pio, jb->sm, false);
    pio_sm_set_pindirs_with_mask(jb->pio, jb->sm, 0, 1u << jb->pin);
    pio_sm_clear_fifos(jb->pio, jb->sm);
    pio_sm_restart(jb->pio, jb->sm);
    pio_sm_exec(jb->pio, jb->sm, pio_encode_jmp(jb->offset + joybus_offset_idle));
    pio_interrupt_clear(jb->pio, jb->sm);
    pio_sm_set_enabled(jb->pio, jb->sm, true);
}

// Queue one frame. Words beyond the FIFO depth are fed as the SM drains it.
static void RAM(tx_frame)(joybus_t *jb, const uint8_t *b, size_t len, uint32_t stop_loops) {
    pio_sm_put_blocking(jb->pio, jb->sm, (uint32_t)(8 * len - 1) << 16 | stop_loops);
    for (size_t i = 0; i < len; i += 4) {
        uint32_t w = (uint32_t)b[i] << 24;
        if (i + 1 < len) w |= (uint32_t)b[i + 1] << 16;
        if (i + 2 < len) w |= (uint32_t)b[i + 2] << 8;
        if (i + 3 < len) w |= (uint32_t)b[i + 3];
        pio_sm_put_blocking(jb->pio, jb->sm, ~w);          // 1 = drive low
    }
}

// Phase 2 of a frame whose first byte has been read: tell the SM how many bits
// follow (stop bit included) and collect them. Returns false on abort/timeout.
static bool RAM(rx_rest)(joybus_t *jb, uint32_t rest_bits, uint8_t *out, size_t nbytes, uint32_t deadline) {
    pio_sm_put(jb->pio, jb->sm, rest_bits - 1);
    for (size_t i = 0; i < nbytes; i++) {
        uint32_t w;
        if (!rx_get(jb, deadline, &w) || aborted(jb)) goto fail;
        out[i] = (uint8_t)w;
    }
    uint32_t w;                                             // partial byte: the stop bit
    if (!rx_get(jb, deadline, &w) || aborted(jb)) goto fail;
    jb->stats.frames++;
    return true;
fail:
    if (aborted(jb)) abort_cleanup(jb);
    else recover(jb);                                       // SM wedged: should not happen
    return false;
}

// ---------------------------------------------------------------------------
// host
// ---------------------------------------------------------------------------
joybus_result_t RAM(joybus_host_xfer)(joybus_t *jb, const uint8_t *tx, size_t tx_len,
                                      uint8_t *rx, size_t rx_len, uint32_t timeout_us) {
    if (!tx_len || tx_len > JOYBUS_MAX_FRAME_BYTES || !rx_len || rx_len > JOYBUS_MAX_FRAME_BYTES) {
        return JOYBUS_ERR_ARG;
    }
    // stale input (noise since the last call) would be mistaken for the reply
    if (rx_ready(jb) || aborted(jb) || !in_idle(jb)) recover(jb);

    uint32_t t0 = time_us_32();
    tx_frame(jb, tx, tx_len, jb->hdr_host);
    uint32_t deadline = t0 + (uint32_t)(8 * tx_len + 1) * US_PER_BIT + 2 + timeout_us;

    uint32_t w;
    if (!rx_get(jb, deadline, &w)) { jb->stats.no_reply++; return JOYBUS_NO_REPLY; }
    if (aborted(jb)) { abort_cleanup(jb); return JOYBUS_SHORT; }
    rx[0] = (uint8_t)w;

    if (!rx_rest(jb, (uint32_t)(rx_len - 1) * 8 + 1, rx + 1, rx_len - 1, time_us_32() + FRAME_DEADLINE_US)) {
        return JOYBUS_SHORT;
    }

    // An over-long reply keeps clocking. Let the device's stop bit finish
    // (2 us low, sampled at ~1.75 us), then the line must stay quiet.
    uint32_t t = time_us_32();
    while (!gpio_get(jb->pin) && time_us_32() - t < 3) tight_loop_contents();
    t = time_us_32();
    while (time_us_32() - t < LONG_CHECK_US) {
        if (rx_ready(jb) || !gpio_get(jb->pin)) {
            jb->stats.long_replies++;
            recover(jb);
            return JOYBUS_LONG;
        }
    }
    return JOYBUS_OK;
}

// ---------------------------------------------------------------------------
// device
// ---------------------------------------------------------------------------
bool RAM(joybus_device_service)(joybus_t *jb, const joybus_device_ops_t *ops) {
    if (!rx_ready(jb)) {
        if (aborted(jb)) abort_cleanup(jb);                 // noise / runt (< 8 bits)
        return false;
    }
    uint32_t w = pio_sm_get(jb->pio, jb->sm);
    if (aborted(jb)) { abort_cleanup(jb); return false; }

    uint8_t cmd[JOYBUS_MAX_FRAME_BYTES];
    cmd[0] = (uint8_t)w;
    int n = ops->cmd_len(ops->ctx, cmd[0]);                 // must be quick: ~2 us budget for the whole step
    uint32_t deadline = time_us_32() + FRAME_DEADLINE_US;

    if (n <= 0 || n > JOYBUS_MAX_FRAME_BYTES) {
        // unknown length: receive until the line goes quiet, then ignore
        pio_sm_put(jb->pio, jb->sm, 0xFFFFu);
        while (!aborted(jb) && (int32_t)(time_us_32() - deadline) < 0) {
            while (rx_ready(jb)) (void)pio_sm_get(jb->pio, jb->sm);
        }
        if (aborted(jb)) abort_cleanup(jb); else recover(jb);
        jb->stats.unknown++;
        return true;
    }

    if (!rx_rest(jb, (uint32_t)(n - 1) * 8 + 1, cmd + 1, (size_t)n - 1, deadline)) return true;

    uint8_t reply[JOYBUS_MAX_FRAME_BYTES];
    int r = ops->handle(ops->ctx, cmd, (size_t)n, reply);
    if (r > 0 && r <= JOYBUS_MAX_FRAME_BYTES) {
        tx_frame(jb, reply, (size_t)r, jb->hdr_device_stop);
        jb->stats.replies++;
    } else {
        jb->stats.unknown++;
    }
    return true;
}

// ---------------------------------------------------------------------------
// N64 controller adapter
// ---------------------------------------------------------------------------
static int RAM(n64_ops_cmd_len)(void *ctx, uint8_t cmd) { (void)ctx; return n64_cmd_len(cmd); }
static int RAM(n64_ops_handle)(void *ctx, const uint8_t *cmd, size_t len, uint8_t *reply) {
    return n64_controller_handle((n64_controller_t *)ctx, cmd, len, reply);
}

joybus_device_ops_t joybus_n64_controller_ops(n64_controller_t *c) {
    return (joybus_device_ops_t){ .cmd_len = n64_ops_cmd_len, .handle = n64_ops_handle, .ctx = c };
}
