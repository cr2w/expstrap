cmake_minimum_required(VERSION 3.24)

add_library(ExpstrapCore STATIC
    src/Json.cpp
    src/PathUtils.cpp
    src/ThemeSchema.cpp
    src/ContextMenuSchema.cpp
    src/FileModel.cpp
    src/FileOperations.cpp
    src/PreviewDetector.cpp
)
add_library(Expstrap::Core ALIAS ExpstrapCore)

target_include_directories(ExpstrapCore
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(ExpstrapCore
    PUBLIC
        Expstrap::PluginAbstractions
)

target_compile_features(ExpstrapCore PUBLIC cxx_std_20)
if (MSVC)
    target_compile_definitions(ExpstrapCore PUBLIC _CRT_SECURE_NO_WARNINGS)
    target_compile_options(ExpstrapCore PRIVATE /W3 /utf-8 /EHsc)
else()
    target_compile_options(ExpstrapCore PRIVATE -Wall -Wextra -Werror -Wno-unused-parameter)
endif()
