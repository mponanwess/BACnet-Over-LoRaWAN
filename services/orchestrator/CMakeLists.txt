# orchestrator: builds the LoRaWAN frames from the values read by
# bacnet-client. All the logic is in the bridge library.
cmake_minimum_required(VERSION 3.25)

project(orchestrator
    DESCRIPTION "Builds the LoRaWAN frames within the airtime budget"
    LANGUAGES C)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../lib/bridge bridge)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MOSQUITTO REQUIRED IMPORTED_TARGET libmosquitto)
pkg_check_modules(CJSON REQUIRED IMPORTED_TARGET libcjson)

add_executable(orchestrator
    src/main.c
    src/config.c
    src/messages.c
    src/mqtt.c
    src/state.c)

set_target_properties(orchestrator PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

# POSIX functions of glibc: clock_gettime, sigaction
target_compile_definitions(orchestrator PRIVATE _DEFAULT_SOURCE)
target_compile_options(orchestrator PRIVATE -Wall -Wextra -Werror)

target_link_libraries(orchestrator PRIVATE
    bridge
    PkgConfig::MOSQUITTO
    PkgConfig::CJSON)
