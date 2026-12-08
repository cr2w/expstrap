cmake_minimum_required(VERSION 3.24)

project(expstrap
    VERSION 0.0.5.5
    DESCRIPTION "Fast, lightweight, portable Windows Explorer replacement"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/plugins")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

option(EXPSTRAP_BUILD_TESTS   "Build unit and shell integration tests" ON)
option(EXPSTRAP_BUILD_SAMPLES "Build sample plugins (template, sample-columns, sample-preview)" ON)

add_subdirectory(src/Expstrap.Plugin.Abstractions)
add_subdirectory(src/Expstrap.Core)
add_subdirectory(src/Expstrap.ThumbnailService)
add_subdirectory(src/Expstrap)

if (EXPSTRAP_BUILD_SAMPLES)
    add_subdirectory(samples/plugins/template)
    add_subdirectory(samples/plugins/sample-columns)
    add_subdirectory(samples/plugins/sample-preview)
endif()

if (EXPSTRAP_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests/Expstrap.Core.Tests)
    add_subdirectory(tests/Expstrap.Shell.Tests)
endif()
