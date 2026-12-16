# The Joybus engine (`lib/joybus`)

```
lib/joybus/
  joybus.pio      one 32-instruction PIO program: TX + RX, host + device
  joybus.c/.h     init, host transfers, device service loop (RAM, polled)
  joybus_crc.c/.h pak address checksum + data CRC        (pure C, host-tested)
  joybus_n64.c/.h N64 commands, state layout, controller
                  + rumble-pak device model              (pure C, host-tested)
```

## Why count-based RX

The first engine detected the end of a frame with a 4.5 µs no-edge timeout and
then raised an interrupt, so a reply started ~7 µs after the console's stop
bit. It worked, but it is not what a controller does (1–3 µs), and it tied
the reply to interrupt latency on a core that also runs the radio.

The new program never waits for silence. It receives the **first byte**,
then blocks on the TX FIFO for one word from the CPU: **how many bits follow
(stop bit included), minus one**. The CPU knows that from the first byte
(device: the command's length; host: the reply it asked for). The SM counts
exactly that many bits and is done, so:

- a device reply starts **~1.6 µs** after the console's stop bit ends
  (`push [8]` sets the turnaround), the same as an OEM controller;
- a host knows a reply is complete the moment its stop bit is sampled.

The catch is the deadline: the count must arrive before the next falling
edge, **~1.9 µs** after the first byte is pushed (simulated margin). So the
bus runs from a **dedicated core in a polling loop with all code in RAM**,
not from an interrupt. Both firmwares put it on core 1; BTstack and the CYW43
driver stay on core 0.

## Wire format

8 PIO cycles per µs. Every bit is 1 µs low, 2 µs at the bit's value, 1 µs
high, so TX is branch-free: `set pindirs 1` / `out pindirs 1` / `set pindirs 0`
with the payload pre-inverted by the CPU (pindir 1 = drive low). The output
latch is held low forever, so the pin is open-drain and needs no diode.

| FIFO | word | content |
|---|---|---|
| TX | header | `(nbits - 1) << 16 \| stop_loops` (stop low = 2 + loops cycles) |
| TX | data | 32 payload bits, MSB first, inverted |
| TX | count | (mid-RX) bits still to come incl. stop, minus one |
| RX | byte | autopush every 8 bits, byte in bits [7:0] |
| RX | last | explicit push of the partial byte (holds the stop bit) |

RX samples each bit ~1.9 µs after its falling edge. **8 µs without an edge
mid-frame aborts** the frame: the SM sets IRQ flag `0 rel` *then* pushes the
partial byte, so a CPU that reads a word and then sees the flag knows to
discard it. That covers runts and glitches, truncated frames and unknown
commands (the device sends a count of 0xFFFF and lets the abort end it).

The idle loop watches the TX FIFO (`mov y, status`) and the pin together, so
"send" and "a frame starts" need no mode switch.

## C API

```c
joybus_config_t cfg = { .pin = 16 };          // .pio = NULL picks a block with room
joybus_init(&bus, &cfg);                      // call on the bus core

// host (capture side)
joybus_result_t r = joybus_host_xfer(&bus, cmd, 1, reply, 4, 100 /*us*/);
// JOYBUS_OK / NO_REPLY / SHORT / LONG

// device (emulator side)
joybus_device_ops_t ops = joybus_n64_controller_ops(&ctrl);
for (;;) joybus_device_service(&bus, &ops);
```

Per-port counters live in `bus.stats`. Several ports can share one PIO block
(program loaded once, one SM each), so a 4-port adapter is four `joybus_t`.

## Timing budget, device

```
console stop bit falls ──┬─ 1.9 us  stop bit sampled, last word pushed
                         ├─ ~0.3 us CPU: handler fills the reply, queues it
                         ├─ 1.0 us  push [8] turnaround
                         └─ first reply bit ≈ 1.6 us after the stop bit ends
```

Pak reads/writes add the data CRC (~10 µs from RAM) before the reply; still
far inside the console's ~62.5 µs window.

## Regression checks

- `tools/piosim.py` — cycle-level model of the PIO subset the program uses.
  Checks TX timing, device decode of 1/3/35-byte commands, reply turnaround,
  CPU latency margin, ±0.25 µs console jitter, runts, truncated and unknown
  frames, host transfers incl. a slow pull-up:
  `python3 tools/piosim.py build/lib/joybus/joybus.pio.h`
- `tests/joybus` — CRCs (with known vectors) and the controller/rumble-pak
  model, on the host: `cmake -S tests -B build-tests && ctest --test-dir build-tests`

## Not supported (by design)

- **Sniffing** a live console↔controller link: the count must come from the
  CPU, which a passive tap can't provide in time for the reply. Use a logic
  analyser.
- **Memory pak emulation**: the model reports a memory pak as "no pak". The
  32 KB would fit in RAM; persisting it to flash without stalling the bus core
  is the open design question.
