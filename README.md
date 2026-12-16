# n64-ble-bridge

Wireless link for an original Nintendo 64 controller, built from two Pico Ws:

```
N64 controller ─Joybus─▶ capture Pico ─BLE (7.5 ms)─▶ emulator Pico ─Joybus─▶ N64 console
```

- `lib/joybus/` — one PIO program that is Joybus host and device on one pin,
  with count-based framing so replies start ~1.6 µs after the console's stop
  bit, like a real controller. Plus pak CRCs and an N64 controller /
  rumble-pak model in pure C. See `docs/engine.md`.
- `capture/` — controller-side firmware: Joybus host on core 1, bonded BLE
  peripheral on core 0, rumble pak, battery, sleep. See `docs/capture.md`.
- `emulator/` — console-side firmware: Joybus device on core 1 (RAM, polled),
  bonded BLE central on core 0, rumble pak emulation, watchdog.
  See `docs/emulator.md`.
- `tests/` — host unit tests (`cmake -S tests -B build-tests && ctest --test-dir build-tests`);
  `tools/piosim.py` — cycle-level PIO simulator, run after any `.pio` edit.
- `docs/hardware.md` — wiring (one 1 kΩ resistor, no diode).
- `docs/engine.md` — how the PIO program works and its timing budget.

## Build

Open the folder in VS Code with the Raspberry Pi Pico extension (SDK 2.2.0,
toolchain 14_2_Rel1 — same as your other Pico projects); it configures and
builds both targets. Or from a shell with the SDK on `PICO_SDK_PATH`:

```sh
cmake -S . -B build -G Ninja
ninja -C build
```

Outputs: `build/capture/capture.uf2` and `build/emulator/emulator.uf2`.
Flash each Pico W over BOOTSEL (or the VS Code tasks). Both boards log over
USB serial.

## Bring-up order

1. **Capture Pico + controller only.** Serial should print `controller:
   present (pak status 0x..)`; the `stats:` line every 10 s should show
   `ok` tracking `polls` and `bad 0`. A scope on GP16 shows a 1-byte command
   every 20 ms (2 ms once the receiver subscribes) followed by the reply.
2. **Emulator Pico + console only.** No BLE needed: it answers with a
   neutral controller. The console should see a controller; the `bus:` line
   every 5 s shows `replies` tracking `frames` and `aborts` near 0.
3. **Pair.** First boot of both: the capture board opens its pairing window,
   the emulator (LED slow blink) pairs with it. LED solid = live; buttons on
   the real controller reach the console. Re-pair: see `docs/capture.md`;
   make the emulator forget its board by holding BOOTSEL at power-up for 3 s.

## Status

v2: buttons + stick, rumble pak, bonded link, Pico W and Pico 2 W. Not yet:
memory pak (see `docs/engine.md`). Untested on hardware as of this revision.
