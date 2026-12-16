#include "hal.h"

#include "board.h"
#include "hardware/adc.h"
#include "hardware/gpio.h"
#include "pico/stdlib.h"
#if defined(BOARD_LED_CYW43) || defined(BOARD_VBUS_CYW43) || defined(BOARD_VSYS_SHARED_CYW43)
#include "pico/cyw43_arch.h"
#endif

static bool s_radio_up;

void hal_init(bool radio_up) {
    s_radio_up = radio_up;
#ifdef BOARD_LED_GPIO
    gpio_init(BOARD_LED_GPIO);
    gpio_set_dir(BOARD_LED_GPIO, GPIO_OUT);
#endif
#ifdef BOARD_VBUS_GPIO
    gpio_init(BOARD_VBUS_GPIO);
    gpio_set_dir(BOARD_VBUS_GPIO, GPIO_IN);
#endif
#ifdef BOARD_CTRL_POWER_GPIO
    gpio_init(BOARD_CTRL_POWER_GPIO);
    gpio_set_dir(BOARD_CTRL_POWER_GPIO, GPIO_OUT);
    gpio_put(BOARD_CTRL_POWER_GPIO, 1);
#endif
#ifdef BOARD_POWER_HOLD_GPIO
    gpio_init(BOARD_POWER_HOLD_GPIO);
    gpio_set_dir(BOARD_POWER_HOLD_GPIO, GPIO_OUT);
    gpio_put(BOARD_POWER_HOLD_GPIO, 1);
#endif
#ifdef BOARD_VSYS_ADC_GPIO
    adc_init();
#endif
}

void hal_led(bool on) {
#if defined(BOARD_LED_CYW43)
    if (s_radio_up) cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
#elif defined(BOARD_LED_GPIO)
#ifdef BOARD_LED_ACTIVE_LOW
    on = !on;
#endif
    gpio_put(BOARD_LED_GPIO, on);
#else
    (void)on;
#endif
}

uint16_t hal_vsys_mv(void) {
#ifdef BOARD_VSYS_ADC_GPIO
#ifdef BOARD_VSYS_SHARED_CYW43
    if (s_radio_up) cyw43_thread_enter();      // keep the CYW43 driver off the pin
#endif
    adc_gpio_init(BOARD_VSYS_ADC_GPIO);
    adc_select_input(BOARD_VSYS_ADC_GPIO - 26);
    (void)adc_read(); (void)adc_read();        // first conversions after a mux change read low
    uint32_t sum = 0;
    for (int i = 0; i < 8; i++) sum += adc_read();
#ifdef BOARD_VSYS_SHARED_CYW43
    if (s_radio_up) cyw43_thread_exit();       // the driver reclaims the pin on its next transfer
#endif
    uint32_t mv = (sum / 8u) * 3300u / 4096u;
    return (uint16_t)(mv * BOARD_VSYS_DIVIDER_NUM / BOARD_VSYS_DIVIDER_DEN);
#else
    return 0;
#endif
}

bool hal_external_power(void) {
#if defined(BOARD_VBUS_CYW43)
    return s_radio_up && cyw43_arch_gpio_get(CYW43_WL_GPIO_VBUS_PIN);
#elif defined(BOARD_VBUS_GPIO)
    return gpio_get(BOARD_VBUS_GPIO);
#else
    return false;
#endif
}

void hal_controller_power(bool on) {
#ifdef BOARD_CTRL_POWER_GPIO
    gpio_put(BOARD_CTRL_POWER_GPIO, on);
#else
    (void)on;
#endif
}

void hal_power_off(void) {
#ifdef BOARD_POWER_HOLD_GPIO
    gpio_put(BOARD_POWER_HOLD_GPIO, 0);
    sleep_ms(500);                              // latch drops; if it does not, fall through
#endif
}
