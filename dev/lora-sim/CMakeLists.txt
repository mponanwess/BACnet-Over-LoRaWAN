# lora-sim: plays lora-modem over MQTT, for development without a radio.
# It reuses the time on air of the bridge library.
cmake_minimum_required(VERSION 3.25)

project(lora_sim
    DESCRIPTION "Plays lora-modem over MQTT, without a radio"
    LANGUAGES C)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../lib/bridge bridge)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MOSQUITTO REQUIRED IMPORTED_TARGET libmosquitto)
pkg_check_modules(CJSON REQUIRED IMPORTED_TARGET libcjson)

add_executable(lora-sim src/main.c)

set_target_properties(lora-sim PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

# POSIX functions of glibc: clock_gettime, sigaction
target_compile_definitions(lora-sim PRIVATE _DEFAULT_SOURCE)
target_compile_options(lora-sim PRIVATE -Wall -Wextra -Werror)

target_link_libraries(lora-sim PRIVATE
    bridge
    PkgConfig::MOSQUITTO
    PkgConfig::CJSON)
