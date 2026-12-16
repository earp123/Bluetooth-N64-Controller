add_executable(emulator main.c)

target_link_libraries(emulator
    joybus
    bridge_common
    pico_stdlib
    pico_multicore
    pico_cyw43_arch_none
    pico_btstack_cyw43
    pico_btstack_ble
)

pico_enable_stdio_usb(emulator 1)
pico_enable_stdio_uart(emulator 0)

pico_add_extra_outputs(emulator)
