// Raspberry Pi Pico W (RP2040 + CYW43439). Also the reference for custom boards:
// copy this file, change what differs, build with -DCAPTURE_BOARD=<name>.
#ifndef BOARD_PICO_W_H
#define BOARD_PICO_W_H

#define BOARD_NAME              "pico_w"
#define BOARD_ID                1

// Joybus data line. Needs an external pull-up to 3V3 (1 kOhm on the Pico W build).
#define BOARD_JOYBUS_PIN        16

// Status LED: on the CYW43 (WL_GPIO0). For a plain GPIO LED define
// BOARD_LED_GPIO <pin> (and BOARD_LED_ACTIVE_LOW if needed) instead.
#define BOARD_LED_CYW43         1

// Battery sense: VSYS through the on-board 3:1 divider on ADC3 (GPIO29).
// GPIO29 doubles as the CYW43 SPI clock, so reads must hold the CYW43 lock.
#define BOARD_VSYS_ADC_GPIO     29
#define BOARD_VSYS_DIVIDER_NUM  3
#define BOARD_VSYS_DIVIDER_DEN  1
#define BOARD_VSYS_SHARED_CYW43 1

// External power present (USB): CYW43 WL_GPIO2. Custom boards: BOARD_VBUS_GPIO <pin>.
#define BOARD_VBUS_CYW43        1

// Optional: GPIO that switches the controller's 3V3 (high = on). Lets sleep
// mode cut the controller's few mA. Not present on a bare Pico W.
// #define BOARD_CTRL_POWER_GPIO  15

// Optional: GPIO that holds a soft-power latch (high = stay on). If present,
// sleep becomes a true power-off. Not present on a bare Pico W.
// #define BOARD_POWER_HOLD_GPIO  14

#endif
