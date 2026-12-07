cmake_minimum_required(VERSION 3.24)

add_library(plugin_sample_preview SHARED sample_preview_plugin.cpp)
set_target_properties(plugin_sample_preview PROPERTIES PREFIX "" OUTPUT_NAME "sample-preview")
target_link_libraries(plugin_sample_preview PRIVATE Expstrap::PluginAbstractions)
