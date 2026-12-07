cmake_minimum_required(VERSION 3.16)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(oi_wslay LANGUAGES C)
endif()

include(CheckIncludeFile)
include(TestBigEndian)
check_include_file("arpa/inet.h" HAVE_ARPA_INET_H)
check_include_file("netinet/in.h" HAVE_NETINET_IN_H)
check_include_file("winsock2.h" HAVE_WINSOCK2_H)
test_big_endian(WORDS_BIGENDIAN)
set(PACKAGE_VERSION "1.1.1")
configure_file(lib/config.h.in ${CMAKE_CURRENT_BINARY_DIR}/config.h @ONLY)
configure_file(lib/includes/wslay/wslayver.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/includes/wslay/wslayver.h @ONLY)

add_library(oi_wslay STATIC
    lib/wslay_event.c
    lib/wslay_frame.c
    lib/wslay_net.c
    lib/wslay_queue.c
    lib/wslay_stack.c)
set_target_properties(oi_wslay PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED ON)
target_compile_definitions(oi_wslay PRIVATE HAVE_CONFIG_H)
target_include_directories(oi_wslay PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/includes
    ${CMAKE_CURRENT_BINARY_DIR}/includes
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
if(WIN32)
    target_link_libraries(oi_wslay PUBLIC ws2_32)
endif()
