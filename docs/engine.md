# The Joybus PIO engine

`lib/joybus/joybus.pio` is one 31-instruction program that does both
directions on one pin, in one state machine. Roles are not configured — they
fall out of who talks first:

| Role    | What the CPU does                                             |
|---------|---------------------------------------------------------------|
| host    | `joybus_send(cmd)`, reply arrives in the RX callback           |
| device  | wait for a command in the RX callback, `joybus_send(reply)`    |
| sniffer | never send; every frame on the wire hits the RX callback       |

Clock: 8 PIO cycles per µs (sys 125 MHz ÷ 15.625). The divider is computed
from `clock_get_hz(clk_sys)` at init, so it survives a different system clock.

## State machine

```
idle ──(TX FIFO has a header)──▶ tx: header → bits → stop bit → idle
  │
  └──(line goes low)──▶ rx: sample bit 2 µs after each falling edge,
                            4.5 µs with no edge = end of frame → IRQ → idle
```

**Idle loop (4 cycles).** `pull noblock` loads the header if the CPU queued
one, otherwise copies X into the OSR. X is kept at `0xFFFFFFFF` by every exit
path (`jmp x--` falling through), so `mov y, !osr` yields 0 exactly when
there was nothing to send. The same loop watches the pin with `jmp pin`.

**TX is branch-free.** Every Joybus bit is: 1 µs low, then 2 µs at the bit's
value, then 1 µs high. So the SM does `set pindirs,1` / `out pindirs,1` /
`set pindirs,0` with fixed delays and the CPU pre-inverts the payload
(pindirs 1 = drive low). The stop bit's low time is a loop count carried in a
trailer word, so one program serves both the 1 µs console stop and the 2 µs
controller stop.

**RX samples pulse width.** On a falling edge the SM waits 2 µs and shifts
in the pin state: still low → 0, back high → 1. Then it waits for the line to
go high and polls for the next falling edge in a 2-cycle loop with an 18-loop
(4.5 µs) timeout. Timeout = frame over.

**Exact bit counts.** Autopush pushes a word every 8 bits. At end of frame the
SM shifts in a `1` marker and then pads zeros one at a time until the push
fires (it watches the ISR read back as 0). The last word is therefore
`[k data bits][1][7-k zeros]` and the CPU recovers `k` from the lowest set
bit. Stop bits are delivered like data; `joybus_frame_bytes()` strips a single
trailing stop bit, `joybus_bits_extract()` handles merged sniffer frames.

## CPU side

- **TX** is one DMA burst per frame (`header, ~byte…, trailer`), paced by the
  TX FIFO DREQ. `joybus_send()` returns immediately; frames up to 40 bytes.
- **RX** is drained by the PIO IRQ (highest priority) on both *RX FIFO not
  empty* and the SM's *frame complete* flag (`irq 0 rel`, one flag per SM).
  The callback runs in that IRQ with the finished frame.
- A second instance on the same PIO block reuses the loaded program (e.g. a
  host SM on one pin and a sniffer SM on another). The program takes 31 of 32
  slots, so the CYW43 SPI driver lands on the other PIO block; init order
  does not matter.

## Timing budget (device role)

```
console stop bit ends ─┬─ 4.5 µs gap timeout
                       ├─ ~1 µs IRQ entry + FIFO drain + decode
                       ├─ ~1 µs DMA start, SM picks up header (≤ 0.5 µs)
                       └─ first reply bit at roughly +7 µs
```

A real controller answers in ~2–3 µs. The console gives a device about
62.5 µs to start its reply (n64brew Joybus Protocol page), so ~7 µs has a wide
margin; if a game turns out to be
picky, shorten `set x, 17` in the RX gap loop (each count is 0.25 µs, keep
≥ 1 µs margin above the 3 µs high phase of a "1" bit).

## What v1 does not do

- **Pak support.** The emulator reports "no pak" (0x02). A 0x02 read must be
  answered in µs, so a memory pak would have to live on the emulator Pico;
  rumble would go the other way as an async BLE write (characteristic exists,
  unused).
- **Bus-level validation of unknown commands.** Anything other than
  0x00/0x01/0xFF is counted and ignored.

## Regression check

`tools/piosim.py` is a small cycle-level simulator of the PIO subset the
program uses. It asserts the exact bit timings, stop-bit lengths, RX bit
counts and the merged-frame decode against the assembled `joybus.pio.h`:

```sh
python3 tools/piosim.py build/lib/joybus/joybus.pio.h
```
