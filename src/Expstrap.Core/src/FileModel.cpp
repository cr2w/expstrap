#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace expstrap::core {

namespace {

bool parse_byte_quantity(std::string_view sv, uint64_t& out_bytes) noexcept {
    if (sv.empty()) return false;
    size_t idx = 0;
    bool has_digit = false;
    while (idx < sv.size() && (std::isdigit(static_cast<unsigned char>(sv[idx])) || sv[idx] == '.')) {
        if (std::isdigit(static_cast<unsigned char>(sv[idx]))) has_digit = true;
        ++idx;
    }
    if (!has_digit) return false;
    const double val = std::strtod(std::string(sv.substr(0, idx)).c_str(), nullptr);
    const std::string unit = UnicodeText::case_fold_utf8(sv.substr(idx));
    uint64_t mult = 1;
    if (unit.empty() || unit == "b") mult = 1;
    else if (unit == "k" || unit == "kb" || unit == "kib") mult = 1024ull;
    else if (unit == "m" || unit == "mb" || unit == "mib") mult = 1024ull * 1024ull;
    else if (unit == "g" || unit == "gb" || unit == "gib") mult = 1024ull * 1024ull * 1024ull;
    else if (unit == "t" || unit == "tb" || unit == "tib") mult = 1024ull * 1024ull * 1024ull * 1024ull;
    else return false;

    out_bytes = static_cast<uint64_t>(val * static_cast<double>(mult));
    return true;
}

} // namespace

std::vector<ColumnState> ColumnState::default_columns() {
    return {
        {"name",         "Name",          280, true,  false},
        {"modified",     "Date Modified", 150, true,  false},
        {"type",         "Type",          135, true,  false},
        {"size",         "Size",          105, true,  true },
        {"items_count",  "Items",          75, false, true },
        {"size_on_disk", "Size on Disk",  110, false, true },
        {"created",      "Date Created",  150, false, false},
        {"attributes",   "Attributes",     90, false, false},
        {"extension",    "Extension",      80, false, false},
        {"tag",          "Tag",            95, false, false},
        {"path",         "Path",          260, false, false},
    };
}

std::string FileEntry::format_bytes(uint64_t bytes) {
    char buf[48];
    if (bytes < 1024ull) {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024ull * 1024ull) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024ull * 1024ull * 1024ull) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

std::string FileEntry::format_timestamp(int64_t unix_sec) {
    if (unix_sec <= 0) return "-";
    const std::time_t tt = static_cast<std::time_t>(unix_sec);
    std::tm tm_val{};
#if defined(_WIN32)
    localtime_s(&tm_val, &tt);
#else
    localtime_r(&tt, &tm_val);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm_val);
    return buf;
}

std::string FileEntry::display_name(bool show_extensions) const {
    if (show_extensions || is_directory || extension.empty()) {
        return name;
    }
    if (name.size() > extension.size()) {
        return name.substr(0, name.size() - extension.size());
    }
    return name;
}

std::string FileEntry::formatted_size() const {
    if (is_directory) {
        return folder_size_known ? format_bytes(size_bytes) : "\xE2\x80\x94"; // em-dash until lazily populated (§3.9)
    }
    return format_bytes(size_bytes);
}

std::string FileEntry::formatted_size_on_disk() const {
    if (is_directory && !folder_size_known) return "\xE2\x80\x94";
    const uint64_t disk = size_on_disk_bytes > 0
        ? size_on_disk_bytes
        : ((size_bytes == 0) ? 0ull : (((size_bytes + 4095ull) / 4096ull) * 4096ull));
    return format_bytes(disk);
}

std::string FileEntry::formatted_items_count() const {
    if (!is_directory) return "";
    return folder_size_known ? std::to_string(items_count) : "\xE2\x80\x94";
}

std::string FileEntry::formatted_modified() const {
    return format_timestamp(modified_unix_sec);
}

std::string FileEntry::formatted_created() const {
    return format_timestamp(created_unix_sec);
}

std::string FileEntry::formatted_attributes() const {
    std::string out;
    if (is_directory) out.push_back('D');
    if (is_readonly)  out.push_back('R');
    if (is_hidden)    out.push_back('H');
    if (is_system)    out.push_back('S');
    return out.empty() ? "-" : out;
}

