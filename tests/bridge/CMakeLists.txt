# One executable per test file, each run by ctest.
set(BRIDGE_TESTS airtime frame queue priority budget persistence gather)

foreach(name IN LISTS BRIDGE_TESTS)
    add_executable(test_${name} test_${name}.c)
    target_link_libraries(test_${name} PRIVATE bridge unity)
    target_compile_options(test_${name} PRIVATE -Wall -Wextra -Werror)
    add_test(NAME ${name} COMMAND test_${name})
endforeach()
