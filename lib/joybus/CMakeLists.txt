# Pure-C protocol code (also built on the host for unit tests, see tests/).
add_library(joybus_proto STATIC joybus_crc.c joybus_n64.c)
target_include_directories(joybus_proto PUBLIC ${CMAKE_CURRENT_LIST_DIR})
# runs in the bus loop: keep it in RAM on the target
target_compile_definitions(joybus_proto PUBLIC
    "JOYBUS_RAMFUNC=__attribute__((noinline,section(\".time_critical.joybus\")))")
target_link_libraries(joybus_proto PUBLIC pico_platform)

# PIO engine
add_library(joybus STATIC joybus.c)
pico_generate_pio_header(joybus ${CMAKE_CURRENT_LIST_DIR}/joybus.pio)
target_include_directories(joybus PUBLIC ${CMAKE_CURRENT_LIST_DIR})
target_link_libraries(joybus PUBLIC
    joybus_proto
    pico_stdlib
    hardware_pio
    hardware_clocks
)
