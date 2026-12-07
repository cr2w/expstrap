cmake_minimum_required(VERSION 3.24)

add_library(plugin_sample_columns SHARED sample_columns_plugin.cpp)
set_target_properties(plugin_sample_columns PROPERTIES PREFIX "" OUTPUT_NAME "sample-columns")
target_link_libraries(plugin_sample_columns PRIVATE Expstrap::PluginAbstractions)
if (MSVC)
    target_compile_options(plugin_sample_columns PRIVATE /W3 /utf-8 /EHsc)
endif()
