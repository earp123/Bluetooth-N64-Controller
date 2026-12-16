# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.2.0)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.2.0)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
cmake_minimum_required(VERSION 3.15)

set(PICO_BOARD pico_w CACHE STRING "Board type")

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

include(pico_sdk_import.cmake)

if (PICO_SDK_VERSION_STRING VERSION_LESS "2.0.0")
    message(FATAL_ERROR "Raspberry Pi Pico SDK 2.0.0 or later required (found ${PICO_SDK_VERSION_STRING})")
endif()

project(n64_ble_bridge C CXX ASM)

pico_sdk_init()

add_compile_options(-Wall -Wextra -Wno-unused-parameter)

# shared Joybus PIO engine
add_subdirectory(lib/joybus)

# BTstack configuration shared by both applications
add_library(bridge_common INTERFACE)
target_include_directories(bridge_common INTERFACE ${CMAKE_CURRENT_LIST_DIR}/common)
target_link_libraries(bridge_common INTERFACE joybus_proto)

# the two firmware images
add_subdirectory(capture)
add_subdirectory(emulator)
