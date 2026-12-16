# Hardware

Both boards use **GP16** as the Joybus data line (`JOYBUS_PIN` in
`common/bridge_protocol.h`). The line is a single open-drain wire, idle high,
pulled up by whoever is the host. The PIO never drives it high: the GPIO output
latch is held low and the state machine only toggles the pin direction.
That is the whole trick — **no diode is needed** on either board.

```
                        ┌──────────────┐
    N64 controller ──── │ capture Pico │ ─ ─ BLE ─ ─ │ emulator Pico │ ──── N64 console
    (host role)         └──────────────┘             └───────────────┘      (device role)
```

## Capture Pico ↔ original controller (Pico is the host)

| Controller plug | Pico W        | Note                                   |
|-----------------|---------------|----------------------------------------|
| GND             | GND           |                                        |
| DATA            | GP16          | **1 kΩ pull-up from GP16 to 3V3** (R1) |
| 3V3 (VCC)       | 3V3 (OUT)     | controller draws a few mA              |
| —               | VSYS + GND    | 1S LiPo (3.0–4.2 V), see below         |

**Battery.** Feed a single-cell LiPo into VSYS (pin 39) through a Schottky
diode (Pico datasheet §4.5) so USB can be plugged in at the same time; charge
it with an external charger board (e.g. TP4056). The firmware reads VSYS on
ADC3 every 10 s and publishes it as the standard BLE Battery Service (0x180F),
mapped to a LiPo discharge curve, so phones and the receiver can read it.
The diode drop makes the reported level read a little low (~0.2–0.3 V).

**Status LED (capture Pico).** Short blink every second = waiting for the
receiver; slow flash = receiver linked, no controller answering; solid =
linked and streaming. USB serial prints a `stats:` line every 10 s (polls,
good replies, bad replies, notifies, VSYS).

R1 is mandatory. The RP2040's internal pull-up (~50 kΩ) is enabled as a
backup, but with cable capacitance it rises in several µs and the receiver
would see our own stop bit as the start of a reply.

Controller plug pinout (looking into the plug, flat side up): the three pins
are **GND – DATA – 3V3** left to right. Verify with a meter before powering.

## Emulator Pico ↔ console (console is the host)

| Console port | Pico W | Note                                             |
|--------------|--------|--------------------------------------------------|
| GND          | GND    | common ground is required                        |
| DATA         | GP16   | the console provides the pull-up; add nothing    |
| 3V3          | —      | **leave unconnected**; power the Pico from USB   |

The console's data line is 3.3 V logic, directly compatible with the RP2040.

## Sniffing a real console + controller

Tap DATA and GND of a live link into GP16/GND of any Pico running this engine
and never call `joybus_send()`. Every frame on the wire arrives in the RX
callback. The console's command and the controller's reply usually come back
as one merged frame (the reply starts inside the 4.5 µs end-of-frame gap);
`joybus_bits_extract()` slices it using the command → reply-length table.

## Scope checklist

- Bit period 4.0 µs; "0" = 3 µs low / 1 µs high; "1" = 1 µs low / 3 µs high.
- Console stop bit 1 µs low; controller stop bit 2 µs low.
- Rise time on GP16 after release should be well under 0.5 µs (R1 × cable C).
- A real controller answers a few µs after the console's stop bit. The emulator
  answers ~7 µs after it (4.5 µs gap timeout + IRQ + DMA start) — well within
  what the PIF tolerates.
