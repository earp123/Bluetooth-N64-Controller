add_executable(capture main.c)

pico_btstack_make_gatt_header(capture PRIVATE ${CMAKE_CURRENT_LIST_DIR}/bridge.gatt)

target_link_libraries(capture
    joybus
    bridge_common
    pico_stdlib
    hardware_adc
    hardware_watchdog
    pico_cyw43_arch_none
    pico_btstack_cyw43
    pico_btstack_ble
)

pico_enable_stdio_usb(capture 1)
pico_enable_stdio_uart(capture 0)

pico_add_extra_outputs(capture)
