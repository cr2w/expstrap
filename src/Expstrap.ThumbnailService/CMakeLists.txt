cmake_minimum_required(VERSION 3.24)

add_executable(expstrap_thumbsvc ThumbnailServiceMain.cpp)
set_target_properties(expstrap_thumbsvc PROPERTIES OUTPUT_NAME "expstrap-thumbsvc")

target_link_libraries(expstrap_thumbsvc PRIVATE Expstrap::Core)

if (WIN32)
    target_link_libraries(expstrap_thumbsvc PRIVATE
        ole32
        oleaut32
        uuid
        shell32
        shlwapi
        gdi32
        user32
        windowscodecs
    )
endif()

if (MSVC)
    target_compile_definitions(expstrap_thumbsvc PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(expstrap_thumbsvc PRIVATE /W3 /utf-8 /EHsc)
else()
    target_compile_options(expstrap_thumbsvc PRIVATE -Wall -Wextra -Werror -Wno-unused-parameter)
endif()