std::string FileEntry::classify_type(std::string_view ext_lower, bool is_dir) {
    if (is_dir) return "File Folder";
    if (ext_lower.empty()) return "File";
    if (ext_lower == ".exe" || ext_lower == ".msi" || ext_lower == ".bat" || ext_lower == ".cmd") return "Application";
    if (ext_lower == ".dll" || ext_lower == ".sys") return "System Extension";
    if (ext_lower == ".png" || ext_lower == ".jpg" || ext_lower == ".jpeg" || ext_lower == ".gif" ||
        ext_lower == ".webp" || ext_lower == ".bmp" || ext_lower == ".ico" || ext_lower == ".svg" || ext_lower == ".tiff") {
        return "Image (" + std::string(ext_lower.substr(1)) + ")";
    }
    if (ext_lower == ".zip" || ext_lower == ".7z" || ext_lower == ".rar" || ext_lower == ".tar" || ext_lower == ".gz") {
        return "Compressed Archive";
    }
    if (ext_lower == ".txt" || ext_lower == ".log" || ext_lower == ".md" || ext_lower == ".ini" || ext_lower == ".lrc") return "Text Document";
    if (ext_lower == ".json" || ext_lower == ".xml" || ext_lower == ".yaml" || ext_lower == ".yml" || ext_lower == ".toml") {
        return "Configuration File";
    }
    if (ext_lower == ".cs" || ext_lower == ".cpp" || ext_lower == ".hpp" || ext_lower == ".c" || ext_lower == ".h" ||
        ext_lower == ".rs" || ext_lower == ".py" || ext_lower == ".js" || ext_lower == ".ts" || ext_lower == ".ps1") {
        return "Source Code (" + std::string(ext_lower.substr(1)) + ")";
    }
    if (ext_lower == ".mp3" || ext_lower == ".wav" || ext_lower == ".flac" || ext_lower == ".ogg" || ext_lower == ".m4a" || ext_lower == ".opus") return "Audio File";
    if (ext_lower == ".mp4" || ext_lower == ".mkv" || ext_lower == ".webm" || ext_lower == ".avi" || ext_lower == ".mov") return "Video File";
    if (ext_lower == ".pdf") return "PDF Document";
    if (ext_lower == ".ttf" || ext_lower == ".otf" || ext_lower == ".woff" || ext_lower == ".woff2") return "Font File";

    std::string up(ext_lower.substr(1));
    for (char& ch : up) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    }
    return up + " File";
}

void FileListEngine::sort_entries(std::vector<FileEntry>& entries, const SortSpec& spec) {
    std::sort(entries.begin(), entries.end(), [&](const FileEntry& a, const FileEntry& b) {
        if (spec.folders_first && a.is_directory != b.is_directory) {
            return a.is_directory > b.is_directory;
        }
        int cmp = 0;
        if (spec.column_id == "size") {
            if (a.size_bytes != b.size_bytes) cmp = (a.size_bytes < b.size_bytes) ? -1 : 1;
        } else if (spec.column_id == "size_on_disk") {
            if (a.size_on_disk_bytes != b.size_on_disk_bytes) cmp = (a.size_on_disk_bytes < b.size_on_disk_bytes) ? -1 : 1;
        } else if (spec.column_id == "items_count") {
            if (a.items_count != b.items_count) cmp = (a.items_count < b.items_count) ? -1 : 1;
        } else if (spec.column_id == "modified") {
            if (a.modified_unix_sec != b.modified_unix_sec) cmp = (a.modified_unix_sec < b.modified_unix_sec) ? -1 : 1;
        } else if (spec.column_id == "created") {
            if (a.created_unix_sec != b.created_unix_sec) cmp = (a.created_unix_sec < b.created_unix_sec) ? -1 : 1;
        } else if (spec.column_id == "type") {
            cmp = UnicodeText::natural_compare_ci(a.type_label, b.type_label);
        } else if (spec.column_id == "extension") {
            cmp = UnicodeText::natural_compare_ci(a.extension, b.extension);
        } else if (spec.column_id == "tag") {
            cmp = UnicodeText::natural_compare_ci(a.tag_label.empty() ? a.tag_color : a.tag_label,
                                                  b.tag_label.empty() ? b.tag_color : b.tag_label);
        } else if (spec.column_id == "attributes") {
            if (a.win32_attributes != b.win32_attributes) cmp = (a.win32_attributes < b.win32_attributes) ? -1 : 1;
        } else if (spec.column_id == "path") {
            cmp = UnicodeText::natural_compare_ci(a.full_path, b.full_path);
        }
        if (cmp == 0) {
            cmp = UnicodeText::natural_compare_ci(a.name, b.name);
        }
        return spec.ascending ? (cmp < 0) : (cmp > 0);
    });
}

float FileListEngine::clamp_scroll_y(
    size_t total_items,
    float scroll_y_px,
    float viewport_height_px,
    float row_height_px,
    size_t columns_per_row) noexcept {
    if (total_items == 0 || row_height_px <= 1.0f || viewport_height_px <= 0.0f) {
        return 0.0f;
    }
    const size_t cols = std::max<size_t>(1, columns_per_row);
    const size_t total_rows = (total_items + cols - 1) / cols;
    const float total_h = static_cast<float>(total_rows) * row_height_px;
    const float max_scroll = std::max(0.0f, total_h - viewport_height_px);
    return std::clamp(scroll_y_px, 0.0f, max_scroll);
}

