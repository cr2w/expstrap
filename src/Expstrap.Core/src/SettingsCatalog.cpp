#include "Expstrap/Core/SettingsCatalog.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <cstdlib>
#include <unordered_map>

namespace expstrap::core {

namespace {

bool contains_ci(std::string_view hay, std::string_view needle) {
    return UnicodeText::contains_folded(hay, needle);
}

std::string next_choice(const std::string& cur, const std::vector<std::string>& opts) {
    if (opts.empty()) return cur;
    for (size_t i = 0; i < opts.size(); ++i) {
        if (opts[i] == cur) return opts[(i + 1) % opts.size()];
    }
    return opts.front();
}

bool parse_bool_val(std::string_view v) noexcept {
    const std::string f = UnicodeText::fold_case(v);
    return f == "true" || f == "1" || f == "on" || f == "yes" || f.rfind("on ", 0) == 0;
}

} // namespace

// ---------------------------------------------------------------------------
// ToolbarButtonSpec
// ---------------------------------------------------------------------------

std::vector<ToolbarButtonSpec> ToolbarButtonSpec::default_toolbar() {
    return {
        {"back",      "Back",      "<-", "nav:back",            "Alt+Left",     true, false},
        {"forward",   "Forward",   "->", "nav:forward",         "Alt+Right",    true, false},
        {"up",        "Up",        "^",  "nav:up",              "Alt+Up",       true, false},
        {"refresh",   "Refresh",   "R",  "nav:refresh",         "F5",           true, false},
        {"home",      "Home",      "H",  "nav:home",            "Alt+Home",     true, true},
        {"new_dir",   "New Folder","+D", "file:new_folder",     "Ctrl+Shift+N", true, false},
        {"new_file",  "New File",  "+F", "file:new_file",       "",             true, false},
        {"rename",    "Multi-Ren", "Rx", "edit:multi_rename",   "Ctrl+Shift+R", true, true},
        {"view",      "View",      "V",  "view:cycle",          "",             true, false},
        {"sort",      "Sort",      "S",  "view:sort_cycle",     "",             true, false},
        {"filter",    "Filter",    "F",  "view:filter_menu",    "Ctrl+Shift+F", true, false},
        {"dual",      "Split",     "||", "view:dual_pane",      "F3",           true, false},
        {"palette",   "Commands",  ">_", "edit:palette",        "Ctrl+K",       true, false},
        {"settings",  "Settings",  "*",  "edit:settings",       "Ctrl+,",       true, false},
    };
}

JsonValue ToolbarButtonSpec::to_json() const {
    JsonValue j = JsonValue::Object{};
    j["id"]             = id;
    j["label"]          = label;
    j["icon"]           = icon;
    j["commandId"]      = command_id;
    j["shortcut"]       = shortcut;
    j["visible"]        = visible;
    j["separatorAfter"] = separator_after;
    return j;
}

ToolbarButtonSpec ToolbarButtonSpec::from_json(const JsonValue& j) {
    ToolbarButtonSpec b;
    b.id              = j.get_string("id");
    b.label           = j.get_string("label");
    b.icon            = j.get_string("icon");
    b.command_id      = j.get_string("commandId");
    b.shortcut        = j.get_string("shortcut");
    b.visible         = j.get_bool("visible", true);
    b.separator_after = j.get_bool("separatorAfter", false);
    return b;
}

// ---------------------------------------------------------------------------
// KeybindingSpec
// ---------------------------------------------------------------------------

std::vector<KeybindingSpec> KeybindingSpec::default_keybindings() {
    return {
        {"nav:new_tab",           "Open New Tab",                "Ctrl+T",       "Ctrl+T"},
        {"nav:close_tab",         "Close Current Tab",           "Ctrl+W",       "Ctrl+W"},
        {"nav:reopen_closed_tab", "Reopen Closed Tab",           "Ctrl+Shift+T", "Ctrl+Shift+T"},
        {"nav:duplicate_tab",     "Duplicate Tab",               "Ctrl+D",       "Ctrl+D"},
        {"edit:settings",         "Open Settings Window",        "Ctrl+,",       "Ctrl+,"},
        {"edit:multi_rename",     "Batch Multi-Rename (Regex)",  "Ctrl+Shift+R", "Ctrl+Shift+R"},
        {"edit:palette",          "Command Palette",             "Ctrl+K",       "Ctrl+K"},
        {"view:dual_pane",        "Toggle Dual-Pane Split",      "F3",           "F3"},
        {"view:toggle_sidebar",   "Toggle Navigation Sidebar",   "Ctrl+Shift+B", "Ctrl+Shift+B"},
        {"view:toggle_info",      "Toggle Right Info / Preview", "Space",        "Space"},
        {"view:always_on_top",    "Toggle Always on Top",        "Ctrl+Shift+A", "Ctrl+Shift+A"},
        {"view:focus_pane",       "Switch Dual-Pane Focus",      "F6",           "F6"},
        {"view:quick_view",       "Floating Quick Look Modal",   "Alt+Space",    "Alt+Space"},
        {"view:customize_mode",   "Toggle Customize Mode",       "Ctrl+Shift+I", "Ctrl+Shift+I"},
        {"file:new_folder",       "Create New Folder",           "Ctrl+Shift+N", "Ctrl+Shift+N"},
        {"file:copy_path",        "Copy Full Path",              "Ctrl+Shift+C", "Ctrl+Shift+C"},
        {"file:properties",       "Show Properties",             "Alt+Enter",    "Alt+Enter"},
    };
}

std::vector<std::pair<std::string, std::string>> KeybindingSpec::find_conflicts(
    const std::vector<KeybindingSpec>& bindings) {
    std::vector<std::pair<std::string, std::string>> conflicts;
    std::unordered_map<std::string, std::string> seen;
    for (const auto& kb : bindings) {
        if (kb.chord.empty()) continue;
        const std::string key = UnicodeText::fold_case(kb.chord);
        const auto it = seen.find(key);
        if (it != seen.end() && it->second != kb.command_id) {
            conflicts.push_back({it->second, kb.command_id});
        } else {
            seen[key] = kb.command_id;
        }
    }
    return conflicts;
}

// ---------------------------------------------------------------------------
// FolderViewTemplate & FolderTemplateRegistry
// ---------------------------------------------------------------------------

JsonValue FolderViewTemplate::to_json() const {
    JsonValue j = JsonValue::Object{};
    j["folderKey"]       = folder_key;
    j["viewMode"]        = static_cast<int64_t>(view_mode);
    j["sortColumn"]      = sort_spec.column_id;
    j["sortAscending"]   = sort_spec.ascending;
    j["foldersFirst"]    = sort_spec.folders_first;
    j["groupBy"]         = group_by;
    j["thumbnailSizePx"] = static_cast<int64_t>(thumbnail_size_px);
    j["showHidden"]      = show_hidden;
    j["showSystem"]      = show_system;
    JsonValue::Array cols;
    for (const auto& c : columns) {
        JsonValue co = JsonValue::Object{};
        co["id"]      = c.id;
        co["title"]   = c.title;
        co["width"]   = static_cast<int64_t>(c.width);
        co["visible"] = c.visible;
        co["rightAligned"] = c.right_aligned;
        cols.push_back(std::move(co));
    }
    j["columns"] = std::move(cols);
    return j;
}

FolderViewTemplate FolderViewTemplate::from_json(const JsonValue& j) {
    FolderViewTemplate t;
    t.folder_key              = j.get_string("folderKey");
    t.view_mode               = static_cast<ViewMode>(std::clamp<int64_t>(j.get_int64("viewMode", 0), 0, 3));
    t.sort_spec.column_id     = j.get_string("sortColumn", "name");
    t.sort_spec.ascending     = j.get_bool("sortAscending", true);
    t.sort_spec.folders_first = j.get_bool("foldersFirst", true);
    t.group_by                = j.get_string("groupBy");
    t.thumbnail_size_px       = static_cast<int>(std::clamp<int64_t>(j.get_int64("thumbnailSizePx", 96), 24, 256));
    t.show_hidden             = j.get_bool("showHidden", false);
    t.show_system             = j.get_bool("showSystem", false);
    if (j.contains("columns") && j.get("columns").is_array()) {
        std::vector<ColumnState> parsed;
        for (const auto& cv : j.get("columns").as_array()) {
            ColumnState cs;
            cs.id            = cv.get_string("id");
            cs.title         = cv.get_string("title", cs.id);
            cs.width         = static_cast<int>(cv.get_int64("width", 140));
            cs.visible       = cv.get_bool("visible", true);
            cs.right_aligned = cv.get_bool("rightAligned", false);
            if (!cs.id.empty()) parsed.push_back(std::move(cs));
        }
        if (!parsed.empty()) t.columns = std::move(parsed);
    }
    return t;
}

FolderTemplateRegistry::FolderTemplateRegistry() {
    default_tpl_.folder_key        = "__default__";
    default_tpl_.view_mode         = ViewMode::Details;
    default_tpl_.thumbnail_size_px = 64;

    images_tpl_.folder_key        = "__images__";
    images_tpl_.view_mode         = ViewMode::Grid;
    images_tpl_.thumbnail_size_px = 144;

    code_tpl_.folder_key        = "__code__";
    code_tpl_.view_mode         = ViewMode::Details;
    code_tpl_.thumbnail_size_px = 48;

    music_tpl_.folder_key        = "__music__";
    music_tpl_.view_mode         = ViewMode::Details;
    music_tpl_.columns.push_back({"duration", "Duration", 95, true, true});
}

std::string FolderTemplateRegistry::detect_dominant_category(
    std::string_view folder_path,
    const std::vector<FileEntry>& entries) {
    const std::string low_folder = UnicodeText::fold_case(PathUtils::file_name(folder_path));
    if (low_folder == "pictures" || low_folder == "photos" || low_folder == "screenshots" || low_folder == "dcim") {
        return "__images__";
    }
    if (low_folder == "music" || low_folder == "albums") {
        return "__music__";
    }

    size_t files = 0, media = 0, code = 0, audio = 0;
    for (const auto& e : entries) {
        if (e.is_directory) continue;
        ++files;
        const std::string& x = e.extension;
        if (x == ".png" || x == ".jpg" || x == ".jpeg" || x == ".webp" || x == ".gif" || x == ".bmp" || x == ".mp4" || x == ".mkv") {
            ++media;
        } else if (x == ".cs" || x == ".cpp" || x == ".hpp" || x == ".c" || x == ".h" || x == ".ts" || x == ".tsx" || x == ".js" || x == ".py" || x == ".rs" || x == ".go") {
            ++code;
        } else if (x == ".mp3" || x == ".flac" || x == ".wav" || x == ".ogg" || x == ".m4a" || x == ".lrc") {
            ++audio;
        }
    }

    if (files >= 3) {
        if (media * 100 >= files * 70) return "__images__";
        if (code * 100 >= files * 50)  return "__code__";
        if (audio * 100 >= files * 50) return "__music__";
    }
    return "__default__";
}

const FolderViewTemplate& FolderTemplateRegistry::resolve_for_folder(
    std::string_view folder_path,
    const std::vector<FileEntry>& entries) const {
    const std::string norm = UnicodeText::fold_case(PathUtils::normalize_windows_path(folder_path));
    const auto it = overrides_.find(norm);
    if (it != overrides_.end()) return it->second;

    const std::string cat = detect_dominant_category(folder_path, entries);
    if (cat == "__images__") return images_tpl_;
    if (cat == "__code__")   return code_tpl_;
    if (cat == "__music__")  return music_tpl_;
    return default_tpl_;
}

void FolderTemplateRegistry::set_folder_override(std::string_view folder_path, const FolderViewTemplate& tpl) {
    const std::string norm = UnicodeText::fold_case(PathUtils::normalize_windows_path(folder_path));
    FolderViewTemplate copy = tpl;
    copy.folder_key = norm;
    overrides_[norm] = std::move(copy);
}

void FolderTemplateRegistry::reset_folder_override(std::string_view folder_path) {
    overrides_.erase(UnicodeText::fold_case(PathUtils::normalize_windows_path(folder_path)));
}

void FolderTemplateRegistry::apply_to_all_folders(const FolderViewTemplate& tpl) {
    overrides_.clear();
    default_tpl_ = tpl;
    default_tpl_.folder_key = "__default__";
}

std::string FolderTemplateRegistry::to_json_string(int indent) const {
    JsonValue root = JsonValue::Object{};
    root["schemaVersion"] = 1;
    root["default"]       = default_tpl_.to_json();
    JsonValue::Array arr;
    for (const auto& [k, v] : overrides_) {
        arr.push_back(v.to_json());
    }
    root["overrides"] = std::move(arr);
    return root.dump(indent);
}

bool FolderTemplateRegistry::from_json_string(std::string_view text) {
    JsonValue root;
    if (!JsonValue::parse(text, root) || !root.is_object()) return false;
    if (root.contains("default") && root.get("default").is_object()) {
        default_tpl_ = FolderViewTemplate::from_json(root.get("default"));
    }
    overrides_.clear();
    for (const auto& item : root.get("overrides").as_array()) {
        if (!item.is_object()) continue;
        FolderViewTemplate t = FolderViewTemplate::from_json(item);
        if (!t.folder_key.empty()) overrides_[UnicodeText::fold_case(t.folder_key)] = std::move(t);
    }
    return true;
}

// ---------------------------------------------------------------------------
// SettingsCatalog (one-page 'All Settings' view + per-section filtering — 100% wired & matrix-verified §1.5)
// ---------------------------------------------------------------------------

std::vector<std::string> SettingsCatalog::sections() {
    return {
        "All Settings",  // §16 (0.0.5): one-page view of every setting; NOT a real section — search & descriptor filtering ignore it.
        "General",
        "Appearance",
        "Behavior",
        "File operations",
        "Context menu",
        "Preview",
        "Search",
        "Performance",
        "Plugins",
        "Integration",
        "Advanced",
        "About"
    };
}

const std::vector<SettingDescriptor>& SettingsCatalog::all_descriptors() {
    static const std::vector<SettingDescriptor> kAll = {
        // 1. General (6)
        {"general.language",            "General", "Display Language",              "UI locale (i18n-ready catalog)", SettingControlKind::Choice, {"en-US"}},
        {"general.startup_behavior",    "General", "Startup Page Behavior",         "Open Home page, restore last session tabs, or open custom folder", SettingControlKind::Choice, {"open-home", "restore-tabs", "default-folder"}},
        {"general.restore_session",     "General", "Restore Last Session",          "Reopen previous tabs, tab groups, and split-pane state on launch", SettingControlKind::Toggle, {}},
        {"general.single_instance",     "General", "Single-Instance Mode",          "Reuse existing expstrap window when opening external folders", SettingControlKind::Toggle, {}},
        {"general.default_folder",      "General", "Custom Startup Folder",         "Folder opened on launch when Startup Page Behavior is default-folder", SettingControlKind::Choice, {"shell:Home", "shell:Downloads", "shell:Desktop", "shell:Documents", "C:\\"}},
        {"general.startup_splash",      "General", "Show Startup Timing Badge",     "Show cold-start timing badge in status bar", SettingControlKind::Toggle, {}},

        // 2. Appearance (25)
        {"appearance.theme",            "Appearance", "Active Theme",               "16 hand-crafted palettes plus OKLCH Adaptive Theme", SettingControlKind::Choice, {"ember", "dusk", "workbench", "deep-sea", "paper", "terminal", "windows-xp", "windows-98", "windows-7-aero", "macos-classic", "nord", "gruvbox-dark", "catppuccin-mocha", "solarized-dark", "tokyonight", "amoled", "adaptive"}},
        {"appearance.adaptive_seed",    "Appearance", "Adaptive Theme Seed Color",  "OKLCH perceptual primary hex color used when Active Theme is 'adaptive'", SettingControlKind::Choice, {"#D97706", "#3B82F6", "#10B981", "#E11D48", "#8B5CF6", "#0D9488", "#F59E0B"}},
        {"appearance.adaptive_preset",  "Appearance", "Adaptive Theme Variant",     "Adaptive generates matching light & dark variants from one seed color; 'auto' follows Windows light/dark mode", SettingControlKind::Choice, {"auto", "dark", "light", "high-contrast"}},
        {"appearance.accent_override",  "Appearance", "Custom Accent Override",     "Optional hex accent override applied on top of any theme (empty = theme default)", SettingControlKind::Choice, {"", "#E07A3F", "#38BDF8", "#34D399", "#F43F5E", "#FBBF24"}},
        {"appearance.icon_recolor",     "Appearance", "Recolor File Icons",         "Paint file, folder, archive, drive and sidebar glyphs with one color instead of their per-category colors", SettingControlKind::Toggle, {}},
        {"appearance.icon_color_src",   "Appearance", "Icon Color Source",          "'theme' derives the icon color from the active theme's accent; 'custom' uses your own hex color (independent of the theme)", SettingControlKind::Choice, {"theme", "custom"}},
        {"appearance.icon_color_hex",   "Appearance", "Custom Icon Color (hex)",    "Hex color used when Icon Color Source = custom (e.g. #E8B33D). Empty = theme accent", SettingControlKind::Text, {}},
        {"appearance.font_override",    "Appearance", "UI Font Family Override",    "Custom DirectWrite font family (empty = theme typography)", SettingControlKind::Choice, {"", "Segoe UI Variable Text", "Segoe UI", "Inter", "Cascadia Code", "Consolas"}},
        {"appearance.font_size",        "Appearance", "UI Font Size Override",      "Base body font size in pt (0 = theme default)", SettingControlKind::Number, {"0", "12", "13", "14", "16"}},
        {"appearance.ui_scale",         "Appearance", "UI Scale (%)",               "Independent interface zoom factor on top of OS DPI", SettingControlKind::Number, {"90", "100", "110", "125", "150"}},
        {"appearance.custom_chrome",    "Appearance", "Custom Borderless Chrome",   "Integrated tab + caption bar instead of classic Win32 title bar", SettingControlKind::Toggle, {}},
        {"appearance.rounded_corners",  "Appearance", "Rounded Window Corners",     "Request Windows 11 DWM rounded window frame corners", SettingControlKind::Toggle, {}},
        {"appearance.density",          "Appearance", "UI Density Preset",          "Row, tab, and menu vertical spacing", SettingControlKind::Choice, {"compact", "cozy", "spacious"}},
        {"appearance.chrome_spacing",   "Appearance", "Custom Title Chrome Spacing","Borderless window caption button spacing", SettingControlKind::Choice, {"compact", "relaxed"}},
        {"appearance.tab_width",        "Appearance", "Tab Strip Width Mode",       "Full-width labeled tabs vs compact icon-only tabs", SettingControlKind::Choice, {"full", "icon-only"}},
        {"appearance.tab_position",     "Appearance", "Tab Strip Position",         "Dock tabs at top, bottom, or left rail", SettingControlKind::Choice, {"top", "bottom", "left"}},
        {"appearance.sidebar_position", "Appearance", "Sidebar Dock Side",          "Place navigation sidebar on left or right side", SettingControlKind::Choice, {"left", "right"}},
        {"appearance.sidebar_width",    "Appearance", "Sidebar Width (px)",         "Width of collapsible navigation sidebar", SettingControlKind::Number, {"180", "225", "270", "320"}},
        {"appearance.preview_position", "Appearance", "Info / Preview Pane Dock",   "Dock right info/preview inspector on right or bottom", SettingControlKind::Choice, {"right", "bottom"}},
        {"appearance.preview_width",    "Appearance", "Info / Preview Width (px)",  "Width of the right info/preview inspector", SettingControlKind::Number, {"250", "295", "360", "420"}},
        {"appearance.icon_set",         "Appearance", "Folder & File Icon Set",     "6 distinct folder/file icon styles (System, Fluent, Minimal Outline/Filled, Duotone, Flat Solid)", SettingControlKind::Choice, {"fluent", "system", "minimal-outline", "minimal-filled", "duotone", "flat-solid"}},
        {"appearance.backdrop",         "Appearance", "Window Backdrop Material",   "DWM solid surface, Windows 11 Mica, or Acrylic translucency", SettingControlKind::Choice, {"solid", "mica", "acrylic"}},
        {"appearance.show_sidebar",     "Appearance", "Show Navigation Sidebar",    "Toggle entire left/right sidebar (Ctrl+Shift+B)", SettingControlKind::Toggle, {}},
        {"appearance.sidebar_system",   "Appearance", "Show System / Drives in Sidebar", "Show Drives & This PC group in sidebar", SettingControlKind::Toggle, {}},
        {"appearance.sidebar_network",  "Appearance", "Show Network / Remote in Sidebar","Show Network & SFTP profiles group in sidebar", SettingControlKind::Toggle, {}},
        {"appearance.show_toolbar",     "Appearance", "Show Customizable Toolbar",  "Display command toolbar above file view", SettingControlKind::Toggle, {}},
        {"appearance.toolbar_labels",   "Appearance", "Toolbar Button Style",       "Show icon + text label or compact icon-only buttons", SettingControlKind::Choice, {"icon-text", "icon-only"}},
        {"appearance.show_status_bar",  "Appearance", "Show Status Bar",            "Display item counts, selection size, search tier badge, and free space", SettingControlKind::Toggle, {}},
        {"appearance.animations",       "Appearance", "Enable UI Animations",       "Smooth hover/submenu transitions (turn off for reduced motion)", SettingControlKind::Toggle, {}},
        {"appearance.anim_speed",       "Appearance", "Animation Speed (%)",        "Transition speed multiplier when animations are enabled", SettingControlKind::Number, {"50", "100", "150", "200"}},
        {"appearance.scanlines",        "Appearance", "CRT Terminal Scanlines",     "Overlay subtle phosphor scanlines in terminal theme (OFF by default)", SettingControlKind::Toggle, {}},
        {"appearance.blinking_cursor",  "Appearance", "Blinking Address Cursor",    "Blink text caret in address bar, search, and terminal theme", SettingControlKind::Toggle, {}},

        // 3. Behavior (16)
        {"updates.auto_check",          "General",   "Check for Updates on Startup", "One-time GitHub release check when expstrap opens; see About for in-app update", SettingControlKind::Toggle, {}},
        {"behavior.folders_first",      "Behavior", "Sort Folders Before Files",    "Keep directories grouped above files regardless of column", SettingControlKind::Toggle, {}},
        {"behavior.show_hidden",        "Behavior", "Show Hidden Files",            "Display items with FILE_ATTRIBUTE_HIDDEN", SettingControlKind::Toggle, {}},
        {"behavior.show_system",        "Behavior", "Show Protected OS Files",      "Display items with FILE_ATTRIBUTE_SYSTEM", SettingControlKind::Toggle, {}},
        {"behavior.show_extensions",    "Behavior", "Always Show File Extensions",  "Never hide known file extensions (.exe, .dll, .lrc)", SettingControlKind::Toggle, {}},
        {"behavior.full_path_title",    "Behavior", "Show Full Path in Window Chrome","Display complete directory path in custom title bar", SettingControlKind::Toggle, {}},
        {"behavior.single_click_open",  "Behavior", "Single-Click to Open Items",   "Open files and folders on single click instead of double-click", SettingControlKind::Toggle, {}},
        {"behavior.backspace_up",       "Behavior", "Backspace Navigates Up",       "Pressing Backspace in file list ascends to parent folder", SettingControlKind::Toggle, {}},
        {"behavior.recycle_bin",        "Behavior", "Delete to Recycle Bin",        "Send deleted files to Recycle Bin by default", SettingControlKind::Toggle, {}},
        {"behavior.confirm_perm_del",   "Behavior", "Ask Before Permanent Delete",  "Confirm Shift+Delete permanent file removal", SettingControlKind::Toggle, {}},
        {"behavior.multi_del_thresh",   "Behavior", "Multi-Delete Confirm Count",   "Warn when deleting at least N selected items", SettingControlKind::Number, {"3", "5", "10", "25"}},
        {"behavior.space_action",       "Behavior", "Spacebar Action in File List", "Toggle right Info/Preview panel ('toggle-info'), open floating Quick Look ('quick-view'), or disable", SettingControlKind::Choice, {"toggle-info", "quick-view", "off"}},
        {"behavior.space_quick_view",   "Behavior", "Allow Spacebar Shortcut",      "Enable Spacebar shortcut when no text input has focus", SettingControlKind::Toggle, {}},
        {"behavior.type_to_search",     "Behavior", "Typing Starts Folder Search",  "Typing characters directly in a folder opens an inline search bar (Esc clears)", SettingControlKind::Toggle, {}},
        {"behavior.default_filter",     "Behavior", "Default Folder Filter",        "Initial filter mode when entering a folder", SettingControlKind::Choice, {"all", "files", "folders", "images", "videos", "audio", "documents", "archives"}},
        {"behavior.remember_filter",    "Behavior", "Remember Filter Per Folder",   "Persist and restore the last active filter for each folder", SettingControlKind::Toggle, {}},

        // 4. File operations (6)
        {"fileops.conflict_policy",     "File operations", "Default Conflict Resolution", "Action when destination file already exists", SettingControlKind::Choice, {"keep-both", "replace", "skip"}},
        {"fileops.windows_dialogs",     "File operations", "Use Windows Native Progress Dialogs", "OFF = expstrap's own themed progress, conflict & error dialogs; ON = Windows Explorer shell UI", SettingControlKind::Toggle, {}},
        {"fileops.copy_on_drag",        "File operations", "Copy by Default on Drag",     "Copy instead of move when dragging on same drive", SettingControlKind::Toggle, {}},
        {"fileops.undo_limit",          "File operations", "Undo History Depth",          "Maximum Ctrl+Z / Multi-Rename operations kept in memory", SettingControlKind::Number, {"20", "50", "100", "250"}},
        {"fileops.verify_checksum",     "File operations", "Verify SHA-256 After Copy",   "Compute post-copy integrity hash on critical transfers", SettingControlKind::Toggle, {}},
        {"fileops.auto_templates",      "File operations", "Auto-Detect Folder Templates","Switch Pictures to Grid and Code/Music folders to tailored columns", SettingControlKind::Toggle, {}},

        // 5. Context menu (6)
        {"menu.native_shell",           "Context menu", "Show Native Shell Extensions", "Include 7-Zip, Git, TortoiseSVN, and Windows Shell verbs", SettingControlKind::Toggle, {}},
        {"menu.out_of_proc",            "Context menu", "Run Shell Extensions Out of Process (Recommended)", "Sandbox third-party shell extensions inside expstrap-thumbsvc.exe", SettingControlKind::Toggle, {}},
        {"menu.submenu_mode",           "Context menu", "Submenu Expansion Trigger",    "Expand 7-Zip / Git cascading submenus on hover+click or click only", SettingControlKind::Choice, {"hover-and-click", "click-only"}},
        {"menu.submenu_delay",          "Context menu", "Submenu Hover Delay (ms)",     "Hover dwell before cascading submenu opens", SettingControlKind::Number, {"80", "150", "250", "400"}},
        {"menu.max_width_px",           "Context menu", "Max Context Menu Width (px)",  "Auto-measure menu labels up to this cap (default 480 px), then ellipsize with hover tooltip", SettingControlKind::Number, {"320", "400", "480", "600"}},
        {"menu.show_icons",             "Context menu", "Show Context Menu Icons",      "Render extracted shell bitmaps and Fluent glyphs", SettingControlKind::Toggle, {}},

        // 6. Preview (10)
        {"preview.enabled",             "Preview", "Show Right Info / Preview Pane", "Current visibility of the right-hand inspector (also toggled by Space)", SettingControlKind::Toggle, {}},
        {"preview.size_limit_mb",       "Preview", "Max Preview File Size (MB)",     "Skip full-buffer loads above this size threshold", SettingControlKind::Number, {"4", "16", "64", "128"}},
        {"preview.images",              "Preview", "Preview Images (Zoom & Pan)",    "Decode PNG, JPEG, WebP, GIF, BMP, ICO, TIFF", SettingControlKind::Toggle, {}},
        {"preview.text_lrc",            "Preview", "Preview Text, Code & .lrc Lyrics","Direct byte reader for .lrc, source code, and UTF-8/UTF-16 logs (bypasses shell extensions)", SettingControlKind::Toggle, {}},
        {"preview.video",               "Preview", "Preview Video Player & Scrubber", "Real video frame playback, play/pause, seek, and codec metadata (never treated as audio)", SettingControlKind::Toggle, {}},
        {"preview.audio",               "Preview", "Preview Audio Waveform & Player", "Render 48-bar amplitude envelope, play/pause/seek, and PCM/ID3/Vorbis metadata", SettingControlKind::Toggle, {}},
        {"preview.pdf",                 "Preview", "Preview PDF Documents",          "Render PDF metadata and page thumbnails out-of-process", SettingControlKind::Toggle, {}},
        {"preview.fonts",               "Preview", "Preview Font Specimens",         "Show multilingual + Cyrillic pangram specimen for .ttf / .otf fonts", SettingControlKind::Toggle, {}},
        {"preview.archives",            "Preview", "Preview Archive Contents",       "Inspect .zip, .7z, .tar, .tar.gz, and .rar tables of contents", SettingControlKind::Toggle, {}},
        {"preview.out_of_proc",         "Preview", "Out-of-Proc Preview Worker (Recommended)", "Isolate all WIC/codec/PDF/shell thumbnail calls in expstrap-thumbsvc.exe", SettingControlKind::Toggle, {}},

        // 7. Search (6)
        {"search.use_everything",       "Search", "Use Voidtools Everything (Tier 1)","Query running Everything IPC / es.exe instantly when detected (shows 'Everything' badge)", SettingControlKind::Toggle, {}},
        {"search.use_index",            "Search", "Use Windows Search Index (Tier 2)","Query SystemIndex OLE DB before falling back to expstrap's local index", SettingControlKind::Toggle, {}},
        {"search.scope",                "Search", "Default Search Scope",            "Search current directory only or recursive subfolders", SettingControlKind::Choice, {"subfolders", "current"}},
        {"search.default_filter",       "Search", "Default Search Query Prefix",     "Optional default filter token prepended to new searches (e.g. 'type:file')", SettingControlKind::Choice, {"", "type:file", "type:dir"}},
        {"search.max_results",          "Search", "Max Search Results",              "Cap result rows for instant UI responsiveness", SettingControlKind::Number, {"500", "1500", "5000", "10000"}},
        {"search.tree_expand",          "Search", "Auto-Expand Sidebar Tree",        "Highlight active folder branch in sidebar", SettingControlKind::Toggle, {}},

        // 8. Performance (7)
        {"perf.thumb_cache_mb",         "Performance", "Thumbnail Disk Cache Cap (MB)","Maximum disk space under cache/thumbs/", SettingControlKind::Number, {"64", "256", "512", "1024"}},
        {"perf.thumb_pregen",           "Performance", "Async Priority Thumbnail Queue","Decode visible items first on worker pool (0 ms UI-thread blocking)", SettingControlKind::Toggle, {}},
        {"perf.folder_thumbs",          "Performance", "Composite Folder Thumbnails",  "Render 2x2 media preview mosaic on folders", SettingControlKind::Toggle, {}},
        {"perf.lazy_folder_sizes",      "Performance", "Lazy Background Folder Sizes", "Calculate recursive folder sizes & item counts asynchronously with mtime cache", SettingControlKind::Toggle, {}},
        {"perf.home_drive_sizes",       "Performance", "Show Drive Capacity Bars on Home","Display free/total capacity gauges on Home drive cards", SettingControlKind::Toggle, {}},
        {"perf.cache_location",         "Performance", "Cache Storage Location",       "Portable expstrap/data/cache vs %LOCALAPPDATA%\\expstrap", SettingControlKind::Choice, {"portable", "localappdata"}},
        {"perf.startup_prewarm",        "Performance", "Pre-Warm DirectWrite & Shell Verbs","Warm font cache, drives, and shell context menu verbs in background", SettingControlKind::Toggle, {}},

        // 9. Plugins (3)
        {"plugins.enabled",             "Plugins", "Enable Native C-ABI Plugins",    "Load SHA-256 verified plugins from expstrap/data/plugins/", SettingControlKind::Toggle, {}},
        {"plugins.dev_mode",            "Plugins", "Plugin Developer Mode",          "Log per-call plugin timings and reload diagnostics", SettingControlKind::Toggle, {}},
        {"plugins.timeout_ms",          "Plugins", "Plugin Menu Timeout (ms)",       "Quarantine plugins exceeding this budget", SettingControlKind::Number, {"15", "30", "50", "100"}},

        // 10. Integration (9)
        {"integration.default_fm",      "Integration", "Configure Explorer Replacement (Per-User)", "Register HKCU Directory\\shell, Folder\\shell & Win+E handler (1-click reversible, no admin)", SettingControlKind::Toggle, {}},
        {"integration.win_e",           "Integration", "Replace Win+E Shortcut",      "Open expstrap on Win+E via native Windows HKCU OpenNewWindow CLSID + optional tray hook", SettingControlKind::Toggle, {}},
        {"integration.double_click",    "Integration", "Open Folders & Drives in expstrap", "Redirect folder/drive double-click & shell open verbs to expstrap (HKCU)", SettingControlKind::Toggle, {}},
        {"integration.context_verb",    "Integration", "Add 'Open in expstrap' Shell Verb","Add context menu entry on Windows folders & drives", SettingControlKind::Toggle, {}},
        {"integration.system_ifeo",     "Integration", "Redirect explorer.exe Launches (IFEO, Admin)", "Intercept direct explorer.exe <folder> invocations via safe --ifeo-shim (prompts UAC)", SettingControlKind::Toggle, {}},
        {"integration.tray_mode",       "Integration", "Persistent System Tray Icon", "Keep lightweight tray icon alive for instant background summon", SettingControlKind::Toggle, {}},
        {"integration.always_on_top",   "Integration", "Always on Top Window",        "Pin expstrap above normal desktop windows (off by default)", SettingControlKind::Toggle, {}},
        {"integration.global_hotkey",   "Integration", "Enable Summon Hotkey",        "Register secondary global summon hotkey", SettingControlKind::Toggle, {}},
        {"integration.hotkey_chord",    "Integration", "Global Summon Hotkey Chord",  "Chord used when Summon Hotkey is enabled", SettingControlKind::Choice, {"Win+Shift+E", "Ctrl+Alt+E", "Alt+`"}},
        {"integration.file_dialogs",    "Integration", "Replace Open/Save File Dialogs (EXPERIMENTAL)", "EXPERIMENTAL, off by default, Windows 10 & 11: re-open system file pickers (browsers, Office, desktop apps) in expstrap via SetWinEventHook — no DLL injection, no API hooks inside foreign processes. Works while expstrap (or `expstrap --picker-hook`) is running. Unhooks instantly when disabled", SettingControlKind::Toggle, {}},
        {"integration.file_dialog_scope", "Integration", "File Picker Interception Scope", "EXPERIMENTAL: which system file dialogs expstrap hijacks (requires the file dialog override above)", SettingControlKind::Choice, {"open-and-save", "open-only", "save-only"}},
        {"integration.file_dialogs_injection", "Integration", "Replace Open/Save File Dialogs via Injection (EXPERIMENTAL)", "EXPERIMENTAL, off by default, Windows 10 & 11: a global WH_GETMESSAGE hook loads expstrap-fdt.dll into GUI processes; it interposes the Open/Save dialog COM classes and comdlg32 W entry points with IAT detours (no remote threads, no code relocation) and answers them with expstrap. Any failure falls back to the native dialog; elevated apps are never affected (UIPI). Works while expstrap is running (or `expstrap --fdt-hook`). Alternative to the SetWinEventHook mode above — enabling both is pointless", SettingControlKind::Toggle, {}},

        // 11. Advanced (5)
        {"advanced.out_of_proc_guard",  "Advanced", "Run Shell Extensions Out of Process (Safety Lock)", "Master isolation toggle — turning OFF shows native crash risk warning", SettingControlKind::Toggle, {}},
        {"advanced.logging",            "Advanced", "Enable Redacted Diagnostic & Ops Logs", "Write redacted logs to expstrap/data/logs/expstrap.log and ops-YYYYMMDD.log", SettingControlKind::Toggle, {}},
        {"advanced.log_level",          "Advanced", "Diagnostic Log Verbosity",       "Minimum severity recorded to disk", SettingControlKind::Choice, {"DEBUG", "INFO", "WARN", "ERROR"}},
        {"advanced.customize_mode",     "Advanced", "Interactive Customize Mode Overlay","Highlight clickable UI zones to tweak colors, fonts, and density inline", SettingControlKind::Toggle, {}},
        {"advanced.dual_pane",          "Advanced", "Dual-Pane Split View Active",    "Show side-by-side commander panes (F3)", SettingControlKind::Toggle, {}},

        // 12. About (2)
        {"about.version",               "About", "expstrap Version",                 "0.0.6 (Portable x64 + ARM64)", SettingControlKind::Action, {}},
        {"about.license",               "About", "Open-Source License",              "MIT License — Copyright (c) 2026 shipri (Zero Telemetry)", SettingControlKind::Action, {}},
        {"updates.channel",             "About", "Update Channel",                  "'stable' follows the latest published release; 'prerelease' also offers unstable pre-release builds (untested, may break)", SettingControlKind::Choice, {"stable", "prerelease"}},
    };
    return kAll;
}

std::vector<SettingDescriptor> SettingsCatalog::filter_descriptors(
    std::string_view section_filter,
    std::string_view search_query) {
    std::vector<SettingDescriptor> out;
    for (const auto& d : all_descriptors()) {
        if (!search_query.empty()) {
            if (contains_ci(d.label, search_query) ||
                contains_ci(d.description, search_query) ||
                contains_ci(d.section, search_query) ||
                contains_ci(d.id, search_query)) {
                out.push_back(d);
            }
        } else if (section_filter.empty() || section_filter == "All Settings" || d.section == section_filter) {
            // "All Settings" (§16): synthetic first tab — every descriptor, no section filter.
            out.push_back(d);
        }
    }
    return out;
}

std::string SettingsCatalog::format_value(const AppSettings& s, std::string_view id) {
    auto yn = [](bool b) -> std::string { return b ? "ON" : "OFF"; };
    if (id == "general.language")            return s.language;
    if (id == "general.startup_behavior")    return s.startup_behavior;
    if (id == "general.restore_session")     return yn(s.restore_last_session);
    if (id == "general.single_instance")     return yn(s.single_instance);
    if (id == "general.default_folder")      return s.default_start_folder;
    if (id == "general.startup_splash")      return yn(s.startup_splash);

    if (id == "appearance.theme")            return s.theme_id;
    if (id == "appearance.adaptive_seed")    return s.adaptive_seed_hex;
    if (id == "appearance.adaptive_preset")  return s.adaptive_preset;
    if (id == "appearance.accent_override")  return s.accent_color_override.empty() ? "default" : s.accent_color_override;
    if (id == "appearance.icon_recolor")     return yn(s.icon_recolor_enabled);
    if (id == "appearance.icon_color_src")   return s.icon_recolor_source;
    if (id == "appearance.icon_color_hex")   return s.icon_recolor_hex.empty() ? std::string("theme accent") : s.icon_recolor_hex;
    if (id == "appearance.font_override")    return s.font_override.empty() ? "theme default" : s.font_override;
    if (id == "appearance.font_size")        return s.font_size_override <= 0 ? "theme default" : (std::to_string(s.font_size_override) + " pt");
    if (id == "appearance.ui_scale")         return std::to_string(s.ui_scale_percent) + "%";
    if (id == "appearance.custom_chrome")    return yn(s.custom_window_chrome);
    if (id == "appearance.rounded_corners")  return yn(s.rounded_window_corners);
    if (id == "appearance.density")          return s.density;
    if (id == "appearance.chrome_spacing")   return s.chrome_spacing;
    if (id == "appearance.tab_width")        return s.tab_width_mode;
    if (id == "appearance.tab_position")     return s.tab_position;
    if (id == "appearance.sidebar_position") return s.sidebar_position;
    if (id == "appearance.sidebar_width")    return std::to_string(s.sidebar_width_px) + " px";
    if (id == "appearance.preview_position") return s.preview_position;
    if (id == "appearance.preview_width")    return std::to_string(s.preview_width_px) + " px";
    if (id == "appearance.icon_set")         return s.icon_set;
    if (id == "appearance.backdrop")         return s.backdrop_mode;
    if (id == "appearance.show_sidebar")     return yn(s.show_sidebar);
    if (id == "appearance.sidebar_system")   return yn(s.show_sidebar_system);
    if (id == "appearance.sidebar_network")  return yn(s.show_sidebar_network);
    if (id == "appearance.show_toolbar")     return yn(s.show_toolbar);
    if (id == "appearance.toolbar_labels")   return s.toolbar_label_mode;
    if (id == "appearance.show_status_bar")  return yn(s.show_status_bar);
    if (id == "appearance.animations")       return yn(s.animations_enabled);
    if (id == "appearance.anim_speed")       return std::to_string(s.animation_speed_pct) + "%";
    if (id == "appearance.scanlines")        return yn(s.terminal_scanlines);
    if (id == "appearance.blinking_cursor")  return yn(s.terminal_blinking_cursor);

    if (id == "behavior.folders_first")      return yn(s.folders_first);
    if (id == "behavior.show_hidden")        return yn(s.show_hidden_files);
    if (id == "behavior.show_system")        return yn(s.show_system_files);
    if (id == "behavior.show_extensions")    return yn(s.show_file_extensions);
    if (id == "behavior.full_path_title")    return yn(s.show_full_path_in_title);
    if (id == "behavior.single_click_open")  return yn(s.single_click_to_open);
    if (id == "behavior.backspace_up")       return yn(s.backspace_goes_up);
    if (id == "behavior.recycle_bin")        return yn(s.delete_to_recycle_bin);
    if (id == "behavior.confirm_perm_del")   return yn(s.ask_before_permanent_delete);
    if (id == "behavior.multi_del_thresh")   return std::to_string(s.multi_delete_confirm_threshold);
    if (id == "behavior.space_action")       return s.spacebar_action;
    if (id == "behavior.space_quick_view")   return yn(s.spacebar_quick_view);
    if (id == "behavior.type_to_search")     return yn(s.type_to_search);
    if (id == "behavior.default_filter")     return s.default_open_filter;
    if (id == "behavior.remember_filter")    return yn(s.remember_last_filter);

    if (id == "fileops.conflict_policy")     return s.default_conflict_policy;
    if (id == "fileops.windows_dialogs")     return yn(s.use_windows_file_dialogs);
    if (id == "fileops.copy_on_drag")        return yn(s.copy_on_drag_same_drive);
    if (id == "fileops.undo_limit")          return std::to_string(s.undo_history_limit);
    if (id == "fileops.verify_checksum")     return yn(s.verify_copy_checksum);
    if (id == "fileops.auto_templates")      return yn(s.auto_apply_folder_templates);

    if (id == "menu.native_shell")           return yn(s.enable_native_shell_menu);
    if (id == "menu.out_of_proc" || id == "advanced.out_of_proc_guard")
        return s.run_shell_extensions_out_of_proc ? "ON (Safe)" : "OFF (Warning: In-Proc!)";
    if (id == "menu.submenu_mode")           return s.submenu_open_mode;
    if (id == "menu.submenu_delay")          return std::to_string(s.submenu_hover_delay_ms) + " ms";
    if (id == "menu.max_width_px")           return std::to_string(s.context_menu_max_width_px) + " px";
    if (id == "menu.show_icons")             return yn(s.show_shell_menu_icons);

    if (id == "preview.enabled")             return yn(s.show_preview_pane);
    if (id == "preview.size_limit_mb")       return std::to_string(s.preview_size_limit_mb) + " MB";
    if (id == "preview.images")              return yn(s.preview_images);
    if (id == "preview.text_lrc")            return yn(s.preview_text_and_lrc);
    if (id == "preview.video")               return yn(s.preview_video);
    if (id == "preview.audio")               return yn(s.preview_audio_waveform);
    if (id == "preview.pdf")                 return yn(s.preview_pdf);
    if (id == "preview.fonts")               return yn(s.preview_fonts);
    if (id == "preview.archives")            return yn(s.preview_archives);
    if (id == "preview.out_of_proc")         return yn(s.out_of_proc_preview_service);

    if (id == "search.use_everything")       return yn(s.use_everything_search);
    if (id == "search.use_index")            return yn(s.use_windows_search_index);
    if (id == "search.scope")                return s.default_search_scope;
    if (id == "search.default_filter")       return s.default_search_filter.empty() ? "none" : s.default_search_filter;
    if (id == "search.max_results")          return std::to_string(s.search_max_results);
    if (id == "search.tree_expand")          return yn(s.tree_auto_expand);

    if (id == "perf.thumb_cache_mb")         return std::to_string(s.thumbnail_cache_size_mb) + " MB";
    if (id == "perf.thumb_pregen")           return yn(s.thumbnail_pregeneration);
    if (id == "perf.folder_thumbs")          return yn(s.folder_composite_thumbnails);
    if (id == "perf.lazy_folder_sizes")      return yn(s.lazy_folder_sizes);
    if (id == "perf.home_drive_sizes")       return yn(s.show_home_drive_sizes);
    if (id == "perf.cache_location")         return s.cache_location_mode;
    if (id == "perf.startup_prewarm")        return yn(s.startup_prewarm);

    if (id == "plugins.enabled")             return yn(s.plugins_enabled);
    if (id == "plugins.dev_mode")            return yn(s.plugin_developer_mode);
    if (id == "plugins.timeout_ms")          return std::to_string(s.plugin_timeout_ms) + " ms";

    if (id == "integration.default_fm")      return yn(s.default_file_manager_per_user);
    if (id == "integration.win_e")           return yn(s.intercept_win_e_hotkey);
    if (id == "integration.double_click")    return yn(s.replace_folder_double_click);
    if (id == "integration.context_verb")    return yn(s.add_folder_context_verb);
    if (id == "integration.system_ifeo")     return yn(s.system_ifeo_redirect);
    if (id == "integration.tray_mode")       return yn(s.background_tray_mode);
    if (id == "integration.always_on_top")   return yn(s.always_on_top);
    if (id == "updates.channel")             return s.update_channel;
    if (id == "updates.auto_check")          return yn(s.auto_check_updates);
    if (id == "integration.global_hotkey")   return yn(s.enable_global_hotkey);
    if (id == "integration.hotkey_chord")    return s.global_hotkey;
    if (id == "integration.file_dialogs")    return yn(s.replace_file_dialogs);
    if (id == "integration.file_dialogs_injection") return yn(s.replace_file_dialogs_injection);
    if (id == "integration.file_dialog_scope") return s.file_dialog_scope;

    if (id == "advanced.logging")            return yn(s.logging_enabled);
    if (id == "advanced.log_level")          return s.log_level;
    if (id == "advanced.customize_mode")     return yn(s.customize_mode_overlay);
    if (id == "advanced.dual_pane")          return yn(s.dual_pane);

    if (id == "about.version")               return "0.0.6";
    if (id == "about.license")               return "MIT";
    return "";
}

bool SettingsCatalog::set_value(AppSettings& s, std::string_view id, std::string_view value) {
    const std::string val(value);
    if (id == "general.language")            { s.language = val; return true; }
    if (id == "general.startup_behavior")    { s.startup_behavior = val; return true; }
    if (id == "general.restore_session")     { s.restore_last_session = parse_bool_val(val); return true; }
    if (id == "general.single_instance")     { s.single_instance = parse_bool_val(val); return true; }
    if (id == "general.default_folder")      { s.default_start_folder = val; return true; }
    if (id == "general.startup_splash")      { s.startup_splash = parse_bool_val(val); return true; }

    if (id == "appearance.theme")            { s.theme_id = val; return true; }
    if (id == "appearance.adaptive_seed")    { s.adaptive_seed_hex = val; return true; }
    if (id == "appearance.adaptive_preset")  { s.adaptive_preset = val; return true; }
    if (id == "appearance.accent_override")  { s.accent_color_override = (val == "default") ? "" : val; return true; }
    if (id == "appearance.icon_recolor")     { s.icon_recolor_enabled = parse_bool_val(val); return true; }
    if (id == "appearance.icon_color_src")   { s.icon_recolor_source = (val == "custom" ? "custom" : "theme"); return true; }
    if (id == "appearance.icon_color_hex")   {
        std::string v = val;
        if (v == "theme accent" || v == "default") v.clear();
        else if (!v.empty() && v.front() != '#' && v.size() == 6) v = "#" + v;
        s.icon_recolor_hex = v;
        return true;
    }
    if (id == "appearance.font_override")    { s.font_override = (val == "theme default") ? "" : val; return true; }
    if (id == "appearance.font_size")        { s.font_size_override = std::max(0, std::atoi(val.c_str())); return true; }
    if (id == "appearance.ui_scale")         { s.ui_scale_percent = std::clamp(std::atoi(val.c_str()), 75, 250); return true; }
    if (id == "appearance.custom_chrome")    { s.custom_window_chrome = parse_bool_val(val); return true; }
    if (id == "appearance.rounded_corners")  { s.rounded_window_corners = parse_bool_val(val); return true; }
    if (id == "appearance.density")          { s.density = val; return true; }
    if (id == "appearance.chrome_spacing")   { s.chrome_spacing = val; return true; }
    if (id == "appearance.tab_width")        { s.tab_width_mode = val; return true; }
    if (id == "appearance.tab_position")     { s.tab_position = val; return true; }
    if (id == "appearance.sidebar_position") { s.sidebar_position = val; return true; }
    if (id == "appearance.sidebar_width")    { s.sidebar_width_px = std::clamp(std::atoi(val.c_str()), 140, 520); return true; }
    if (id == "appearance.preview_position") { s.preview_position = val; return true; }
    if (id == "appearance.preview_width")    { s.preview_width_px = std::clamp(std::atoi(val.c_str()), 200, 640); return true; }
    if (id == "appearance.icon_set")         { s.icon_set = val; return true; }
    if (id == "appearance.backdrop")         { s.backdrop_mode = val; return true; }
    if (id == "appearance.show_sidebar")     { s.show_sidebar = parse_bool_val(val); return true; }
    if (id == "appearance.sidebar_system")   { s.show_sidebar_system = parse_bool_val(val); return true; }
    if (id == "appearance.sidebar_network")  { s.show_sidebar_network = parse_bool_val(val); return true; }
    if (id == "appearance.show_toolbar")     { s.show_toolbar = parse_bool_val(val); return true; }
    if (id == "appearance.toolbar_labels")   { s.toolbar_label_mode = val; return true; }
    if (id == "appearance.show_status_bar")  { s.show_status_bar = parse_bool_val(val); return true; }
    if (id == "appearance.animations")       { s.animations_enabled = parse_bool_val(val); return true; }
    if (id == "appearance.anim_speed")       { s.animation_speed_pct = std::clamp(std::atoi(val.c_str()), 25, 400); return true; }
    if (id == "appearance.scanlines")        { s.terminal_scanlines = parse_bool_val(val); return true; }
    if (id == "appearance.blinking_cursor")  { s.terminal_blinking_cursor = parse_bool_val(val); return true; }

    if (id == "behavior.folders_first")      { s.folders_first = parse_bool_val(val); return true; }
    if (id == "behavior.show_hidden")        { s.show_hidden_files = parse_bool_val(val); return true; }
    if (id == "behavior.show_system")        { s.show_system_files = parse_bool_val(val); return true; }
    if (id == "behavior.show_extensions")    { s.show_file_extensions = parse_bool_val(val); return true; }
    if (id == "behavior.full_path_title")    { s.show_full_path_in_title = parse_bool_val(val); return true; }
    if (id == "behavior.single_click_open")  { s.single_click_to_open = parse_bool_val(val); return true; }
    if (id == "behavior.backspace_up")       { s.backspace_goes_up = parse_bool_val(val); return true; }
    if (id == "behavior.recycle_bin")        { s.delete_to_recycle_bin = parse_bool_val(val); return true; }
    if (id == "behavior.confirm_perm_del")   { s.ask_before_permanent_delete = parse_bool_val(val); return true; }
    if (id == "behavior.multi_del_thresh")   { s.multi_delete_confirm_threshold = std::max(1, std::atoi(val.c_str())); return true; }
    if (id == "behavior.space_action")       { s.spacebar_action = val; return true; }
    if (id == "behavior.space_quick_view")   { s.spacebar_quick_view = parse_bool_val(val); return true; }
    if (id == "behavior.type_to_search")     { s.type_to_search = parse_bool_val(val); return true; }
    if (id == "behavior.default_filter")     { s.default_open_filter = val; return true; }
    if (id == "behavior.remember_filter")    { s.remember_last_filter = parse_bool_val(val); return true; }

    if (id == "fileops.conflict_policy")     { s.default_conflict_policy = val; return true; }
    if (id == "fileops.windows_dialogs")     { s.use_windows_file_dialogs = parse_bool_val(val); return true; }
    if (id == "fileops.copy_on_drag")        { s.copy_on_drag_same_drive = parse_bool_val(val); return true; }
    if (id == "fileops.undo_limit")          { s.undo_history_limit = std::clamp(std::atoi(val.c_str()), 5, 1000); return true; }
    if (id == "fileops.verify_checksum")     { s.verify_copy_checksum = parse_bool_val(val); return true; }
    if (id == "fileops.auto_templates")      { s.auto_apply_folder_templates = parse_bool_val(val); return true; }

    if (id == "menu.native_shell")           { s.enable_native_shell_menu = parse_bool_val(val); return true; }
    if (id == "menu.out_of_proc" || id == "advanced.out_of_proc_guard") { s.run_shell_extensions_out_of_proc = parse_bool_val(val); return true; }
    if (id == "menu.submenu_mode")           { s.submenu_open_mode = val; return true; }
    if (id == "menu.submenu_delay")          { s.submenu_hover_delay_ms = std::clamp(std::atoi(val.c_str()), 0, 2000); return true; }
    if (id == "menu.max_width_px")           { s.context_menu_max_width_px = std::clamp(std::atoi(val.c_str()), 240, 960); return true; }
    if (id == "menu.show_icons")             { s.show_shell_menu_icons = parse_bool_val(val); return true; }

    if (id == "preview.enabled")             { s.show_preview_pane = parse_bool_val(val); return true; }
    if (id == "preview.size_limit_mb")       { s.preview_size_limit_mb = std::clamp(std::atoi(val.c_str()), 1, 1024); return true; }
    if (id == "preview.images")              { s.preview_images = parse_bool_val(val); return true; }
    if (id == "preview.text_lrc")            { s.preview_text_and_lrc = parse_bool_val(val); return true; }
    if (id == "preview.video")               { s.preview_video = parse_bool_val(val); return true; }
    if (id == "preview.audio")               { s.preview_audio_waveform = parse_bool_val(val); return true; }
    if (id == "preview.pdf")                 { s.preview_pdf = parse_bool_val(val); return true; }
    if (id == "preview.fonts")               { s.preview_fonts = parse_bool_val(val); return true; }
    if (id == "preview.archives")            { s.preview_archives = parse_bool_val(val); return true; }
    if (id == "preview.out_of_proc")         { s.out_of_proc_preview_service = parse_bool_val(val); return true; }

    if (id == "search.use_everything")       { s.use_everything_search = parse_bool_val(val); return true; }
    if (id == "search.use_index")            { s.use_windows_search_index = parse_bool_val(val); return true; }
    if (id == "search.scope")                { s.default_search_scope = val; return true; }
    if (id == "search.default_filter")       { s.default_search_filter = (val == "none") ? "" : val; return true; }
    if (id == "search.max_results")          { s.search_max_results = std::clamp(std::atoi(val.c_str()), 50, 100000); return true; }
    if (id == "search.tree_expand")          { s.tree_auto_expand = parse_bool_val(val); return true; }

    if (id == "perf.thumb_cache_mb")         { s.thumbnail_cache_size_mb = std::clamp(std::atoi(val.c_str()), 16, 8192); return true; }
    if (id == "perf.thumb_pregen")           { s.thumbnail_pregeneration = parse_bool_val(val); return true; }
    if (id == "perf.folder_thumbs")          { s.folder_composite_thumbnails = parse_bool_val(val); return true; }
    if (id == "perf.lazy_folder_sizes")      { s.lazy_folder_sizes = parse_bool_val(val); return true; }
    if (id == "perf.home_drive_sizes")       { s.show_home_drive_sizes = parse_bool_val(val); return true; }
    if (id == "perf.cache_location")         { s.cache_location_mode = val; return true; }
    if (id == "perf.startup_prewarm")        { s.startup_prewarm = parse_bool_val(val); return true; }

    if (id == "plugins.enabled")             { s.plugins_enabled = parse_bool_val(val); return true; }
    if (id == "plugins.dev_mode")            { s.plugin_developer_mode = parse_bool_val(val); return true; }
    if (id == "plugins.timeout_ms")          { s.plugin_timeout_ms = std::clamp(std::atoi(val.c_str()), 5, 5000); return true; }

    if (id == "integration.default_fm") {
        const bool b = parse_bool_val(val);
        s.default_file_manager_per_user = b;
        s.replace_folder_double_click   = b;
        s.add_folder_context_verb       = b;
        s.intercept_win_e_hotkey        = b;
        return true;
    }
    if (id == "integration.win_e")           { s.intercept_win_e_hotkey = parse_bool_val(val); return true; }
    if (id == "integration.double_click")    { s.replace_folder_double_click = parse_bool_val(val); return true; }
    if (id == "integration.context_verb")    { s.add_folder_context_verb = parse_bool_val(val); return true; }
    if (id == "integration.system_ifeo")     { s.system_ifeo_redirect = parse_bool_val(val); return true; }
    if (id == "integration.tray_mode")       { s.background_tray_mode = parse_bool_val(val); return true; }
    if (id == "integration.always_on_top")   { s.always_on_top = parse_bool_val(val); return true; }
    if (id == "updates.channel")             { s.update_channel = (val == "prerelease" ? "prerelease" : "stable"); return true; }
    if (id == "updates.auto_check")          { s.auto_check_updates = parse_bool_val(val); return true; }
    if (id == "integration.global_hotkey")   { s.enable_global_hotkey = parse_bool_val(val); return true; }
    if (id == "integration.hotkey_chord")    { s.global_hotkey = val; return true; }
    if (id == "integration.file_dialogs")    { s.replace_file_dialogs = parse_bool_val(val); return true; }
    if (id == "integration.file_dialogs_injection") { s.replace_file_dialogs_injection = parse_bool_val(val); return true; }
    if (id == "integration.file_dialog_scope") { s.file_dialog_scope = (val == "open-only" || val == "save-only") ? val : "open-and-save"; return true; }

    if (id == "advanced.logging")            { s.logging_enabled = parse_bool_val(val); return true; }
    if (id == "advanced.log_level")          { s.log_level = val; return true; }
    if (id == "advanced.customize_mode")     { s.customize_mode_overlay = parse_bool_val(val); return true; }
    if (id == "advanced.dual_pane")          { s.dual_pane = parse_bool_val(val); return true; }
    return false;
}

void SettingsCatalog::cycle_or_toggle(AppSettings& s, std::string_view id) {
    const SettingDescriptor* desc = nullptr;
    for (const auto& d : all_descriptors()) {
        if (d.id == id) { desc = &d; break; }
    }
    if (!desc || desc->kind == SettingControlKind::Action) return;

    if (desc->kind == SettingControlKind::Toggle) {
        const std::string cur = format_value(s, id);
        const bool is_on = cur.rfind("ON", 0) == 0;
        set_value(s, id, is_on ? "OFF" : "ON");
        return;
    }

    if (!desc->choices.empty()) {
        // Strip unit suffixes when matching numeric/string choices
        std::string cur = format_value(s, id);
        if (id == "appearance.accent_override" && cur == "default") cur = "";
        if (id == "appearance.font_override" && cur == "theme default") cur = "";
        if (id == "appearance.font_size" && cur == "theme default") cur = "0";
        if (id == "search.default_filter" && cur == "none") cur = "";
        // Remove trailing " px", " ms", " MB", " pt", "%"
        for (std::string_view suf : {" px", " ms", " MB", " pt", "%"}) {
            if (cur.size() > suf.size() && cur.compare(cur.size() - suf.size(), suf.size(), suf) == 0) {
                cur.resize(cur.size() - suf.size());
                break;
            }
        }
        set_value(s, id, next_choice(cur, desc->choices));
    }
}

void SettingsCatalog::reset_single_to_default(AppSettings& s, std::string_view id) {
    const AppSettings def{};
    if (id == "integration.default_fm") {
        s.default_file_manager_per_user = def.default_file_manager_per_user;
        return;
    }
    const std::string def_val = format_value(def, id);
    if (!def_val.empty()) {
        std::string clean = def_val;
        if (id == "appearance.accent_override" && clean == "default") clean = "";
        if (id == "appearance.font_override" && clean == "theme default") clean = "";
        if (id == "appearance.font_size" && clean == "theme default") clean = "0";
        if (id == "search.default_filter" && clean == "none") clean = "";
        for (std::string_view suf : {" px", " ms", " MB", " pt", "%"}) {
            if (clean.size() > suf.size() && clean.compare(clean.size() - suf.size(), suf.size(), suf) == 0) {
                clean.resize(clean.size() - suf.size());
                break;
            }
        }
        set_value(s, id, clean);
    }
}

} // namespace expstrap::core
