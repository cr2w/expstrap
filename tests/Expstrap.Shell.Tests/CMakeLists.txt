cmake_minimum_required(VERSION 3.24)

add_executable(ExpstrapShellTests ShellTests.cpp)
target_link_libraries(ExpstrapShellTests PRIVATE Expstrap::Runtime)

if (MSVC)
    target_compile_options(ExpstrapShellTests PRIVATE /W3 /utf-8 /EHsc)
else()
    target_compile_options(ExpstrapShellTests PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME Expstrap.Shell.Tests COMMAND ExpstrapShellTests)
