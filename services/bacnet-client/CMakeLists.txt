# bacnet-client: reads a BACnet controller and publishes its values on MQTT.
# This project builds the service on its own, with bacnet-stack from third_party.
cmake_minimum_required(VERSION 3.25)

project(bacnet_client
    DESCRIPTION "Reads a BACnet controller and publishes its values on MQTT"
    LANGUAGES C)

# bacnet-stack: library only, BACnet/IP only.
# Routing must be off: with a single datalink, bacnet-stack 1.8.0 calls an
# undeclared function when routing is on, which gcc 14 treats as an error.
set(BACNET_STACK_BUILD_APPS OFF CACHE BOOL "" FORCE)
set(BACDL_BIP6 OFF CACHE BOOL "" FORCE)
set(BACDL_ZIGBEE OFF CACHE BOOL "" FORCE)
set(BAC_ROUTING OFF CACHE BOOL "" FORCE)
# SYSTEM: warnings inside bacnet-stack headers do not break our build
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../third_party/bacnet-stack
    bacnet-stack EXCLUDE_FROM_ALL SYSTEM)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MOSQUITTO REQUIRED IMPORTED_TARGET libmosquitto)
pkg_check_modules(CJSON REQUIRED IMPORTED_TARGET libcjson)

add_executable(bacnet-client
    src/main.c
    src/config.c
    src/bacnet.c
    src/objects.c
    src/mqtt.c)

set_target_properties(bacnet-client PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

# POSIX and BSD functions of glibc: clock_gettime, sigaction, inet_pton
target_compile_definitions(bacnet-client PRIVATE _DEFAULT_SOURCE)
target_compile_options(bacnet-client PRIVATE -Wall -Wextra -Werror)

target_link_libraries(bacnet-client PRIVATE
    bacnet-stack
    PkgConfig::MOSQUITTO
    PkgConfig::CJSON)
