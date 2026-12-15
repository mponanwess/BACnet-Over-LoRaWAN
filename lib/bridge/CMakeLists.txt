# Core library of the bridge: the orchestrator logic, in plain C.
# This file is self-contained so that the microcontroller firmware can reuse
# the library with a single add_subdirectory().

add_library(bridge STATIC
    src/bridge.c
    src/airtime.c
    src/history.c
    src/policy.c
    src/encode.c
    src/fragment.c)

target_include_directories(bridge PUBLIC include)

set_target_properties(bridge PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(bridge PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()
