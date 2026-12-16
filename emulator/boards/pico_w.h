// Raspberry Pi Pico W (RP2040 + CYW43439). Reference for custom boards:
// copy this file, change what differs, configure with -DEMULATOR_BOARD=<name>.
#ifndef BOARD_PICO_W_H
#define BOARD_PICO_W_H

#define BOARD_NAME              "pico_w"
#define BOARD_ID                1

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
