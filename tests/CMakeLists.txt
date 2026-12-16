# Host-side unit tests (no Pico SDK): pure-C protocol code from lib/joybus.
#   cmake -S tests -B build-tests && cmake --build build-tests && ctest --test-dir build-tests
cmake_minimum_required(VERSION 3.15)
project(n64_bridge_tests C)
set(CMAKE_C_STANDARD 11)
enable_testing()
add_compile_options(-Wall -Wextra -Werror)

add_subdirectory(joybus)
if (EXISTS ${CMAKE_CURRENT_LIST_DIR}/capture/CMakeLists.txt)
    add_subdirectory(capture)
endif()
if (EXISTS ${CMAKE_CURRENT_LIST_DIR}/emulator/CMakeLists.txt)
    add_subdirectory(emulator)
endif()
