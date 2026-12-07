cmake_minimum_required(VERSION 3.24)

add_executable(ExpstrapCoreTests CoreTests.cpp)
target_link_libraries(ExpstrapCoreTests PRIVATE Expstrap::Core)

if (MSVC)
    target_compile_options(ExpstrapCoreTests PRIVATE /W3 /utf-8 /EHsc)
else()
    target_compile_options(ExpstrapCoreTests PRIVATE -Wall -Wextra -Werror)
endif()

add_test(NAME Expstrap.Core.Tests COMMAND ExpstrapCoreTests)
