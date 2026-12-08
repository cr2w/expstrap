cmake_minimum_required(VERSION 3.24)

add_library(ExpstrapCore STATIC
    src/Json.cpp
    src/UnicodeText.cpp
    src/PathUtils.cpp
    src/ThemeSchema.cpp
    src/ContextMenuSchema.cpp
    src/FileModel.cpp
    src/FileOperations.cpp
    src/PreviewDetector.cpp
    src/SettingsCatalog.cpp
    src/SidebarSchema.cpp
    src/SearchIndex.cpp
    src/Crash/CrashGuard.cpp
    src/Rename/MultiRename.cpp
    src/Archive/ArchiveVfs.cpp
    src/Remote/RemoteVfs.cpp
    src/Integration/ExplorerReplacement.cpp
)

add_library(Expstrap::Core ALIAS ExpstrapCore)

target_include_directories(ExpstrapCore PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(ExpstrapCore PUBLIC Expstrap::PluginAbstractions)

if (WIN32)
    target_link_libraries(ExpstrapCore PUBLIC shlwapi advapi32 shell32 ole32 psapi version)
endif()

if (MSVC)
    target_compile_definitions(ExpstrapCore PUBLIC _CRT_SECURE_NO_WARNINGS)
    target_compile_options(ExpstrapCore PRIVATE /W3 /utf-8 /EHsc)
else()
    target_compile_options(ExpstrapCore PRIVATE -Wall -Wextra -Werror -Wno-unused-parameter)
endif()
