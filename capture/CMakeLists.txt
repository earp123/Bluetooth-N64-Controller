# Board: boards/<CAPTURE_BOARD>.h. Defaults to the PICO_BOARD name (pico_w, pico2_w).
set(CAPTURE_BOARD ${PICO_BOARD} CACHE STRING "Capture board header in capture/boards/")
if (NOT EXISTS ${CMAKE_CURRENT_LIST_DIR}/boards/${CAPTURE_BOARD}.h)
    message(FATAL_ERROR "capture: no boards/${CAPTURE_BOARD}.h")
endif()

add_executable(capture
    main.c
    link.c
    hal.c
    bus.c
    ctrl_task.c
    # hardware-independent, unit-tested on the host (tests/capture)
    controller.c
    n64_pak.c
    battery.c
    power.c
    combo.c
)

target_compile_definitions(capture PRIVATE
    CAPTURE_BOARD_HEADER="boards/${CAPTURE_BOARD}.h"
)
target_include_directories(capture PRIVATE ${CMAKE_CURRENT_LIST_DIR})

pico_btstack_make_gatt_header(capture PRIVATE ${CMAKE_CURRENT_LIST_DIR}/bridge.gatt)

target_link_libraries(capture
    joybus
    bridge_common
    pico_stdlib
    pico_multicore
    pico_flash
    hardware_adc
    hardware_watchdog
    pico_cyw43_arch_none
    pico_btstack_cyw43
    pico_btstack_ble
)

pico_enable_stdio_usb(capture 1)
pico_enable_stdio_uart(capture 0)

pico_add_extra_outputs(capture)
