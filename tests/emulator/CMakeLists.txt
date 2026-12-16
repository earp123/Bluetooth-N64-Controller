# Host-side unit tests for the emulator firmware's hardware-independent code.
set(ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)
add_executable(test_report test_report.c ${ROOT}/emulator/report.c)
target_include_directories(test_report PRIVATE ${ROOT}/emulator ${ROOT}/common ${ROOT}/lib/joybus)
target_link_libraries(test_report joybus_proto_host)
add_test(NAME emulator_report COMMAND test_report)