FileListEngine::ViewportSlice FileListEngine::compute_virtual_slice(
    size_t total_items,
    float scroll_y_px,
    float viewport_height_px,
    float row_height_px,
    size_t columns_per_row) {
    ViewportSlice slice{};
    if (total_items == 0 || row_height_px <= 1.0f || viewport_height_px <= 0.0f) {
        return slice;
    }
    const size_t cols = std::max<size_t>(1, columns_per_row);
    const size_t total_rows = (total_items + cols - 1) / cols;
    slice.total_content_height_px = static_cast<float>(total_rows) * row_height_px;
    slice.clamped_scroll_y_px     = clamp_scroll_y(total_items, scroll_y_px, viewport_height_px, row_height_px, cols);

    const size_t first_row = static_cast<size_t>(std::floor(slice.clamped_scroll_y_px / row_height_px));
    const size_t visible_rows = static_cast<size_t>(std::ceil(viewport_height_px / row_height_px)) + 2;
    const size_t end_row = std::min(total_rows, first_row + visible_rows);

    slice.first_index = std::min(total_items, first_row * cols);
    slice.end_index   = std::min(total_items, end_row * cols);
    slice.first_row_offset_px = static_cast<float>(first_row) * row_height_px - slice.clamped_scroll_y_px;
    return slice;
}

SearchQuery SearchQuery::parse(std::string_view query_text, int64_t now_unix_sec) {
    SearchQuery q;
    q.raw_query = std::string(query_text);
    if (now_unix_sec <= 0) {
        now_unix_sec = static_cast<int64_t>(std::time(nullptr));
    }

    size_t pos = 0;
    while (pos < query_text.size()) {
        while (pos < query_text.size() && query_text[pos] == ' ') ++pos;
        if (pos >= query_text.size()) break;

        size_t end = pos;
        if (query_text[pos] == '"') {
            end = query_text.find('"', pos + 1);
            if (end == std::string_view::npos) end = query_text.size();
            else ++end;
        } else {
            while (end < query_text.size() && query_text[end] != ' ') ++end;
        }

        std::string_view tok = query_text.substr(pos, end - pos);
        pos = end;

        const std::string low = UnicodeText::case_fold_utf8(tok);
        if (low.rfind("size:", 0) == 0) {
            std::string_view expr = tok.substr(5);
            if (expr.rfind(">=", 0) == 0) {
                uint64_t b = 0;
                if (parse_byte_quantity(expr.substr(2), b)) q.min_size_bytes = b;
            } else if (!expr.empty() && expr.front() == '>') {
                uint64_t b = 0;
                if (parse_byte_quantity(expr.substr(1), b)) q.min_size_bytes = b + 1;
            } else if (expr.rfind("<=", 0) == 0) {
                uint64_t b = 0;
                if (parse_byte_quantity(expr.substr(2), b)) q.max_size_bytes = b;
            } else if (!expr.empty() && expr.front() == '<') {
                uint64_t b = 0;
                if (parse_byte_quantity(expr.substr(1), b) && b > 0) q.max_size_bytes = b - 1;
            } else {
                const std::string bucket = UnicodeText::case_fold_utf8(expr);
                if (bucket == "empty") q.max_size_bytes = 0;
                else if (bucket == "small") q.max_size_bytes = 1024ull * 1024ull;
                else if (bucket == "large") q.min_size_bytes = 100ull * 1024ull * 1024ull;
            }
            continue;
        }
        if (low.rfind("modified:", 0) == 0 || low.rfind("date:", 0) == 0) {
            const size_t colon = low.find(':');
            const std::string val = low.substr(colon + 1);
            if (val == "today") q.modified_after_unix = now_unix_sec - 86400;
            else if (val == "week" || val == "7d") q.modified_after_unix = now_unix_sec - 7 * 86400;
            else if (val == "month" || val == "30d") q.modified_after_unix = now_unix_sec - 30 * 86400;
            else if (val == "year" || val == "365d") q.modified_after_unix = now_unix_sec - 365 * 86400;
            continue;
        }
        if (low.rfind("kind:", 0) == 0 || low.rfind("type:", 0) == 0) {
            const size_t colon = low.find(':');
            q.kind_filter = low.substr(colon + 1);
            continue;
        }
        if (low.rfind("tag:", 0) == 0 || low.rfind("color:", 0) == 0) {
            const size_t colon = low.find(':');
            q.tag_filter = low.substr(colon + 1);
            continue;
        }

        if (tok.size() >= 2 && tok.front() == '"' && tok.back() == '"') {
            tok = tok.substr(1, tok.size() - 2);
        }
        if (tok.find('*') != std::string_view::npos || tok.find('?') != std::string_view::npos) {
            if (!q.name_glob.empty()) q.name_glob.push_back(';');
            q.name_glob += std::string(tok);
        } else {
            const std::string folded = UnicodeText::case_fold_utf8(tok);
            if (!folded.empty()) {
                q.text_terms.push_back(folded);
            }
        }
    }

    for (size_t i = 0; i < q.text_terms.size(); ++i) {
        if (i > 0) q.text_substring.push_back(' ');
        q.text_substring += q.text_terms[i];
    }
    return q;
}

