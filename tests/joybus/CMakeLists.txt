set(JOYBUS_DIR ${CMAKE_CURRENT_LIST_DIR}/../../lib/joybus)
add_library(joybus_proto_host STATIC ${JOYBUS_DIR}/joybus_crc.c ${JOYBUS_DIR}/joybus_n64.c)
target_include_directories(joybus_proto_host PUBLIC ${JOYBUS_DIR})

add_executable(test_joybus_proto test_joybus_proto.c)
target_link_libraries(test_joybus_proto joybus_proto_host)
add_test(NAME joybus_proto COMMAND test_joybus_proto)
