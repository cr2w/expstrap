#pragma once
/// @file FileModel.hpp
/// @brief File entry representation, view modes, column config, sorting, virtualized viewport math, and search query parser.

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core {

enum class ViewMode {
    Details = 0,
    List    = 1,
    Grid    = 2,
    Tiles   = 3
};

enum class BuiltinColumn {
    Name       = 0,
    Size       = 1,
    Type       = 2,
    Modified   = 3,
    Created    = 4,
    Attributes = 5,
    Extension  = 6,
    Path       = 7
};

struct ColumnState {
    std::string id; // "name", "size", "type", "modified", "created", "attributes", "extension", "path", or plugin col id
    std::string title;
    int width     = 140;
    bool visible  = true;
    bool right_aligned = false;

    static std::vector<ColumnState> default_columns();
};

struct FileEntry {
    std::string name;
    std::string full_path;
    std::string extension;       // lowercased ".txt"
    std::string type_label;      // "Folder", "PNG Image", "C++ Source", etc.
    uint64_t    size_bytes  = 0;
    uint64_t    size_on_disk_bytes = 0; // §3.9 cluster-rounded size on disk
    uint64_t    items_count = 0;        // §3.9 child item count for folders
    bool        folder_size_known = false;
    int64_t     modified_unix_sec = 0;
    int64_t     created_unix_sec  = 0;
    uint32_t    win32_attributes  = 0;
    bool        is_directory = false;
    bool        is_hidden    = false;
    bool        is_system    = false;
    bool        is_readonly  = false;
    std::string tag_color;       // §4.10 color label ("red", "orange", "yellow", "green", "blue", "purple")
    std::string tag_label;       // §4.10 custom tag text

    std::string display_name(bool show_extensions) const;
    std::string formatted_size() const;
    std::string formatted_size_on_disk() const;
    std::string formatted_items_count() const;
    std::string formatted_modified() const;
    std::string formatted_created() const;
    std::string formatted_attributes() const;
    static std::string classify_type(std::string_view ext_lower, bool is_dir);
    static std::string format_bytes(uint64_t bytes);
    static std::string format_timestamp(int64_t unix_sec);
};

struct SortSpec {
    std::string column_id = "name";
    bool ascending        = true;
    bool folders_first    = true;
};

class FileListEngine {
public:
    static void sort_entries(std::vector<FileEntry>& entries, const SortSpec& spec);

    struct ViewportSlice {
        size_t first_index = 0;
        size_t end_index   = 0; // exclusive
        float  first_row_offset_px = 0.0f;
        float  total_content_height_px = 0.0f;
        float  clamped_scroll_y_px = 0.0f;
    };

    /// @summary Clamp scroll offset strictly to `[0, max(0, total_content_height - viewport_height)]` (§2.2 zero overscroll jitter!).
    static float clamp_scroll_y(
        size_t total_items,
        float scroll_y_px,
        float viewport_height_px,
        float row_height_px,
        size_t columns_per_row = 1) noexcept;

    /// @summary O(1) virtualized slice computation for arbitrary item counts (10,000 - 1,000,000+).
    static ViewportSlice compute_virtual_slice(
        size_t total_items,
        float scroll_y_px,
        float viewport_height_px,
        float row_height_px,
        size_t columns_per_row = 1);
};

struct SearchQuery {
    std::string raw_query;
    std::string name_glob;
    std::string text_substring;
    std::vector<std::string> text_terms; // Every non-operator token (Unicode case-folded) must match
    std::string kind_filter; // "image", "code", "audio", "video", "archive", "folder", "file", "doc"
    std::string tag_filter;  // §4.10 tag/color filter (`tag:work` or `color:red`)
    std::optional<uint64_t> min_size_bytes;
    std::optional<uint64_t> max_size_bytes;
    std::optional<int64_t>  modified_after_unix;
    std::optional<int64_t>  modified_before_unix;

    static SearchQuery parse(std::string_view query_text, int64_t now_unix_sec = 0);
    bool matches(const FileEntry& entry) const;
    static bool matches_quick_filter(const FileEntry& entry, std::string_view filter_mode, std::string_view custom_glob = {});
};

struct CommandItem {
    std::string id;
    std::string title;
    std::string category;
    std::string shortcut;
};

struct ScoredCommand {
    CommandItem item;
    int score = 0;
};

class FuzzyMatcher {
public:
    /// @summary Return >0 fuzzy match score if `needle` subsequentially matches `haystack`, 0 otherwise.
    static int score(std::string_view needle, std::string_view haystack) noexcept;
    static std::vector<ScoredCommand> filter_and_rank(
        std::string_view query,
        const std::vector<CommandItem>& commands,
        size_t limit = 30);
};

} // namespace expstrap::core
