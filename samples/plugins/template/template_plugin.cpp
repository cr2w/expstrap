/// @file template_plugin.cpp
/// @brief Minimal starter template for an expstrap v1 plugin.

#define EXPSTRAP_PLUGIN_EXPORT_BUILD
#include "expstrap_plugin.h"

namespace {

const ExpstrapHostApi* g_host = nullptr;

int32_t on_startup(const ExpstrapHostApi* host) {
    g_host = host;
    if (g_host && g_host->log) {
        g_host->log(g_host->host_handle, EXPSTRAP_LOG_INFO, "template", "Template plugin initialized");
    }
    return 0;
}

void on_shutdown() {
    g_host = nullptr;
}

size_t query_commands(ExpstrapPluginCommandDef* out_cmds, size_t max_cmds) {
    if (!out_cmds || max_cmds == 0) return 0;
    out_cmds[0].id       = "hello";
    out_cmds[0].title    = "Say Hello from Template Plugin";
    out_cmds[0].category = "Template";
    return 1;
}

int32_t invoke_command(const char* command_id, const ExpstrapSelectionContext* ctx) {
    (void)ctx;
    if (command_id && std::string_view(command_id) == "hello" && g_host && g_host->set_clipboard_text) {
        g_host->set_clipboard_text(g_host->host_handle, "Hello from expstrap template plugin!");
        return 0;
    }
    return -1;
}

const ExpstrapPluginDescriptor kDescriptor = {
    sizeof(ExpstrapPluginDescriptor),
    EXPSTRAP_PLUGIN_ABI_VERSION,
    "template",
    "Template Plugin",
    "0.0.1",
    "expstrap",
    "Minimal starter template for expstrap plugins.",
    &on_startup,
    &on_shutdown,
    nullptr, // query_context_menu
    nullptr, // invoke_context_menu
    nullptr, // query_columns
    nullptr, // compute_column_value
    nullptr, // can_preview
    nullptr, // render_preview
    &query_commands,
    &invoke_command
};

} // namespace

extern "C" EXPSTRAP_PLUGIN_API const ExpstrapPluginDescriptor* expstrap_plugin_query_v1(void) {
    return &kDescriptor;
}
