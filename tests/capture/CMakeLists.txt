# Host-side unit tests for the capture firmware's hardware-independent modules.
# Included from tests/CMakeLists.txt; standalone also works:
#   cmake -S tests/capture -B build-tests && cmake --build build-tests && ctest --test-dir build-tests
cmake_minimum_required(VERSION 3.15)
project(capture_tests C)
set(CMAKE_C_STANDARD 11)
enable_testing()

set(ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)
add_compile_options(-Wall -Wextra -Werror -fsanitize=address,undefined -g)
add_link_options(-fsanitize=address,undefined)

add_library(capture_core STATIC
    ${ROOT}/capture/n64_pak.c
    ${ROOT}/capture/controller.c
    ${ROOT}/capture/battery.c
    ${ROOT}/capture/power.c
    ${ROOT}/capture/combo.c
    ${ROOT}/lib/joybus/joybus_crc.c
    ${ROOT}/lib/joybus/joybus_n64.c
)
target_include_directories(capture_core PUBLIC ${ROOT}/capture ${ROOT}/common ${ROOT}/lib/joybus ${CMAKE_CURRENT_LIST_DIR})

foreach(t test_pak test_controller test_battery test_power test_combo)
    add_executable(${t} ${t}.c)
    target_link_libraries(${t} capture_core)
    add_test(NAME ${t} COMMAND ${t})
endforeach()
