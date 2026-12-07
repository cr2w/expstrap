#include "Expstrap/Core/SettingsCatalog.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <algorithm>
#include <unordered_map>

namespace expstrap::core {

namespace {

std::string lower_copy(std::string_view sv) {
    std::string o(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) {
        const char c = sv[i];
        o[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return o;
}

bool contains_ci(std::string_view hay, std::string_view needle) {
    if (needle.empty()) return true;
    return lower_copy(hay).find(lower_copy(needle)) != std::string::npos;
}

std::string next_choice(const std::string& cur, const std::vector<std::string>& opts) {
    if (opts.empty()) return cur;
    for (size_t i = 0; i < opts.size(); ++i) {
        if (opts[i] == cur) return opts[(i + 1) % opts.size()];
    }
    return opts.front();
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
        {"nav:duplicate_tab",     "Duplicate Tab",               "Ctrl+D",       "Ctrl+D"},
        {"edit:settings",         "Open Settings Window",        "Ctrl+,",       "Ctrl+,"},
        {"edit:multi_rename",     "Batch Multi-Rename (Regex)",  "Ctrl+Shift+R", "Ctrl+Shift+R"},
        {"edit:palette",          "Command Palette",             "Ctrl+K",       "Ctrl+K"},
        {"view:dual_pane",        "Toggle Dual-Pane Split",      "F3",           "F3"},
        {"view:quick_view",       "Quick View (Selected Item)",  "Space",        "Space"},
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
        const std::string key = lower_copy(kb.chord);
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
    const std::string low_folder = lower_copy(PathUtils::file_name(folder_path));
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
    const std::string norm = lower_copy(PathUtils::normalize_windows_path(folder_path));
    const auto it = overrides_.find(norm);
    if (it != overrides_.end()) return it->second;

    const std::string cat = detect_dominant_category(folder_path, entries);
    if (cat == "__images__") return images_tpl_;
    if (cat == "__code__")   return code_tpl_;
    if (cat == "__music__")  return music_tpl_;
    return default_tpl_;
}

void FolderTemplateRegistry::set_folder_override(std::string_view folder_path, const FolderViewTemplate& tpl) {
    const std::string norm = lower_copy(PathUtils::normalize_windows_path(folder_path));
    FolderViewTemplate copy = tpl;
    copy.folder_key = norm;
    overrides_[norm] = std::move(copy);
}

void FolderTemplateRegistry::reset_folder_override(std::string_view folder_path) {
    overrides_.erase(lower_copy(PathUtils::normalize_windows_path(folder_path)));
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
        if (!t.folder_key.empty()) overrides_[lower_copy(t.folder_key)] = std::move(t);
    }
    return true;
}

// ---------------------------------------------------------------------------
// SettingsCatalog (≥ 72 settings across all 12 sections §2.2)
// ---------------------------------------------------------------------------

std::vector<std::string> SettingsCatalog::sections() {
    return {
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
        {"general.startup_behavior",    "General", "Startup Behavior",              "Open Home page, restore tabs, or open default folder", SettingControlKind::Choice, {"open-home", "restore-tabs", "default-folder"}},
        {"general.restore_session",     "General", "Restore Last Session",          "Reopen previous tabs and split-pane state on launch", SettingControlKind::Toggle, {}},
        {"general.single_instance",     "General", "Single-Instance Mode",          "Reuse existing expstrap window when opening external folders", SettingControlKind::Toggle, {}},
        {"general.default_folder",      "General", "Default Start Folder",          "Folder opened for new windows or tabs", SettingControlKind::Choice, {"shell:Home", "shell:Downloads", "C:\\"}},
        {"general.startup_splash",      "General", "Show Startup Banner",           "Show cold-start timing badge in status bar", SettingControlKind::Toggle, {}},

        // 2. Appearance (18)
        {"appearance.theme",            "Appearance", "Active Theme",               "Hand-crafted palette, typography, and surface styling", SettingControlKind::Choice, {"ember", "deep-sea", "paper", "terminal", "windows-xp", "windows-98", "windows-7-aero", "macos-classic", "nord", "gruvbox-dark", "catppuccin-mocha", "solarized-dark", "tokyonight", "amoled"}},
        {"appearance.density",          "Appearance", "UI Density Preset",          "Row, tab, and menu vertical spacing", SettingControlKind::Choice, {"compact", "cozy", "spacious"}},
        {"appearance.chrome_spacing",   "Appearance", "Custom Title Chrome Spacing","Borderless window caption button spacing", SettingControlKind::Choice, {"compact", "relaxed"}},
        {"appearance.tab_width",        "Appearance", "Tab Strip Width Mode",       "Full-width labeled tabs vs compact icon-only tabs", SettingControlKind::Choice, {"full", "icon-only"}},
        {"appearance.tab_position",     "Appearance", "Tab Strip Position",         "Dock tabs at top, bottom, or left rail", SettingControlKind::Choice, {"top", "bottom", "left"}},
        {"appearance.sidebar_position", "Appearance", "Sidebar Dock Side",          "Place folder tree on left or right side", SettingControlKind::Choice, {"left", "right"}},
        {"appearance.sidebar_width",    "Appearance", "Sidebar Width (px)",         "Width of collapsible left/right navigation pane", SettingControlKind::Number, {"180", "225", "270", "320"}},
        {"appearance.preview_position", "Appearance", "Preview Pane Position",      "Dock live preview on right or bottom", SettingControlKind::Choice, {"right", "bottom"}},
        {"appearance.preview_width",    "Appearance", "Preview Pane Width (px)",    "Width of the live preview inspector", SettingControlKind::Number, {"250", "295", "360", "420"}},
        {"appearance.icon_set",         "Appearance", "Icon Set Style",             "Shell system icons, Fluent vector, or Minimal monochrome", SettingControlKind::Choice, {"system", "fluent", "minimal"}},
        {"appearance.backdrop",         "Appearance", "Window Backdrop Material",   "DWM solid surface, Windows 11 Mica, or Acrylic translucency", SettingControlKind::Choice, {"solid", "mica", "acrylic"}},
        {"appearance.show_sidebar",     "Appearance", "Show Navigation Sidebar",    "Display Pinned, Quick Access, Drives, and Remote tree", SettingControlKind::Toggle, {}},
        {"appearance.show_toolbar",     "Appearance", "Show Customizable Toolbar",  "Display command toolbar above file view", SettingControlKind::Toggle, {}},
        {"appearance.toolbar_labels",   "Appearance", "Toolbar Button Style",       "Show icon + text label or compact icon-only buttons", SettingControlKind::Choice, {"icon-text", "icon-only"}},
        {"appearance.show_status_bar",  "Appearance", "Show Status Bar",            "Display item counts, selection size, and free disk space", SettingControlKind::Toggle, {}},
        {"appearance.animations",       "Appearance", "Enable UI Animations",       "Smooth hover/submenu transitions (turn off for reduced motion)", SettingControlKind::Toggle, {}},
        {"appearance.scanlines",        "Appearance", "CRT Terminal Scanlines",     "Overlay subtle phosphor scanlines in terminal theme (OFF by default)", SettingControlKind::Toggle, {}},
        {"appearance.blinking_cursor",  "Appearance", "Blinking Address Cursor",    "Blink text caret in address bar, search, and terminal theme", SettingControlKind::Toggle, {}},

        // 3. Behavior (12)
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
        {"behavior.middle_quick_view",  "Behavior", "Middle-Click Opens Quick View","Middle-click any image, video, audio, or text/LRC file for floating Quick View", SettingControlKind::Toggle, {}},
        {"behavior.space_quick_view",   "Behavior", "Spacebar Opens Quick View",    "Toggle floating Quick View overlay with Spacebar", SettingControlKind::Toggle, {}},

        // 4. File operations (5)
        {"fileops.conflict_policy",     "File operations", "Default Conflict Resolution", "Action when destination file already exists", SettingControlKind::Choice, {"keep-both", "replace", "skip"}},
        {"fileops.copy_on_drag",        "File operations", "Copy by Default on Drag",     "Copy instead of move when dragging on same drive", SettingControlKind::Toggle, {}},
        {"fileops.undo_limit",          "File operations", "Undo History Depth",          "Maximum Ctrl+Z / Multi-Rename operations kept in memory", SettingControlKind::Number, {"20", "50", "100", "250"}},
        {"fileops.verify_checksum",     "File operations", "Verify SHA-256 After Copy",   "Compute post-copy integrity hash on critical transfers", SettingControlKind::Toggle, {}},
        {"fileops.auto_templates",      "File operations", "Auto-Detect Folder Templates","Switch Pictures to Grid and Code/Music folders to tailored columns", SettingControlKind::Toggle, {}},

        // 5. Context menu (5)
        {"menu.native_shell",           "Context menu", "Show Native Shell Extensions", "Include 7-Zip, Git, TortoiseSVN, and Windows Shell verbs", SettingControlKind::Toggle, {}},
        {"menu.out_of_proc",            "Context menu", "Run Shell Extensions Out of Process (Recommended)", "Sandbox third-party shell extensions inside expstrap-thumbsvc.exe", SettingControlKind::Toggle, {}},
        {"menu.submenu_mode",           "Context menu", "Submenu Expansion Trigger",    "Expand 7-Zip / Git cascading submenus on hover+click or click only", SettingControlKind::Choice, {"hover-and-click", "click-only"}},
        {"menu.submenu_delay",          "Context menu", "Submenu Hover Delay (ms)",     "Hover dwell before cascading submenu opens", SettingControlKind::Number, {"100", "150", "250", "400"}},
        {"menu.show_icons",             "Context menu", "Show Context Menu Icons",      "Render extracted shell bitmaps and Fluent glyphs", SettingControlKind::Toggle, {}},

        // 6. Preview (10)
        {"preview.enabled",             "Preview", "Enable Side Preview Pane",       "Show live file inspector on right/bottom of window", SettingControlKind::Toggle, {}},
        {"preview.size_limit_mb",       "Preview", "Max Preview File Size (MB)",     "Skip full-buffer loads above this size threshold", SettingControlKind::Number, {"4", "16", "64", "128"}},
        {"preview.images",              "Preview", "Preview Images (Zoom & Pan)",    "Decode PNG, JPEG, WebP, GIF, BMP, ICO, TIFF", SettingControlKind::Toggle, {}},
        {"preview.text_lrc",            "Preview", "Preview Text, Code & .lrc Lyrics","Direct byte reader for .lrc, source code, and UTF-8/UTF-16 logs (bypasses shell extensions)", SettingControlKind::Toggle, {}},
        {"preview.video",               "Preview", "Preview Video Frame & Scrubber", "Out-of-proc MP4/MKV/WebM frame + animated timeline scrubber", SettingControlKind::Toggle, {}},
        {"preview.audio",               "Preview", "Preview Audio Waveform & Tags",  "Render 48-bar amplitude envelope and PCM/ID3 metadata", SettingControlKind::Toggle, {}},
        {"preview.pdf",                 "Preview", "Preview PDF Documents",          "Render PDF metadata and page thumbnails out-of-process", SettingControlKind::Toggle, {}},
        {"preview.fonts",               "Preview", "Preview Font Specimens",         "Show pangram specimen for .ttf / .otf fonts", SettingControlKind::Toggle, {}},
        {"preview.archives",            "Preview", "Preview Archive Contents",       "Inspect .zip, .7z, .tar, .tar.gz, and .rar tables of contents", SettingControlKind::Toggle, {}},
        {"preview.out_of_proc",         "Preview", "Out-of-Proc Preview Worker (Recommended)", "Isolate all WIC/codec/PDF/shell thumbnail calls in expstrap-thumbsvc.exe", SettingControlKind::Toggle, {}},

        // 7. Search (4)
        {"search.use_index",            "Search", "Use Windows Search Index",        "Query SystemIndex OLE DB before falling back to background scan", SettingControlKind::Toggle, {}},
        {"search.scope",                "Search", "Default Search Scope",            "Search current directory only or recursive subfolders", SettingControlKind::Choice, {"subfolders", "current"}},
        {"search.max_results",          "Search", "Max Search Results",              "Cap result rows for instant UI responsiveness", SettingControlKind::Number, {"500", "1500", "5000", "10000"}},
        {"search.tree_expand",          "Search", "Auto-Expand Sidebar Tree",        "Highlight active folder branch in sidebar", SettingControlKind::Toggle, {}},

        // 8. Performance (5)
        {"perf.thumb_cache_mb",         "Performance", "Thumbnail Disk Cache Cap (MB)","Maximum disk space under cache/thumbs/", SettingControlKind::Number, {"64", "256", "512", "1024"}},
        {"perf.thumb_pregen",           "Performance", "Background Thumbnail Pre-Generation","Pre-decode visible viewport thumbnails asynchronously", SettingControlKind::Toggle, {}},
        {"perf.folder_thumbs",          "Performance", "Composite Folder Thumbnails",  "Render 2x2 media preview mosaic on folders", SettingControlKind::Toggle, {}},
        {"perf.cache_location",         "Performance", "Cache Storage Location",       "Portable expstrap/data/cache vs %LOCALAPPDATA%\\expstrap", SettingControlKind::Choice, {"portable", "localappdata"}},
        {"perf.startup_prewarm",        "Performance", "Pre-Warm DirectWrite & Drives","Warm font cache and drive info during startup", SettingControlKind::Toggle, {}},

        // 9. Plugins (3)
        {"plugins.enabled",             "Plugins", "Enable Native C-ABI Plugins",    "Load plugins from expstrap/data/plugins/", SettingControlKind::Toggle, {}},
        {"plugins.dev_mode",            "Plugins", "Plugin Developer Mode",          "Log per-call plugin timings and reload diagnostics", SettingControlKind::Toggle, {}},
        {"plugins.timeout_ms",          "Plugins", "Plugin Menu Timeout (ms)",       "Quarantine plugins exceeding this budget", SettingControlKind::Number, {"15", "30", "50", "100"}},

        // 10. Integration (8)
        {"integration.default_fm",      "Integration", "Set expstrap as Default File Manager (Per-User)", "Register HKCU Directory\\shell, Folder\\shell & Win+E handler (reversible, no admin)", SettingControlKind::Toggle, {}},
        {"integration.win_e",           "Integration", "Replace Win+E Shortcut",      "Open expstrap on Win+E via native Windows HKCU OpenNewWindow CLSID + optional tray hook", SettingControlKind::Toggle, {}},
        {"integration.double_click",    "Integration", "Open Folders & Drives in expstrap", "Redirect folder/drive double-click & shell open verbs to expstrap (HKCU)", SettingControlKind::Toggle, {}},
        {"integration.context_verb",    "Integration", "Add 'Open in expstrap' Shell Verb","Add context menu entry on Windows folders & drives", SettingControlKind::Toggle, {}},
        {"integration.system_ifeo",     "Integration", "Redirect explorer.exe Launches (IFEO, Admin)", "Intercept direct explorer.exe <folder> invocations via safe --ifeo-shim (prompts UAC)", SettingControlKind::Toggle, {}},
        {"integration.tray_mode",       "Integration", "Persistent System Tray Icon", "Keep lightweight tray icon alive for instant background summon", SettingControlKind::Toggle, {}},
        {"integration.always_on_top",   "Integration", "Always on Top Window",        "Pin expstrap above normal desktop windows", SettingControlKind::Toggle, {}},
        {"integration.global_hotkey",   "Integration", "Enable Win+Shift+E Summon",   "Register secondary global summon hotkey", SettingControlKind::Toggle, {}},

        // 11. Advanced (5)
        {"advanced.out_of_proc_guard",  "Advanced", "Run Shell Extensions Out of Process (Safety Lock)", "Master isolation toggle — turning OFF shows native crash risk warning", SettingControlKind::Toggle, {}},
        {"advanced.logging",            "Advanced", "Enable Rotating Diagnostic Log", "Write structured JSON logs to expstrap/data/logs/expstrap.log", SettingControlKind::Toggle, {}},
        {"advanced.log_level",          "Advanced", "Diagnostic Log Verbosity",       "Minimum severity recorded to disk", SettingControlKind::Choice, {"DEBUG", "INFO", "WARN", "ERROR"}},
        {"advanced.customize_mode",     "Advanced", "Interactive Customize Mode Overlay","Highlight clickable UI zones to tweak colors, fonts, and density inline", SettingControlKind::Toggle, {}},
        {"advanced.dual_pane",          "Advanced", "Dual-Pane Split View Active",    "Show side-by-side commander panes (F3)", SettingControlKind::Toggle, {}},

        // 12. About (2)
        {"about.version",               "About", "expstrap Version",                 "0.0.2 (Portable x64 + ARM64)", SettingControlKind::Action, {}},
        {"about.license",               "About", "Open-Source License",              "MIT License — Copyright (c) 2026 cr2w (Zero Telemetry)", SettingControlKind::Action, {}},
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
        } else if (section_filter.empty() || d.section == section_filter) {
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
    if (id == "appearance.show_toolbar")     return yn(s.show_toolbar);
    if (id == "appearance.toolbar_labels")   return s.toolbar_label_mode;
    if (id == "appearance.show_status_bar")  return yn(s.show_status_bar);
    if (id == "appearance.animations")       return yn(s.animations_enabled);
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
    if (id == "behavior.middle_quick_view")  return yn(s.middle_click_quick_view);
    if (id == "behavior.space_quick_view")   return yn(s.spacebar_quick_view);

    if (id == "fileops.conflict_policy")     return s.default_conflict_policy;
    if (id == "fileops.copy_on_drag")        return yn(s.copy_on_drag_same_drive);
    if (id == "fileops.undo_limit")          return std::to_string(s.undo_history_limit);
    if (id == "fileops.verify_checksum")     return yn(s.verify_copy_checksum);
    if (id == "fileops.auto_templates")      return yn(s.auto_apply_folder_templates);

    if (id == "menu.native_shell")           return yn(s.enable_native_shell_menu);
    if (id == "menu.out_of_proc" || id == "advanced.out_of_proc_guard")
        return s.run_shell_extensions_out_of_proc ? "ON (Safe)" : "OFF (Warning: In-Proc!)";
    if (id == "menu.submenu_mode")           return s.submenu_open_mode;
    if (id == "menu.submenu_delay")          return std::to_string(s.submenu_hover_delay_ms) + " ms";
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

    if (id == "search.use_index")            return yn(s.use_windows_search_index);
    if (id == "search.scope")                return s.default_search_scope;
    if (id == "search.max_results")          return std::to_string(s.search_max_results);
    if (id == "search.tree_expand")          return yn(s.tree_auto_expand);

    if (id == "perf.thumb_cache_mb")         return std::to_string(s.thumbnail_cache_size_mb) + " MB";
    if (id == "perf.thumb_pregen")           return yn(s.thumbnail_pregeneration);
    if (id == "perf.folder_thumbs")          return yn(s.folder_composite_thumbnails);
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
    if (id == "integration.global_hotkey")   return yn(s.enable_global_hotkey);

    if (id == "advanced.logging")            return yn(s.logging_enabled);
    if (id == "advanced.log_level")          return s.log_level;
    if (id == "advanced.customize_mode")     return yn(s.customize_mode_overlay);
    if (id == "advanced.dual_pane")          return yn(s.dual_pane);

    if (id == "about.version")               return "0.0.2";
    if (id == "about.license")               return "MIT";
    return "";
}

void SettingsCatalog::cycle_or_toggle(AppSettings& s, std::string_view id) {
    const SettingDescriptor* desc = nullptr;
    for (const auto& d : all_descriptors()) {
        if (d.id == id) { desc = &d; break; }
    }
    if (!desc) return;

    if (id == "general.startup_behavior") s.startup_behavior = next_choice(s.startup_behavior, desc->choices);
    else if (id == "general.restore_session") s.restore_last_session = !s.restore_last_session;
    else if (id == "general.single_instance") s.single_instance = !s.single_instance;
    else if (id == "general.default_folder") s.default_start_folder = next_choice(s.default_start_folder, desc->choices);
    else if (id == "general.startup_splash") s.startup_splash = !s.startup_splash;

    else if (id == "appearance.theme") s.theme_id = next_choice(s.theme_id, desc->choices);
    else if (id == "appearance.density") s.density = next_choice(s.density, desc->choices);
    else if (id == "appearance.chrome_spacing") s.chrome_spacing = next_choice(s.chrome_spacing, desc->choices);
    else if (id == "appearance.tab_width") s.tab_width_mode = next_choice(s.tab_width_mode, desc->choices);
    else if (id == "appearance.tab_position") s.tab_position = next_choice(s.tab_position, desc->choices);
    else if (id == "appearance.sidebar_position") s.sidebar_position = next_choice(s.sidebar_position, desc->choices);
    else if (id == "appearance.sidebar_width") s.sidebar_width_px = std::atoi(next_choice(std::to_string(s.sidebar_width_px), desc->choices).c_str());
    else if (id == "appearance.preview_position") s.preview_position = next_choice(s.preview_position, desc->choices);
    else if (id == "appearance.preview_width") s.preview_width_px = std::atoi(next_choice(std::to_string(s.preview_width_px), desc->choices).c_str());
    else if (id == "appearance.icon_set") s.icon_set = next_choice(s.icon_set, desc->choices);
    else if (id == "appearance.backdrop") s.backdrop_mode = next_choice(s.backdrop_mode, desc->choices);
    else if (id == "appearance.show_sidebar") s.show_sidebar = !s.show_sidebar;
    else if (id == "appearance.show_toolbar") s.show_toolbar = !s.show_toolbar;
    else if (id == "appearance.toolbar_labels") s.toolbar_label_mode = next_choice(s.toolbar_label_mode, desc->choices);
    else if (id == "appearance.show_status_bar") s.show_status_bar = !s.show_status_bar;
    else if (id == "appearance.animations") s.animations_enabled = !s.animations_enabled;
    else if (id == "appearance.scanlines") s.terminal_scanlines = !s.terminal_scanlines;
    else if (id == "appearance.blinking_cursor") s.terminal_blinking_cursor = !s.terminal_blinking_cursor;

    else if (id == "behavior.folders_first") s.folders_first = !s.folders_first;
    else if (id == "behavior.show_hidden") s.show_hidden_files = !s.show_hidden_files;
    else if (id == "behavior.show_system") s.show_system_files = !s.show_system_files;
    else if (id == "behavior.show_extensions") s.show_file_extensions = !s.show_file_extensions;
    else if (id == "behavior.full_path_title") s.show_full_path_in_title = !s.show_full_path_in_title;
    else if (id == "behavior.single_click_open") s.single_click_to_open = !s.single_click_to_open;
    else if (id == "behavior.backspace_up") s.backspace_goes_up = !s.backspace_goes_up;
    else if (id == "behavior.recycle_bin") s.delete_to_recycle_bin = !s.delete_to_recycle_bin;
    else if (id == "behavior.confirm_perm_del") s.ask_before_permanent_delete = !s.ask_before_permanent_delete;
    else if (id == "behavior.multi_del_thresh") s.multi_delete_confirm_threshold = std::atoi(next_choice(std::to_string(s.multi_delete_confirm_threshold), desc->choices).c_str());
    else if (id == "behavior.middle_quick_view") s.middle_click_quick_view = !s.middle_click_quick_view;
    else if (id == "behavior.space_quick_view") s.spacebar_quick_view = !s.spacebar_quick_view;

    else if (id == "fileops.conflict_policy") s.default_conflict_policy = next_choice(s.default_conflict_policy, desc->choices);
    else if (id == "fileops.copy_on_drag") s.copy_on_drag_same_drive = !s.copy_on_drag_same_drive;
    else if (id == "fileops.undo_limit") s.undo_history_limit = std::atoi(next_choice(std::to_string(s.undo_history_limit), desc->choices).c_str());
    else if (id == "fileops.verify_checksum") s.verify_copy_checksum = !s.verify_copy_checksum;
    else if (id == "fileops.auto_templates") s.auto_apply_folder_templates = !s.auto_apply_folder_templates;

    else if (id == "menu.native_shell") s.enable_native_shell_menu = !s.enable_native_shell_menu;
    else if (id == "menu.out_of_proc" || id == "advanced.out_of_proc_guard") s.run_shell_extensions_out_of_proc = !s.run_shell_extensions_out_of_proc;
    else if (id == "menu.submenu_mode") s.submenu_open_mode = next_choice(s.submenu_open_mode, desc->choices);
    else if (id == "menu.submenu_delay") s.submenu_hover_delay_ms = std::atoi(next_choice(std::to_string(s.submenu_hover_delay_ms), desc->choices).c_str());
    else if (id == "menu.show_icons") s.show_shell_menu_icons = !s.show_shell_menu_icons;

    else if (id == "preview.enabled") s.show_preview_pane = !s.show_preview_pane;
    else if (id == "preview.size_limit_mb") s.preview_size_limit_mb = std::atoi(next_choice(std::to_string(s.preview_size_limit_mb), desc->choices).c_str());
    else if (id == "preview.images") s.preview_images = !s.preview_images;
    else if (id == "preview.text_lrc") s.preview_text_and_lrc = !s.preview_text_and_lrc;
    else if (id == "preview.video") s.preview_video = !s.preview_video;
    else if (id == "preview.audio") s.preview_audio_waveform = !s.preview_audio_waveform;
    else if (id == "preview.pdf") s.preview_pdf = !s.preview_pdf;
    else if (id == "preview.fonts") s.preview_fonts = !s.preview_fonts;
    else if (id == "preview.archives") s.preview_archives = !s.preview_archives;
    else if (id == "preview.out_of_proc") s.out_of_proc_preview_service = !s.out_of_proc_preview_service;

    else if (id == "search.use_index") s.use_windows_search_index = !s.use_windows_search_index;
    else if (id == "search.scope") s.default_search_scope = next_choice(s.default_search_scope, desc->choices);
    else if (id == "search.max_results") s.search_max_results = std::atoi(next_choice(std::to_string(s.search_max_results), desc->choices).c_str());
    else if (id == "search.tree_expand") s.tree_auto_expand = !s.tree_auto_expand;

    else if (id == "perf.thumb_cache_mb") s.thumbnail_cache_size_mb = std::atoi(next_choice(std::to_string(s.thumbnail_cache_size_mb), desc->choices).c_str());
    else if (id == "perf.thumb_pregen") s.thumbnail_pregeneration = !s.thumbnail_pregeneration;
    else if (id == "perf.folder_thumbs") s.folder_composite_thumbnails = !s.folder_composite_thumbnails;
    else if (id == "perf.cache_location") s.cache_location_mode = next_choice(s.cache_location_mode, desc->choices);
    else if (id == "perf.startup_prewarm") s.startup_prewarm = !s.startup_prewarm;

    else if (id == "plugins.enabled") s.plugins_enabled = !s.plugins_enabled;
    else if (id == "plugins.dev_mode") s.plugin_developer_mode = !s.plugin_developer_mode;
    else if (id == "plugins.timeout_ms") s.plugin_timeout_ms = std::atoi(next_choice(std::to_string(s.plugin_timeout_ms), desc->choices).c_str());

    else if (id == "integration.default_fm") {
        s.default_file_manager_per_user = !s.default_file_manager_per_user;
        s.replace_folder_double_click   = s.default_file_manager_per_user;
        s.add_folder_context_verb       = s.default_file_manager_per_user;
        s.intercept_win_e_hotkey        = s.default_file_manager_per_user;
    }
    else if (id == "integration.win_e") s.intercept_win_e_hotkey = !s.intercept_win_e_hotkey;
    else if (id == "integration.double_click") s.replace_folder_double_click = !s.replace_folder_double_click;
    else if (id == "integration.context_verb") s.add_folder_context_verb = !s.add_folder_context_verb;
    else if (id == "integration.system_ifeo") s.system_ifeo_redirect = !s.system_ifeo_redirect;
    else if (id == "integration.tray_mode") s.background_tray_mode = !s.background_tray_mode;
    else if (id == "integration.always_on_top") s.always_on_top = !s.always_on_top;
    else if (id == "integration.global_hotkey") s.enable_global_hotkey = !s.enable_global_hotkey;

    else if (id == "advanced.logging") s.logging_enabled = !s.logging_enabled;
    else if (id == "advanced.log_level") s.log_level = next_choice(s.log_level, desc->choices);
    else if (id == "advanced.customize_mode") s.customize_mode_overlay = !s.customize_mode_overlay;
    else if (id == "advanced.dual_pane") s.dual_pane = !s.dual_pane;
}

void SettingsCatalog::reset_single_to_default(AppSettings& s, std::string_view id) {
    const AppSettings def{};
    if (id == "general.startup_behavior") s.startup_behavior = def.startup_behavior;
    else if (id == "general.restore_session") s.restore_last_session = def.restore_last_session;
    else if (id == "general.single_instance") s.single_instance = def.single_instance;
    else if (id == "general.default_folder") s.default_start_folder = def.default_start_folder;
    else if (id == "general.startup_splash") s.startup_splash = def.startup_splash;
    else if (id == "appearance.theme") s.theme_id = def.theme_id;
    else if (id == "appearance.density") s.density = def.density;
    else if (id == "appearance.chrome_spacing") s.chrome_spacing = def.chrome_spacing;
    else if (id == "appearance.tab_width") s.tab_width_mode = def.tab_width_mode;
    else if (id == "appearance.tab_position") s.tab_position = def.tab_position;
    else if (id == "appearance.sidebar_position") s.sidebar_position = def.sidebar_position;
    else if (id == "appearance.sidebar_width") s.sidebar_width_px = def.sidebar_width_px;
    else if (id == "appearance.preview_position") s.preview_position = def.preview_position;
    else if (id == "appearance.preview_width") s.preview_width_px = def.preview_width_px;
    else if (id == "appearance.icon_set") s.icon_set = def.icon_set;
    else if (id == "appearance.backdrop") s.backdrop_mode = def.backdrop_mode;
    else if (id == "appearance.show_sidebar") s.show_sidebar = def.show_sidebar;
    else if (id == "appearance.show_toolbar") s.show_toolbar = def.show_toolbar;
    else if (id == "appearance.toolbar_labels") s.toolbar_label_mode = def.toolbar_label_mode;
    else if (id == "appearance.show_status_bar") s.show_status_bar = def.show_status_bar;
    else if (id == "appearance.animations") s.animations_enabled = def.animations_enabled;
    else if (id == "appearance.scanlines") s.terminal_scanlines = def.terminal_scanlines;
    else if (id == "appearance.blinking_cursor") s.terminal_blinking_cursor = def.terminal_blinking_cursor;
    else if (id == "behavior.folders_first") s.folders_first = def.folders_first;
    else if (id == "behavior.show_hidden") s.show_hidden_files = def.show_hidden_files;
    else if (id == "behavior.show_system") s.show_system_files = def.show_system_files;
    else if (id == "behavior.show_extensions") s.show_file_extensions = def.show_file_extensions;
    else if (id == "behavior.full_path_title") s.show_full_path_in_title = def.show_full_path_in_title;
    else if (id == "behavior.single_click_open") s.single_click_to_open = def.single_click_to_open;
    else if (id == "behavior.backspace_up") s.backspace_goes_up = def.backspace_goes_up;
    else if (id == "behavior.recycle_bin") s.delete_to_recycle_bin = def.delete_to_recycle_bin;
    else if (id == "behavior.confirm_perm_del") s.ask_before_permanent_delete = def.ask_before_permanent_delete;
    else if (id == "behavior.multi_del_thresh") s.multi_delete_confirm_threshold = def.multi_delete_confirm_threshold;
    else if (id == "behavior.middle_quick_view") s.middle_click_quick_view = def.middle_click_quick_view;
    else if (id == "behavior.space_quick_view") s.spacebar_quick_view = def.spacebar_quick_view;
    else if (id == "fileops.conflict_policy") s.default_conflict_policy = def.default_conflict_policy;
    else if (id == "fileops.copy_on_drag") s.copy_on_drag_same_drive = def.copy_on_drag_same_drive;
    else if (id == "fileops.undo_limit") s.undo_history_limit = def.undo_history_limit;
    else if (id == "fileops.verify_checksum") s.verify_copy_checksum = def.verify_copy_checksum;
    else if (id == "fileops.auto_templates") s.auto_apply_folder_templates = def.auto_apply_folder_templates;
    else if (id == "menu.native_shell") s.enable_native_shell_menu = def.enable_native_shell_menu;
    else if (id == "menu.out_of_proc" || id == "advanced.out_of_proc_guard") s.run_shell_extensions_out_of_proc = def.run_shell_extensions_out_of_proc;
    else if (id == "menu.submenu_mode") s.submenu_open_mode = def.submenu_open_mode;
    else if (id == "menu.submenu_delay") s.submenu_hover_delay_ms = def.submenu_hover_delay_ms;
    else if (id == "menu.show_icons") s.show_shell_menu_icons = def.show_shell_menu_icons;
    else if (id == "preview.enabled") s.show_preview_pane = def.show_preview_pane;
    else if (id == "preview.size_limit_mb") s.preview_size_limit_mb = def.preview_size_limit_mb;
    else if (id == "preview.images") s.preview_images = def.preview_images;
    else if (id == "preview.text_lrc") s.preview_text_and_lrc = def.preview_text_and_lrc;
    else if (id == "preview.video") s.preview_video = def.preview_video;
    else if (id == "preview.audio") s.preview_audio_waveform = def.preview_audio_waveform;
    else if (id == "preview.pdf") s.preview_pdf = def.preview_pdf;
    else if (id == "preview.fonts") s.preview_fonts = def.preview_fonts;
    else if (id == "preview.archives") s.preview_archives = def.preview_archives;
    else if (id == "preview.out_of_proc") s.out_of_proc_preview_service = def.out_of_proc_preview_service;
    else if (id == "search.use_index") s.use_windows_search_index = def.use_windows_search_index;
    else if (id == "search.scope") s.default_search_scope = def.default_search_scope;
    else if (id == "search.max_results") s.search_max_results = def.search_max_results;
    else if (id == "search.tree_expand") s.tree_auto_expand = def.tree_auto_expand;
    else if (id == "perf.thumb_cache_mb") s.thumbnail_cache_size_mb = def.thumbnail_cache_size_mb;
    else if (id == "perf.thumb_pregen") s.thumbnail_pregeneration = def.thumbnail_pregeneration;
    else if (id == "perf.folder_thumbs") s.folder_composite_thumbnails = def.folder_composite_thumbnails;
    else if (id == "perf.cache_location") s.cache_location_mode = def.cache_location_mode;
    else if (id == "perf.startup_prewarm") s.startup_prewarm = def.startup_prewarm;
    else if (id == "plugins.enabled") s.plugins_enabled = def.plugins_enabled;
    else if (id == "plugins.dev_mode") s.plugin_developer_mode = def.plugin_developer_mode;
    else if (id == "plugins.timeout_ms") s.plugin_timeout_ms = def.plugin_timeout_ms;
    else if (id == "integration.default_fm") s.default_file_manager_per_user = def.default_file_manager_per_user;
    else if (id == "integration.win_e") s.intercept_win_e_hotkey = def.intercept_win_e_hotkey;
    else if (id == "integration.double_click") s.replace_folder_double_click = def.replace_folder_double_click;
    else if (id == "integration.context_verb") s.add_folder_context_verb = def.add_folder_context_verb;
    else if (id == "integration.system_ifeo") s.system_ifeo_redirect = def.system_ifeo_redirect;
    else if (id == "integration.tray_mode") s.background_tray_mode = def.background_tray_mode;
    else if (id == "integration.always_on_top") s.always_on_top = def.always_on_top;
    else if (id == "integration.global_hotkey") s.enable_global_hotkey = def.enable_global_hotkey;
    else if (id == "advanced.logging") s.logging_enabled = def.logging_enabled;
    else if (id == "advanced.log_level") s.log_level = def.log_level;
    else if (id == "advanced.customize_mode") s.customize_mode_overlay = def.customize_mode_overlay;
    else if (id == "advanced.dual_pane") s.dual_pane = def.dual_pane;
}

} // namespace expstrap::core
