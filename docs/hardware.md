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

Status LED, pairing and sleep behaviour: see `docs/capture.md`.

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
| 3V3          | VSYS via Schottky (D1), or nothing | see power options below |

The console's data line is 3.3 V logic, directly compatible with the RP2040.

**Power options**

- *USB (bench / bring-up):* leave console 3V3 unconnected.
- *From the console (installed):* console 3V3 → anode of a Schottky diode
  (e.g. 1N5817 / BAT54) → cathode to **VSYS** (pin 39). VSYS accepts
  1.8–5.5 V and the on-board buck-boost makes a clean 3.3 V from it. The
  diode stops USB 5 V from back-feeding the console's 3.3 V rail when you
  plug in USB for flashing or logs. Never feed the console 3V3 into the
  Pico's **3V3** pin: with USB attached two regulators fight.
- Budget: Pico W with BLE connected draws roughly 30–50 mA, less than the
  Pi Zero W receiver that previously ran from this same controller-port 3.3 V
  without trouble. A real pak is never plugged into the emulator side (the
  rumble pak is emulated), so nothing else shares that rail.

The emulator answers the console as soon as it boots (neutral controller,
nothing pressed), before BLE is up, so the console always sees a controller.
Status LED and pairing: see `docs/emulator.md`.

## Scope checklist

- Bit period 4.0 µs; "0" = 3 µs low / 1 µs high; "1" = 1 µs low / 3 µs high.
- Console stop bit 1 µs low; controller stop bit 2 µs low.
- Rise time on GP16 after release should be well under 0.5 µs (R1 × cable C).
- The emulator's reply starts ~1.6 µs after the console's stop bit ends
  (OEM controllers: 1–3 µs). The console allows about 62.5 µs
  ([n64brew: Joybus Protocol](https://n64brew.dev/wiki/Joybus_Protocol)).
  If you see ~5 µs or more, the bus core is being held up: check that
  nothing else runs on core 1.
