# Capture firmware (controller side)

Battery-powered board on the OEM controller. Polls it over Joybus and streams
its state to the receiver over BLE (contract v2, `common/bridge_protocol.h`).

## Structure

| File | Role | Host-tested |
|------|------|:---:|
| `controller.c` | Controller state machine: identify, poll, pak probe, rumble | ✓ |
| `n64_pak.c` | Pak address/data CRCs, 0x02/0x03 frame builders | ✓ |
| `battery.c` | VSYS filtering, LiPo %, low/critical with hysteresis | ✓ |
| `power.c` | Sleep policy | ✓ |
| `combo.c` | Re-pair gesture detector | ✓ |
| `ctrl_task.c` | Runs the controller on core 1, shares snapshots with core 0 | |
| `bus.c` | Joybus host transport (adapter over `lib/joybus`) | |
| `link.c` | BLE peripheral: bridge + battery services, bonding, pairing window | |
| `hal.c` + `boards/*.h` | Board pins: Joybus, LED, VSYS sense, VBUS, optional power switches | |
| `main.c` | Wiring, LED, watchdog, awake/sleep boot modes | |

Host tests: `cmake -S tests/capture -B build-tests && cmake --build build-tests && ctest --test-dir build-tests`.

## Controller handling

- Unplugged: sends `0x00` until a controller answers `05 00 xx`.
- Pak in the slot: probes it (write/read `0x8000`) to tell rumble, transfer and
  memory/other paks apart, then turns the rumble motor off.
- Running: `0x01` every 2 ms while the receiver is linked (20 ms otherwise),
  `0x00` every 100 polls to notice pak insert/removal, a rumble write
  (`0xC000`) whenever the receiver's rumble request changes.
- Five bad transactions in a row = unplugged; the report goes neutral.

## Pairing

- First boot (no bond): pairable until a receiver bonds. LED blinks fast.
- After that it only accepts its bonded receiver; anything else is disconnected.
- Re-pair: hold **L + R + Z + D-pad up for 3 s** on the controller. Opens a
  60 s window and drops the current receiver.
- Bonds live in the last flash sectors (BTstack TLV); reflashing the app keeps them.

## LED

| Pattern | Meaning |
|---------|---------|
| fast blink (5 Hz) | pairing window open |
| short blink every 1 s | waiting for the receiver |
| 1 Hz 50% flash | receiver linked, no controller answering |
| solid with a dip every 2 s | linked, battery low |
| solid | linked and streaming |
| off | asleep |

## Power

Sleep is entered after 5 min with no receiver, 20 min linked with no input,
or when the battery reads critical (< 3.30 V). Never on external (USB) power.
Sleep = reboot with the radio off, 48 MHz clock, controller polled every
100 ms; pressing **Start** wakes it (if the battery is above 3.45 V). On a
board with a soft-power latch (`BOARD_POWER_HOLD_GPIO`) sleep is a true
power-off instead.

A 1 s watchdog resets the board if the radio loop hangs or core 1 stops
making Joybus transactions for 500 ms.

## Porting to a custom board

Copy `boards/pico_w.h` to `boards/<name>.h`, change the pins, and build with
`-DCAPTURE_BOARD=<name>` (and the matching `PICO_BOARD`). The radio must be a
CYW43439 (Pico W / Pico 2 W / RM2 module) for now.

## Bring-up checks

USB serial prints a `stats:` line every 10 s: controller present, pak type,
transactions ok/bad/CRC errors, unplug count, link state, VSYS. On a healthy
link `bad` stays at 0 and `ok` tracks `xfers`.
