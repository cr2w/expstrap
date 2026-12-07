#pragma once
/// @file SidebarSchema.hpp
/// @brief Customizable Sidebar & Home layout (`expstrap/data/sidebar.json`),
///        Tags / Color Labels (`expstrap/data/tags.json`), Named Sessions (`expstrap/data/sessions.json`),
///        and Duplicate Finder + Lazy Folder Size / Checksum utilities.

#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/Json.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace expstrap::core {

struct SidebarItemSpec {
    std::string id;
    std::string label;
    std::string path;      // e.g. "shell:Home", "shell:Downloads", "C:\\Projects"
    std::string icon;      // e.g. "home", "download", "folder", "drive", "network", "star"
    std::string color_hex; // Optional custom tint hex (e.g. "#E07A3F")
    bool visible = true;
};

struct SidebarGroupSpec {
    std::string id;        // "pinned", "quick_access", "system", "network", or custom user group id
    std::string title;     // e.g. "Pinned", "System", "Network"
    bool collapsed = false;
    bool visible   = true;
    bool is_dynamic_drives  = false; // Populated with live mounted drives
    bool is_dynamic_network = false; // Populated with SFTP / network shares
    std::vector<SidebarItemSpec> items;
};

class SidebarConfig {
public:
    int schema_version = 1;
    std::vector<SidebarGroupSpec> groups;
    std::vector<SidebarItemSpec>  home_tiles; // Customizable Home quick-access tiles (§3.7)

    static SidebarConfig seeded_defaults();
    static bool from_json_string(std::string_view text, SidebarConfig& out, std::string* error_out = nullptr);
    std::string to_json_string(int indent = 2) const;

    void pin_folder(std::string_view path, std::string_view custom_label = "", std::string_view icon = "folder");
    void unpin_folder(std::string_view path);
    bool is_pinned(std::string_view path) const;
    void rename_item(std::string_view path, std::string_view new_label);
    bool move_item(std::string_view group_id, size_t from_idx, size_t to_idx);
    void toggle_group_collapsed(std::string_view group_id);
};

// ---------------------------------------------------------------------------
// File Tags & Color Labels (§4.10) — persisted in `expstrap/data/tags.json`
// ---------------------------------------------------------------------------

struct FileTagEntry {
    std::string label;     // e.g. "Work", "Urgent", "Archive", "Review"
    std::string color_hex; // e.g. "#EF4444", "#F59E0B", "#10B981", "#3B82F6", "#8B5CF6"
};

class TagDatabase {
public:
    struct PresetTag {
        std::string id;
        std::string label;
        std::string color_hex;
    };

    static std::vector<PresetTag> default_presets();

    void set_tag(std::string_view full_path, std::string_view label, std::string_view color_hex);
    void clear_tag(std::string_view full_path);
    bool try_get_tag(std::string_view full_path, FileTagEntry& out) const;
    void decorate_entries(std::vector<FileEntry>& entries) const;

    bool from_json_string(std::string_view text);
    std::string to_json_string(int indent = 2) const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, FileTagEntry> by_norm_path_;
};

// ---------------------------------------------------------------------------
// Named Tab & Split Sessions (§4.1 & §4.2) — persisted in `expstrap/data/sessions.json`
// ---------------------------------------------------------------------------

struct SavedTabSpec {
    std::string path;
    std::string custom_title;
    std::string group_name;
    std::string group_color_hex;
    bool pinned = false;
    ViewMode view_mode = ViewMode::Details;
    std::string active_filter = "all";
};

struct NamedSession {
    std::string name;
    bool dual_pane = false;
    std::string secondary_path;
    int active_tab_index = 0;
    std::vector<SavedTabSpec> tabs;
};

class SessionRegistry {
public:
    std::vector<NamedSession> sessions;
    NamedSession last_auto_session;

    void save_or_update(NamedSession session);
    bool remove_session(std::string_view name);
    const NamedSession* find(std::string_view name) const;

    bool from_json_string(std::string_view text);
    std::string to_json_string(int indent = 2) const;
};

// ---------------------------------------------------------------------------
// Folder Size Cache (§3.9) & Duplicate Finder / Checksums (§4.7 & §4.8)
// ---------------------------------------------------------------------------

struct FolderSizeSnapshot {
    uint64_t logical_bytes      = 0;
    uint64_t size_on_disk_bytes = 0;
    uint64_t file_count         = 0;
    uint64_t dir_count          = 0;
    int64_t  folder_mtime_epoch = 0;
};

class FolderSizeCache {
public:
    /// Compute recursive folder size synchronously (intended for background worker threads; supports cancellation).
    static FolderSizeSnapshot compute_recursive(
        const std::filesystem::path& dir,
        const std::function<bool()>& is_cancelled = nullptr);

    void put(std::string_view folder_path, const FolderSizeSnapshot& snap);
    bool try_get(std::string_view folder_path, int64_t expected_mtime, FolderSizeSnapshot& out) const;
    void invalidate(std::string_view folder_path);
    void clear();

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, FolderSizeSnapshot> cache_;
};

struct DuplicateGroup {
    uint64_t file_size = 0;
    std::string sha256_hex;
    std::vector<std::string> paths; // >= 2 identical files
};

struct ChecksumSet {
    std::string crc32_hex;
    std::string md5_hex;
    std::string sha256_hex;
};

class DuplicateAndHashTools {
public:
    /// Compute CRC32 + MD5 + SHA-256 in a single streaming pass over `file_path`.
    static bool compute_all_hashes(
        const std::filesystem::path& file_path,
        ChecksumSet& out,
        const std::function<bool()>& is_cancelled = nullptr);

    /// Two-stage duplicate scan: group by exact byte size -> 4 KB head+tail pre-hash -> full SHA-256.
    static std::vector<DuplicateGroup> find_duplicates(
        const std::filesystem::path& root_dir,
        bool recursive = true,
        const std::function<bool()>& is_cancelled = nullptr);
};

} // namespace expstrap::core
