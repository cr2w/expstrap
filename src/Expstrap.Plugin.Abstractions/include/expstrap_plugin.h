#pragma once
/// @file expstrap_plugin.h
/// @brief Stable C ABI and C++ abstractions for expstrap plugins (v0.0.1-alpha).
///
/// Plugins live in `expstrap/data/plugins/<name>/plugin.json` alongside a native
/// Windows DLL (`<name>.dll`). Each plugin exports `expstrap_plugin_query_v1`
/// and runs in-process with SEH/C++ exception isolation and strict menu timeouts.

#include <stdint.h>
#include <stddef.h>

#if defined(_WIN32)
  #if defined(EXPSTRAP_PLUGIN_EXPORT_BUILD)
    #define EXPSTRAP_PLUGIN_API __declspec(dllexport)
  #else
    #define EXPSTRAP_PLUGIN_API __declspec(dllimport)
  #endif
#else
  #define EXPSTRAP_PLUGIN_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/// @summary Current ABI version constant for expstrap plugin host v1.
#define EXPSTRAP_PLUGIN_ABI_VERSION 1u

/// @summary Target context flags passed to plugin menu hooks.
typedef enum ExpstrapMenuTargetFlags {
    EXPSTRAP_TARGET_NONE       = 0,
    EXPSTRAP_TARGET_FILE       = 1 << 0,
    EXPSTRAP_TARGET_FOLDER     = 1 << 1,
    EXPSTRAP_TARGET_BACKGROUND = 1 << 2,
    EXPSTRAP_TARGET_MULTI      = 1 << 3
} ExpstrapMenuTargetFlags;

/// @summary Preview output format returned by a custom preview handler.
typedef enum ExpstrapPreviewKind {
    EXPSTRAP_PREVIEW_NONE      = 0,
    EXPSTRAP_PREVIEW_PLAIN     = 1,
    EXPSTRAP_PREVIEW_MARKDOWN  = 2,
    EXPSTRAP_PREVIEW_KEY_VALUE = 3
} ExpstrapPreviewKind;

/// @summary Host logging level exposed to plugins.
typedef enum ExpstrapLogLevel {
    EXPSTRAP_LOG_TRACE = 0,
    EXPSTRAP_LOG_INFO  = 1,
    EXPSTRAP_LOG_WARN  = 2,
    EXPSTRAP_LOG_ERROR = 3
} ExpstrapLogLevel;

/// @summary Selection snapshot passed into plugin context menu and command callbacks.
typedef struct ExpstrapSelectionContext {
    /// @summary Active directory UTF-8 path (never null, null-terminated).
    const char* current_directory;
    /// @summary Array of UTF-8 selected item full paths.
    const char* const* selected_paths;
    /// @summary Number of entries in `selected_paths`.
    size_t selected_count;
    /// @summary Bitmask of `ExpstrapMenuTargetFlags`.
    uint32_t target_flags;
} ExpstrapSelectionContext;

/// @summary Context menu item descriptor contributed by a plugin.
typedef struct ExpstrapPluginMenuItem {
    /// @summary Unique plugin-scoped identifier (e.g., "sample.copy_lines").
    const char* id;
    /// @summary User-visible label in normal UI casing.
    const char* label;
    /// @summary Optional glyph/icon hint (UTF-8 icon name or emoji/symbol).
    const char* icon;
    /// @summary Optional shortcut hint text (e.g., "Ctrl+Shift+L").
    const char* shortcut_hint;
} ExpstrapPluginMenuItem;

/// @summary Column metadata contributed by a custom column provider plugin.
typedef struct ExpstrapPluginColumnDef {
    /// @summary Unique column ID (e.g., "sample.line_count").
    const char* id;
    /// @summary Column header title (e.g., "Lines").
    const char* title;
    /// @summary Default pixel width at 96 DPI.
    int32_t default_width;
    /// @summary Right-align numeric values when non-zero.
    int32_t right_aligned;
} ExpstrapPluginColumnDef;

/// @summary Command contributed to the toolbar and Ctrl+K command palette.
typedef struct ExpstrapPluginCommandDef {
    /// @summary Unique command ID (e.g., "sample.count_workspace_lines").
    const char* id;
    /// @summary Display title in the command palette.
    const char* title;
    /// @summary Category prefix (e.g., "Plugin").
    const char* category;
} ExpstrapPluginCommandDef;

/// @summary Host callback table provided to plugins during startup.
typedef struct ExpstrapHostApi {
    /// @summary Struct size for forward compatibility.
    uint32_t struct_size;
    /// @summary Host ABI version (`EXPSTRAP_PLUGIN_ABI_VERSION`).
    uint32_t abi_version;
    /// @summary Opaque host state pointer passed back into host functions.
    void* host_handle;

    /// @summary Write a structured log message to `expstrap/data/logs/expstrap.log`.
    void (*log)(void* host_handle, ExpstrapLogLevel level, const char* plugin_id, const char* message);

    /// @summary Register a JSON theme string contributed by a plugin.
    int32_t (*register_theme_json)(void* host_handle, const char* plugin_id, const char* theme_json_utf8);

    /// @summary Request navigation in the active explorer pane to `utf8_path`.
    int32_t (*navigate_to)(void* host_handle, const char* utf8_path);

    /// @summary Copy UTF-8 text to the system clipboard.
    int32_t (*set_clipboard_text)(void* host_handle, const char* utf8_text);
} ExpstrapHostApi;

