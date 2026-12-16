# n64-ble-bridge

Wireless link for an original Nintendo 64 controller, built from two Pico Ws:

```
N64 controller ─Joybus─▶ capture Pico ─BLE (7.5 ms)─▶ emulator Pico ─Joybus─▶ N64 console
```

- `lib/joybus/` — a single PIO program that is host, device **and** sniffer
  on one pin. Reusable for any Joybus device you want to emulate or tap.
- `capture/` — identifies then polls the controller (2 ms while linked), pushes
  state changes over a GATT notify characteristic; battery service + status LED.
- `emulator/` — answers the console as a controller from a cached state;
  BLE updates the cache. The console never waits on the radio.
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
2. **Emulator Pico + console only.** No BLE needed: it answers 0x00/0x01 with
   a neutral controller. The console should see a controller (start screen
   reacts to nothing, but no "no controller" message).
3. **Both powered.** Emulator LED turns on when subscribed; buttons on the real
   controller reach the console.

## Status

v1: buttons + stick, no pak. See `docs/engine.md` for the roadmap items.
