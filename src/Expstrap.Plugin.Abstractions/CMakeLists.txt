cmake_minimum_required(VERSION 3.24)

add_library(ExpstrapPluginAbstractions INTERFACE)
add_library(Expstrap::PluginAbstractions ALIAS ExpstrapPluginAbstractions)

target_include_directories(ExpstrapPluginAbstractions
    INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(ExpstrapPluginAbstractions INTERFACE cxx_std_20)