bool SearchQuery::matches(const FileEntry& entry) const {
    if (!name_glob.empty() && !PathUtils::glob_match(name_glob, entry.name)) {
        return false;
    }
    if (!text_terms.empty()) {
        const std::string folded_name = UnicodeText::case_fold_utf8(entry.name);
        for (const auto& term : text_terms) {
            if (folded_name.find(term) == std::string::npos) {
                return false;
            }
        }
    } else if (!text_substring.empty()) {
        if (!UnicodeText::contains_ci(entry.name, text_substring)) {
            return false;
        }
    }

    if (!tag_filter.empty()) {
        if (!UnicodeText::contains_ci(entry.tag_color, tag_filter) &&
            !UnicodeText::contains_ci(entry.tag_label, tag_filter)) {
            return false;
        }
    }

    if (!kind_filter.empty()) {
        if (!matches_quick_filter(entry, kind_filter)) return false;
    }
    if (min_size_bytes.has_value()) {
        if (entry.is_directory || entry.size_bytes < *min_size_bytes) return false;
    }
    if (max_size_bytes.has_value()) {
        if (entry.is_directory || entry.size_bytes > *max_size_bytes) return false;
    }
    if (modified_after_unix.has_value() && entry.modified_unix_sec < *modified_after_unix) {
        return false;
    }
    if (modified_before_unix.has_value() && entry.modified_unix_sec > *modified_before_unix) {
        return false;
    }
    return true;
}

bool SearchQuery::matches_quick_filter(const FileEntry& entry, std::string_view filter_mode, std::string_view custom_glob) {
    const std::string f = UnicodeText::case_fold_utf8(filter_mode);
    if (f.empty() || f == "all") return true;
    if (f == "files" || f == "file") return !entry.is_directory;
    if (f == "folders" || f == "folder" || f == "dir") return entry.is_directory;
    if (f == "images" || f == "image") {
        return !entry.is_directory && PathUtils::glob_match("*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp;*.ico;*.svg;*.tiff;*.heic;*.avif", entry.name);
    }
    if (f == "videos" || f == "video") {
        return !entry.is_directory && PathUtils::glob_match("*.mp4;*.mkv;*.webm;*.avi;*.mov;*.wmv;*.m4v", entry.name);
    }
    if (f == "audio" || f == "music") {
        return !entry.is_directory && PathUtils::glob_match("*.mp3;*.wav;*.flac;*.ogg;*.m4a;*.aac;*.opus;*.wma;*.lrc", entry.name);
    }
    if (f == "documents" || f == "doc" || f == "code") {
        return !entry.is_directory && PathUtils::glob_match("*.pdf;*.txt;*.md;*.doc;*.docx;*.xls;*.xlsx;*.ppt;*.pptx;*.csv;*.rtf;*.cs;*.cpp;*.hpp;*.c;*.h;*.rs;*.py;*.js;*.ts;*.json;*.xml;*.yaml;*.yml;*.ps1;*.lrc", entry.name);
    }
    if (f == "archives" || f == "archive") {
        return !entry.is_directory && PathUtils::glob_match("*.zip;*.7z;*.rar;*.tar;*.gz;*.xz;*.zst;*.iso", entry.name);
    }
    if (f == "custom") {
        return custom_glob.empty() ? true : PathUtils::glob_match(custom_glob, entry.name);
    }
    return true;
}

int FuzzyMatcher::score(std::string_view needle, std::string_view haystack) noexcept {
    try {
        return UnicodeText::fuzzy_score_utf8(needle, haystack);
    } catch (...) {
        return 0;
    }
}

std::vector<ScoredCommand> FuzzyMatcher::filter_and_rank(
    std::string_view query,
    const std::vector<CommandItem>& commands,
    size_t limit) {
    std::vector<ScoredCommand> results;
    results.reserve(commands.size());
    for (const auto& cmd : commands) {
        const std::string combined = cmd.category.empty() ? cmd.title : (cmd.category + ": " + cmd.title);
        const int s = score(query, combined);
        if (s > 0) {
            results.push_back({cmd, s});
        }
    }
    std::stable_sort(results.begin(), results.end(), [](const ScoredCommand& a, const ScoredCommand& b) {
        return a.score > b.score;
    });
    if (results.size() > limit) {
        results.resize(limit);
    }
    return results;
}

} // namespace expstrap::core
