# Emulator (console-side) firmware

Looks like an N64 controller to the console and takes its state from the
capture board over BLE. Wiring and power: `docs/hardware.md`.

## Behaviour

- From power-up the console sees a **neutral controller** (nothing pressed,
  no pak), with or without a BLE link. Link lost → neutral again within
  200 ms (supervision timeout).
- **Rumble pak**: when the capture board reports a rumble pak, the emulator
  presents one to the console (probe at 0x8000, motor at 0xC000) and forwards
  motor on/off to the capture board, which drives the real pak.
  Memory/transfer paks read as "no pak" for now.
- **Bonding**: LE Secure Connections, Just Works. With no bond, the emulator
  only connects to a capture board whose pairing window is open. After
  bonding it connects only to that board. If the capture board re-pairs (it
  lost our keys) while advertising its pairing flag, the emulator drops the
  stale bond and pairs again.
- **Forget the bonded board**: hold BOOTSEL (custom boards:
  `BOARD_FORGET_GPIO`) while powering up, for 3 s.
- **Watchdog** (2 s): fed from core 0 only while the bus loop on core 1 is
  still turning, so a hang on either core resets the board.

## Status LED

| LED | meaning |
|---|---|
| slow blink | no bond: waiting for a capture board in pairing mode |
| off | bonded, looking for our capture board |
| fast blink | connecting / securing / discovering |
| on | live |

## USB serial

Every 5 s: bus frames, replies, aborts, unknown commands; controller
poll/info/pak counters; BLE reports and sequence gaps; link state.

## Boards

`emulator/boards/<name>.h` (pin, LED, forget button). Configure with
`-DPICO_BOARD=pico2_w` for a Pico 2 W; custom boards copy `pico_w.h` and set
`-DEMULATOR_BOARD=<name>`.
