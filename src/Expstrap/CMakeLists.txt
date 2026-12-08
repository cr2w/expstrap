cmake_minimum_required(VERSION 3.24)

add_library(ExpstrapRuntime STATIC
    Shell/ShellEnumerator.cpp
    Shell/ShellFileOperations.cpp
    Shell/ShellContextMenu.cpp
    Shell/MediaPlayback.cpp
    Shell/ThumbnailCache.cpp
    Shell/FilePickerInterceptor.cpp
    Shell/FileDialogInjection.cpp
    Services/PortableEnvironment.cpp
    Services/PluginHost.cpp
    ViewModels/ExplorerState.cpp
    Views/MainWindow.cpp
    Views/FilePickerWindow.cpp
)
add_library(Expstrap::Runtime ALIAS ExpstrapRuntime)

target_compile_definitions(ExpstrapRuntime PUBLIC EXPSTRAP_VERSION="${PROJECT_VERSION}")

target_include_directories(ExpstrapRuntime
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(ExpstrapRuntime
    PUBLIC
        Expstrap::Core
        Expstrap::PluginAbstractions
)

if (WIN32)
    target_compile_definitions(ExpstrapRuntime PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(ExpstrapRuntime
        PUBLIC
            user32
            gdi32
            shell32
            ole32
            oleaut32
            uuid
            shlwapi
            comctl32
            uiautomationcore
            d2d1
            winmm
            dwrite
            windowscodecs
            dwmapi
            uxtheme
            bcrypt
            advapi32
            psapi
            winhttp
    )
elseif (UNIX AND NOT APPLE)
    target_link_libraries(ExpstrapRuntime PUBLIC dl pthread)
endif()

if (MSVC)
    target_compile_definitions(ExpstrapRuntime PUBLIC _CRT_SECURE_NO_WARNINGS)
    target_compile_options(ExpstrapRuntime PRIVATE /W3 /utf-8 /EHsc)
else()
    target_compile_options(ExpstrapRuntime PRIVATE -Wall -Wextra -Werror -Wno-unused-parameter)
endif()

# EXPERIMENTAL (Method 2): expstrap-fdt.dll — loaded at runtime by expstrap.exe (never linked);
# installed into GUI processes by the OS via SetWindowsHookExW(WH_GETMESSAGE, global).
if (WIN32)
    add_library(expstrap-fdt SHARED Fdt/fdt_main.cpp Assets/expstrap-fdt.rc)
    set_target_properties(expstrap-fdt PROPERTIES
        OUTPUT_NAME "expstrap-fdt"
        PREFIX ""
    )
    target_compile_definitions(expstrap-fdt PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    if (MSVC)
        target_compile_definitions(expstrap-fdt PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_compile_options(expstrap-fdt PRIVATE /W3 /utf-8 /EHa)
    endif()
    target_link_libraries(expstrap-fdt PRIVATE comdlg32 shell32 ole32 uuid shlwapi psapi advapi32)
endif()

# Main executable: expstrap (.exe on Windows)
set(EXPSTRAP_EXE_SOURCES Program.cpp)
if (WIN32)
    list(APPEND EXPSTRAP_EXE_SOURCES Assets/expstrap.rc)
endif()

if (WIN32)
    add_executable(expstrap WIN32 ${EXPSTRAP_EXE_SOURCES})
else()
    add_executable(expstrap ${EXPSTRAP_EXE_SOURCES})
endif()

set_target_properties(expstrap PROPERTIES OUTPUT_NAME "expstrap")
target_link_libraries(expstrap PRIVATE Expstrap::Runtime)

if (WIN32 AND NOT MSVC)
    target_link_options(expstrap PRIVATE -municode -Wl,--subsystem,windows)
endif()
