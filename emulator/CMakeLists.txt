# Board: boards/<EMULATOR_BOARD>.h. Defaults to the PICO_BOARD name (pico_w, pico2_w).
set(EMULATOR_BOARD ${PICO_BOARD} CACHE STRING "Emulator board header in emulator/boards/")
if (NOT EXISTS ${CMAKE_CURRENT_LIST_DIR}/boards/${EMULATOR_BOARD}.h)
    message(FATAL_ERROR "emulator: no boards/${EMULATOR_BOARD}.h")
endif()

add_executable(emulator
    main.c
    link.c
    # hardware-independent, unit-tested on the host (tests/emulator)
    report.c
)

target_compile_definitions(emulator PRIVATE
    EMULATOR_BOARD_HEADER="boards/${EMULATOR_BOARD}.h"
)
target_include_directories(emulator PRIVATE ${CMAKE_CURRENT_LIST_DIR})

target_link_libraries(emulator
    joybus
    bridge_common
    pico_stdlib
    pico_multicore
    hardware_watchdog
    pico_cyw43_arch_none
    pico_btstack_cyw43
    pico_btstack_ble
)

pico_enable_stdio_usb(emulator 1)
pico_enable_stdio_uart(emulator 0)

pico_add_extra_outputs(emulator)
