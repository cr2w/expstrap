#pragma once
/// @file ContextMenuSchema.hpp
/// @brief Custom user context menu configuration (`expstrap/data/contextmenu.json`),
///        placeholder expansion, glob/target matching, and seeded default entries.

#include "Expstrap/Core/Json.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core {

enum class MenuSelectionKind {
    Background,
    SingleFile,
    SingleFolder,
    MultiSelection
};

struct MenuTargetContext {
    MenuSelectionKind kind = MenuSelectionKind::Background;
    std::string current_dir;
    std::vector<std::string> selected_paths;
    bool selected_all_files = false;
    bool selected_all_folders = false;
};

struct CustomMenuItem {
    std::string id;
    std::string label;
    std::string icon;
    std::string command;
    std::string args;
    std::string working_dir;
    std::string match = "*";          // "file", "folder", "background", "any", or globs ("*.ps1;*.cs")
    std::string detect_path;          // Optional binary path/command to auto-hide when not installed
    bool run_as_admin = false;
    bool trusted      = false;        // §5: arbitrary commands in contextmenu.json require explicit per-item trust (off by default; builtin:* is always safe)
    bool enabled      = true;
    bool separator_after = false;
    std::vector<CustomMenuItem> items; // Arbitrarily deep nested submenus (§2.6)

    bool is_builtin_or_submenu() const noexcept;
    bool matches(const MenuTargetContext& ctx, std::function<bool(std::string_view)> binary_exists = nullptr) const;
};

struct ExpandedCommand {
    std::string executable;
    std::string arguments;
    std::string working_directory;
    bool run_as_admin = false;
    bool trusted      = false;
    bool is_builtin_action = false; // e.g., builtin:copy_sha256, builtin:copy_path, builtin:edit_menu
};

class ContextMenuConfig {
public:
    int schema_version = 1;
    std::vector<CustomMenuItem> items;

    static bool from_json(const JsonValue& root, ContextMenuConfig& out, std::string* error_out = nullptr);
    static bool from_json_string(std::string_view json_text, ContextMenuConfig& out, std::string* error_out = nullptr);
    /// Tolerant loader: parses every valid item, skips invalid ones (reports count/error via out-params).
    static bool from_json_lenient(const JsonValue& root, ContextMenuConfig& out, std::string* error_out = nullptr, size_t* skipped_out = nullptr);
    static bool from_json_string_lenient(std::string_view json_text, ContextMenuConfig& out, std::string* error_out = nullptr, size_t* skipped_out = nullptr);
    JsonValue to_json() const;
    std::string to_json_string(int indent = 2) const;

    /// @summary Expand `{path}`, `{paths}`, `{dir}`, `{name}`, `{ext}`, `{selectionCount}` / `{selection_count}`.
    static std::string expand_placeholders(std::string_view tmpl, const MenuTargetContext& ctx);

    /// @summary Resolve a `CustomMenuItem` into concrete executable + args + workingDir for `ctx`.
    static ExpandedCommand prepare_invocation(const CustomMenuItem& item, const MenuTargetContext& ctx);

    /// @summary Seeded default custom items shipped in `expstrap/data/contextmenu.json`.
    static ContextMenuConfig seeded_defaults();
};

} // namespace expstrap::core
