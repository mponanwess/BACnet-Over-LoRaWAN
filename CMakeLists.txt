# Unit tests of the bridge library, with Unity.
# The services build on their own, from their own folder.
cmake_minimum_required(VERSION 3.25)

project(bacnet_over_lorawan_tests
    DESCRIPTION "Unit tests of the bridge library"
    LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Memory and undefined behavior errors stop the tests
option(BRIDGE_SANITIZE "Build with AddressSanitizer and UBSan" ON)
if(BRIDGE_SANITIZE AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(
        -fsanitize=address,undefined
        -fno-sanitize-recover=all
        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

enable_testing()
add_subdirectory(lib/bridge)
add_subdirectory(third_party/unity EXCLUDE_FROM_ALL SYSTEM)
add_subdirectory(tests/bridge)
