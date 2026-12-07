#pragma once
/// @file SettingsCatalog.hpp
/// @brief Schema-versioned Settings catalog (≥ 72 searchable, per-setting-resettable options across all 12 sections §2.2;
///        currently 90 descriptors across the 12 sections),
///        customizable Toolbar schema (§3.4), customizable Keybindings with conflict detection (§2.7),
///        and Per-Folder View Templates with automatic Images / Code / Music heuristic detection (§3.5).

#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/Json.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace expstrap::core {

struct AppSettings; // defined in FileOperations.hpp

enum class SettingControlKind {
    Toggle = 0,
    Choice = 1,
    Number = 2,
    Text   = 3,
    Action = 4
};

struct SettingDescriptor {
    std::string id;
    std::string section; // General, Appearance, Behavior, File operations, Context menu, Preview, Search, Performance, Plugins, Integration, Advanced, About
    std::string label;
    std::string description;
    SettingControlKind kind = SettingControlKind::Toggle;
    std::vector<std::string> choices;
};

struct ToolbarButtonSpec {
    std::string id;
    std::string label;
    std::string icon;
    std::string command_id;
    std::string shortcut;
    bool        visible = true;
    bool        separator_after = false;

    static std::vector<ToolbarButtonSpec> default_toolbar();
    JsonValue to_json() const;
    static ToolbarButtonSpec from_json(const JsonValue& j);
};

struct KeybindingSpec {
    std::string command_id;
    std::string label;
    std::string chord;        // e.g. "Ctrl+Shift+R"
    std::string default_chord;

    static std::vector<KeybindingSpec> default_keybindings();
    static std::vector<std::pair<std::string, std::string>> find_conflicts(const std::vector<KeybindingSpec>& bindings);
};

struct FolderViewTemplate {
    std::string folder_key; // Normalized folder path, or "__images__", "__code__", "__music__", "__default__"
    ViewMode    view_mode   = ViewMode::Details;
    SortSpec    sort_spec{};
    std::string group_by;   // "", "type", "modified", "size"
    int         thumbnail_size_px = 96;
    bool        show_hidden = false;
    bool        show_system = false;
    std::vector<ColumnState> columns = ColumnState::default_columns();

    JsonValue to_json() const;
    static FolderViewTemplate from_json(const JsonValue& j);
};

class FolderTemplateRegistry {
public:
    FolderTemplateRegistry();

    const FolderViewTemplate& resolve_for_folder(
        std::string_view folder_path,
        const std::vector<FileEntry>& entries) const;

    void set_folder_override(std::string_view folder_path, const FolderViewTemplate& tpl);
    void reset_folder_override(std::string_view folder_path);
    void apply_to_all_folders(const FolderViewTemplate& tpl);

    /// @summary Auto-detect template category (`"__images__"`, `"__code__"`, `"__music__"`, or `"__default__"`).
    static std::string detect_dominant_category(
        std::string_view folder_path,
        const std::vector<FileEntry>& entries);

    std::string to_json_string(int indent = 2) const;
    bool from_json_string(std::string_view text);

private:
    FolderViewTemplate default_tpl_;
    FolderViewTemplate images_tpl_;
    FolderViewTemplate code_tpl_;
    FolderViewTemplate music_tpl_;
    std::unordered_map<std::string, FolderViewTemplate> overrides_;
};

class SettingsCatalog {
public:
    static constexpr int kCurrentSchemaVersion = 2;

    /// @summary Return all ≥72 structured setting descriptors across all 12 sections (§2.2).
    static const std::vector<SettingDescriptor>& all_descriptors();

    /// @summary Return all 12 ordered section names.
    static std::vector<std::string> sections();

    /// @summary Filter settings by search query (matches section, label, description, or id).
    static std::vector<SettingDescriptor> filter_descriptors(
        std::string_view section_filter,
        std::string_view search_query);

    /// @summary Format the current value of `setting_id` in `s` for UI display.
    static std::string format_value(const AppSettings& s, std::string_view setting_id);

    /// @summary Cycle/toggle `setting_id` in `s` when clicked in Settings UI.
    static void cycle_or_toggle(AppSettings& s, std::string_view setting_id);

    /// @summary Directly set `setting_id` in `s` to `value` (used by dropdowns, text/color/folder inputs, and matrix tests).
    static bool set_value(AppSettings& s, std::string_view setting_id, std::string_view value);

    /// @summary Reset a single setting back to its factory default ("Reset to default" per-setting §2.2).
    static void reset_single_to_default(AppSettings& s, std::string_view setting_id);
};

} // namespace expstrap::core
