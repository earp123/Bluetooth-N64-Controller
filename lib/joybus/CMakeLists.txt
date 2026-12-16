add_library(joybus STATIC joybus.c)

pico_generate_pio_header(joybus ${CMAKE_CURRENT_LIST_DIR}/joybus.pio)

target_include_directories(joybus PUBLIC ${CMAKE_CURRENT_LIST_DIR})

target_link_libraries(joybus PUBLIC
    pico_stdlib
    hardware_pio
    hardware_dma
    hardware_irq
    hardware_clocks
)
