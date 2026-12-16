#include "joybus.h"

#include <string.h>
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "pico/stdlib.h"
#include "joybus.pio.h"

// ---------------------------------------------------------------------------
// instance registry: one PIO IRQ handler per PIO block services every joybus
// state machine on that block
// ---------------------------------------------------------------------------
static joybus_t *s_inst[NUM_PIOS][4];
static int       s_offset[NUM_PIOS];     // program offset per PIO, -1 if not loaded
static bool      s_registry_ready;

static void registry_init(void) {
    if (s_registry_ready) return;
    for (uint i = 0; i < NUM_PIOS; i++) s_offset[i] = -1;
    s_registry_ready = true;
}

// ---------------------------------------------------------------------------
// RX path (IRQ context). The whole IRQ -> callback -> joybus_send path lives
// in RAM so the reply never waits on an XIP cache miss.
// ---------------------------------------------------------------------------
static inline void __not_in_flash_func(rx_push_word)(joybus_t *jb, uint32_t w) {
    uint32_t n = jb->rx.nbits >> 3;             // bytes so far
    if (n < sizeof(jb->rx.data)) {
        jb->rx.data[n] = (uint8_t)w;
        jb->rx.nbits += 8;
    } else {
        jb->rx.overflow = true;
    }
}

static inline void __not_in_flash_func(rx_drain)(joybus_t *jb) {
    while (!pio_sm_is_rx_fifo_empty(jb->pio, jb->sm)) {
        rx_push_word(jb, pio_sm_get(jb->pio, jb->sm));
    }
}

static void __not_in_flash_func(rx_finish)(joybus_t *jb) {
    joybus_frame_t *f = &jb->rx;
    uint32_t n = f->nbits >> 3;
    if (n == 0) {                               // no terminator?! treat as empty
        f->nbits = 0;
    } else {
        // last byte is the terminator [k data][1][7-k zeros]
        uint8_t t = f->data[n - 1];
        uint32_t k;
        if (t == 0) {
            k = 0;                              // malformed; keep it simple
        } else {
            uint32_t p = 0;                     // marker position (no CTZ on M0+, avoid a libgcc call in flash)
            while (!(t & (1u << p))) p++;
            k = 7 - p;
            f->data[n - 1] = t & (uint8_t)~((2u << p) - 1u);
        }
        f->nbits = 8 * (n - 1) + k;
    }

    // SM stalled because we did not drain the FIFO in time: data is suspect
    uint32_t stall = 1u << (PIO_FDEBUG_RXSTALL_LSB + jb->sm);
    if (jb->pio->fdebug & stall) {
        jb->pio->fdebug = stall;
        f->overflow = true;
    }

    jb->stats_frames++;
    if (f->overflow) jb->stats_overflow++;
    if (jb->cb) jb->cb(jb, f, jb->cb_user);

    f->nbits = 0;
    f->overflow = false;
}

static void __not_in_flash_func(service_pio)(PIO pio) {
    uint idx = pio_get_index(pio);
    for (uint sm = 0; sm < 4; sm++) {
        joybus_t *jb = s_inst[idx][sm];
        if (!jb) continue;
        rx_drain(jb);
        if (pio_interrupt_get(pio, sm)) {
            pio_interrupt_clear(pio, sm);
            rx_drain(jb);                       // terminator lands 3 cycles before the flag
            rx_finish(jb);
        }
    }
}

static void __not_in_flash_func(pio0_irq_handler)(void) { service_pio(pio0); }
static void __not_in_flash_func(pio1_irq_handler)(void) { service_pio(pio1); }
#if NUM_PIOS > 2
static void __not_in_flash_func(pio2_irq_handler)(void) { service_pio(pio2); }
#endif

static irq_handler_t handler_for(PIO pio) {
    switch (pio_get_index(pio)) {
        case 0: return pio0_irq_handler;
        case 1: return pio1_irq_handler;
#if NUM_PIOS > 2
        case 2: return pio2_irq_handler;
#endif
        default: return NULL;
    }
}

// ---------------------------------------------------------------------------
// init
// ---------------------------------------------------------------------------
static bool claim_sm(joybus_t *jb, uint pin) {
    // reuse an already-loaded copy of the program if one has a free SM
    for (uint i = 0; i < NUM_PIOS; i++) {
        if (s_offset[i] < 0) continue;
        PIO pio = pio_get_instance(i);
        int sm = pio_claim_unused_sm(pio, false);
        if (sm >= 0) {
            jb->pio = pio;
            jb->sm = (uint)sm;
            return true;
        }
    }
    // otherwise find a PIO with all 32 slots free
    PIO pio; uint sm, offset;
    if (!pio_claim_free_sm_and_add_program_for_gpio_range(&joybus_program, &pio, &sm, &offset, pin, 1, true)) {
        return false;
    }
    s_offset[pio_get_index(pio)] = (int)offset;
    jb->pio = pio;
    jb->sm = sm;
    return true;
}

