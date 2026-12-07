cmake_minimum_required(VERSION 3.24)

add_library(plugin_template SHARED template_plugin.cpp)
set_target_properties(plugin_template PROPERTIES PREFIX "" OUTPUT_NAME "template")
target_link_libraries(plugin_template PRIVATE Expstrap::PluginAbstractions)
if (MSVC)
    target_compile_options(plugin_template PRIVATE /W3 /utf-8 /EHsc)
endif()
