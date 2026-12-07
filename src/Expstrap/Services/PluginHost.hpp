#pragma once
/// @file PluginHost.hpp
/// @brief Discovers and loads plugins from `expstrap/data/plugins/<name>/plugin.json` + `<assembly>.dll`,
///        providing try/catch fault isolation and strict timeouts for context menu contributions.

#include "expstrap_plugin.h"
#include "PortableEnvironment.hpp"
#include "../Shell/ShellContextMenu.hpp"
#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/PreviewDetector.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::services {

struct LoadedPlugin {
    std::string id;
    std::string name;
    std::string version;
    std::string dll_path;
    void* module_handle = nullptr;
    const ExpstrapPluginDescriptor* descriptor = nullptr;
    bool healthy = true;
};

class PluginHost {
public:
    using NavigateCallback = std::function<void(std::string_view)>;
    using ClipboardCallback = std::function<void(std::string_view)>;

    explicit PluginHost(PortableEnvironment& env);
    ~PluginHost();

    void set_callbacks(NavigateCallback on_nav, ClipboardCallback on_clip);

    /// @summary Scan `expstrap/data/plugins/` and initialize enabled plugins.
    void load_all();

    /// @summary Register an in-memory descriptor directly (used by unit tests & built-in bridges).
    bool register_descriptor(const ExpstrapPluginDescriptor* desc);

    /// @summary Tear down and unload all plugins cleanly.
    void unload_all();

    const std::vector<LoadedPlugin>& plugins() const noexcept { return plugins_; }

    /// @summary Query context menu items across all healthy plugins with a per-plugin timeout (`timeout_ms`, default 15 ms).
    std::vector<shell::UnifiedMenuItem> query_menu_items(
        const core::MenuTargetContext& ctx,
        int timeout_ms = 15);

    bool invoke_menu_item(
        std::string_view plugin_id,
        std::string_view item_id,
        const core::MenuTargetContext& ctx);

    std::vector<core::ColumnState> query_custom_columns() const;

    std::string compute_column_cell(
        std::string_view column_id,
        std::string_view item_path,
        bool is_directory) const;

    bool try_render_preview(
        std::string_view item_path,
        std::string_view ext_lower,
        core::PreviewData& out_preview) const;

    std::vector<core::CommandItem> query_commands() const;
    bool invoke_command(std::string_view full_command_id, const core::MenuTargetContext& ctx);

private:
    PortableEnvironment& env_;
    ExpstrapHostApi host_api_{};
    NavigateCallback on_navigate_;
    ClipboardCallback on_clipboard_;
    std::vector<LoadedPlugin> plugins_;

    static void host_log(void* handle, ExpstrapLogLevel level, const char* plugin_id, const char* msg);
    static int32_t host_register_theme(void* handle, const char* plugin_id, const char* theme_json);
    static int32_t host_navigate(void* handle, const char* utf8_path);
    static int32_t host_set_clipboard(void* handle, const char* utf8_text);
};

} // namespace expstrap::services