bool joybus_init(joybus_t *jb, uint pin) {
    registry_init();
    memset(jb, 0, sizeof(*jb));
    jb->pin = pin;

    if (!claim_sm(jb, pin)) return false;

    jb->dma_ch = dma_claim_unused_channel(false);
    if (jb->dma_ch < 0) return false;
    dma_channel_config dc = dma_channel_get_default_config((uint)jb->dma_ch);
    channel_config_set_transfer_data_size(&dc, DMA_SIZE_32);
    channel_config_set_read_increment(&dc, true);
    channel_config_set_write_increment(&dc, false);
    channel_config_set_dreq(&dc, pio_get_dreq(jb->pio, jb->sm, true));
    dma_channel_configure((uint)jb->dma_ch, &dc, &jb->pio->txf[jb->sm], jb->tx_words, 0, false);

    uint idx = pio_get_index(jb->pio);
    s_inst[idx][jb->sm] = jb;

    joybus_program_init(jb->pio, jb->sm, (uint)s_offset[idx], pin);

    // IRQ: RX FIFO not empty + SM "frame complete" flag, highest priority
    uint irqn = pio_get_irq_num(jb->pio, 0);
    irq_handler_t h = handler_for(jb->pio);
    if (irq_get_exclusive_handler(irqn) != h) {
        irq_set_exclusive_handler(irqn, h);
        irq_set_priority(irqn, PICO_HIGHEST_IRQ_PRIORITY);
        irq_set_enabled(irqn, true);
    }
    pio_set_irq0_source_enabled(jb->pio, (enum pio_interrupt_source)(pis_sm0_rx_fifo_not_empty + jb->sm), true);
    pio_set_irq0_source_enabled(jb->pio, (enum pio_interrupt_source)(pis_interrupt0 + jb->sm), true);

    pio_sm_set_enabled(jb->pio, jb->sm, true);
    return true;
}

void joybus_set_rx_callback(joybus_t *jb, joybus_rx_cb_t cb, void *user) {
    jb->cb_user = user;
    __compiler_memory_barrier();
    jb->cb = cb;
}

// ---------------------------------------------------------------------------
// TX
// ---------------------------------------------------------------------------
bool __not_in_flash_func(joybus_idle)(const joybus_t *jb) {
    // idle loop = first 3 instructions + the `jmp pin idle` at joybus_offset_rx_poll
    uint pc = pio_sm_get_pc(jb->pio, jb->sm) - (uint)s_offset[pio_get_index(jb->pio)];
    return pc < 3 || pc == joybus_offset_rx_poll;
}

bool __not_in_flash_func(joybus_tx_busy)(const joybus_t *jb) {
    // DMA still feeding, words still queued, or the SM still clocking out
    // (or receiving): queueing a header now would corrupt the bus.
    return dma_channel_is_busy((uint)jb->dma_ch)
        || !pio_sm_is_tx_fifo_empty(jb->pio, jb->sm)
        || !joybus_idle(jb);
}

bool __not_in_flash_func(joybus_send)(joybus_t *jb, const uint8_t *bytes, size_t len, joybus_stop_t stop) {
    if (len == 0 || len > JOYBUS_MAX_FRAME_BYTES) return false;
    if (joybus_tx_busy(jb)) return false;

    uint32_t *w = jb->tx_words;
    *w++ = (uint32_t)(8 * len - 1) << 16;
    for (size_t i = 0; i < len; i++) *w++ = (uint32_t)(uint8_t)~bytes[i] << 24;
    *w++ = (uint32_t)(stop == JOYBUS_STOP_AS_DEVICE ? JOYBUS_STOP_LOOPS_DEVICE : JOYBUS_STOP_LOOPS_HOST) << 24;

    dma_channel_set_read_addr((uint)jb->dma_ch, jb->tx_words, false);
    dma_channel_set_trans_count((uint)jb->dma_ch, (uint32_t)(len + 2), true);
    return true;
}

// ---------------------------------------------------------------------------
// frame helpers
// ---------------------------------------------------------------------------
bool joybus_bits_extract(const joybus_frame_t *f, uint32_t bit_off, uint8_t *out, size_t nbytes) {
    if (bit_off + 8 * nbytes > f->nbits) return false;
    uint32_t byte = bit_off >> 3, sh = bit_off & 7;
    for (size_t i = 0; i < nbytes; i++, byte++) {
        uint16_t v = (uint16_t)f->data[byte] << 8;
        if (byte + 1 < sizeof(f->data)) v |= f->data[byte + 1];
        out[i] = (uint8_t)(v >> (8 - sh));
    }
    return true;
}

int __not_in_flash_func(joybus_frame_bytes)(const joybus_frame_t *f, uint8_t *out, size_t max) {
    if (f->nbits < 9 || (f->nbits - 1) % 8 != 0) return -1;
    size_t n = (f->nbits - 1) / 8;
    if (n > max) return -1;
    memcpy(out, f->data, n);
    return (int)n;
}

int joybus_n64_cmd_len(uint8_t cmd) {
    switch (cmd) {
        case 0x00: case 0xFF: case 0x01: return 1;
        case 0x02: return 3;    // cmd + 2 address bytes
        case 0x03: return 35;   // cmd + 2 address bytes + 32 data bytes
        default:   return -1;
    }
}

int joybus_n64_reply_len(uint8_t cmd) {
    switch (cmd) {
        case 0x00: case 0xFF: return 3;
        case 0x01: return 4;
        case 0x02: return 33;   // 32 data bytes + CRC
        case 0x03: return 1;    // CRC
        default:   return -1;
    }
}