/// @summary Plugin descriptor and hook vtable returned by `expstrap_plugin_query_v1`.
typedef struct ExpstrapPluginDescriptor {
    /// @summary Struct size (`sizeof(ExpstrapPluginDescriptor)`).
    uint32_t struct_size;
    /// @summary Must equal `EXPSTRAP_PLUGIN_ABI_VERSION`.
    uint32_t abi_version;
    /// @summary Unique plugin ID matching `plugin.json` (e.g., "sample-columns").
    const char* id;
    /// @summary Display name of the plugin.
    const char* name;
    /// @summary Semantic version string (e.g., "0.0.1").
    const char* version;
    /// @summary Author or organization name.
    const char* author;
    /// @summary Short human-readable summary.
    const char* description;

    /// @summary Lifecycle hook invoked once when the plugin is loaded. Return 0 on success.
    int32_t (*on_startup)(const ExpstrapHostApi* host);

    /// @summary Lifecycle hook invoked before unloading or app shutdown.
    void (*on_shutdown)(void);

    /// @summary Populate up to `max_items` context menu items for `ctx`. Returns count written.
    size_t (*query_context_menu)(
        const ExpstrapSelectionContext* ctx,
        ExpstrapPluginMenuItem* out_items,
        size_t max_items);

    /// @summary Invoke a plugin context menu item selected by the user. Return 0 on success.
    int32_t (*invoke_context_menu)(
        const char* menu_item_id,
        const ExpstrapSelectionContext* ctx);

    /// @summary Populate up to `max_cols` custom column definitions. Returns count written.
    size_t (*query_columns)(
        ExpstrapPluginColumnDef* out_cols,
        size_t max_cols);

    /// @summary Compute cell text for `column_id` and `item_path_utf8` into `out_buf`. Returns 0 on success.
    int32_t (*compute_column_value)(
        const char* column_id,
        const char* item_path_utf8,
        int32_t is_directory,
        char* out_buf,
        size_t out_buf_cap);

    /// @summary Return non-zero if this plugin handles previewing `item_path_utf8` (extension `ext_utf8`).
    int32_t (*can_preview)(
        const char* item_path_utf8,
        const char* ext_utf8);

    /// @summary Generate a UTF-8 preview payload into `out_buf` and set `*out_kind`. Returns 0 on success.
    int32_t (*render_preview)(
        const char* item_path_utf8,
        ExpstrapPreviewKind* out_kind,
        char* out_title_buf,
        size_t out_title_cap,
        char* out_buf,
        size_t out_buf_cap);

    /// @summary Populate up to `max_cmds` command palette commands. Returns count written.
    size_t (*query_commands)(
        ExpstrapPluginCommandDef* out_cmds,
        size_t max_cmds);

    /// @summary Execute a command palette command registered by this plugin. Return 0 on success.
    int32_t (*invoke_command)(
        const char* command_id,
        const ExpstrapSelectionContext* ctx);
} ExpstrapPluginDescriptor;

/// @summary Entry point symbol every expstrap v1 plugin DLL must export.
typedef const ExpstrapPluginDescriptor* (*ExpstrapPluginQueryFn)(void);

#ifdef __cplusplus
} // extern "C"

#include <cstring>
#include <string_view>

namespace expstrap::plugin {

/// @summary Safely copies a UTF-8 string view into a fixed C buffer provided by the host.
/// @param src Source UTF-8 text.
/// @param dst Destination character buffer.
/// @param capacity Total capacity of `dst` including null terminator.
inline void copy_to_buffer(std::string_view src, char* dst, size_t capacity) noexcept {
    if (dst == nullptr || capacity == 0) {
        return;
    }
    const size_t n = src.size() < (capacity - 1) ? src.size() : (capacity - 1);
    if (n > 0) {
        std::memcpy(dst, src.data(), n);
    }
    dst[n] = '\0';
}

/// @summary Base C++ interface for strongly-typed in-process or native plugins.
class IExpstrapPlugin {
public:
    virtual ~IExpstrapPlugin() = default;

    /// @summary Unique identifier matching `plugin.json`.
    virtual std::string_view id() const noexcept = 0;

    /// @summary Human-readable plugin name.
    virtual std::string_view name() const noexcept = 0;

    /// @summary Semantic version of the plugin.
    virtual std::string_view version() const noexcept = 0;

    /// @summary Called when expstrap initializes the plugin.
    virtual bool on_startup(const ExpstrapHostApi* host) noexcept {
        (void)host;
        return true;
    }

    /// @summary Called when expstrap shuts down or unloads the plugin.
    virtual void on_shutdown() noexcept {}
};

} // namespace expstrap::plugin
#endif
