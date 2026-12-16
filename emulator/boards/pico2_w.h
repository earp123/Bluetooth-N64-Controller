// Raspberry Pi Pico 2 W (RP2350 + CYW43439). Same pinout as the Pico W.
// Configure with -DPICO_BOARD=pico2_w.
#ifndef BOARD_PICO2_W_H
#define BOARD_PICO2_W_H

#define BOARD_NAME              "pico2_w"
#define BOARD_ID                2

// Joybus data line to the console. The console provides the pull-up.
#define BOARD_JOYBUS_PIN        16

// Status LED on the CYW43 (WL_GPIO0). For a plain GPIO LED define
// BOARD_LED_GPIO <pin> (and BOARD_LED_ACTIVE_LOW if needed) instead.
#define BOARD_LED_CYW43         1

// "Forget bonded controller" button, held for 3 s at power-up.
// BOARD_FORGET_BOOTSEL uses the Pico's BOOTSEL button; a custom board can
// define BOARD_FORGET_GPIO <pin> (active low, internal pull-up) instead.
#define BOARD_FORGET_BOOTSEL    1

#endif
