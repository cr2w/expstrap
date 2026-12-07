cmake_minimum_required(VERSION 3.24)

add_executable(ExpstrapShellTests ShellTests.cpp)
target_link_libraries(ExpstrapShellTests PRIVATE Expstrap::Runtime)

if (MSVC)
    target_compile_options(ExpstrapShellTests PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(ExpstrapShellTests PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME Expstrap.Shell.Tests COMMAND ExpstrapShellTests)
