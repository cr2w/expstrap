#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace expstrap::core {

namespace {

char lower_c(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower_str(std::string_view sv) {
    std::string s(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) s[i] = lower_c(sv[i]);
    return s;
}

// Natural case-insensitive filename comparison (e.g., file2.txt < file10.txt)
int natural_compare_ci(std::string_view a, std::string_view b) noexcept {
    size_t ia = 0, ib = 0;
    while (ia < a.size() && ib < b.size()) {
        const unsigned char ca = static_cast<unsigned char>(a[ia]);
        const unsigned char cb = static_cast<unsigned char>(b[ib]);
        if (std::isdigit(ca) && std::isdigit(cb)) {
            size_t za = ia;
            while (za < a.size() && a[za] == '0') ++za;
            size_t zb = ib;
            while (zb < b.size() && b[zb] == '0') ++zb;

            size_t ea = za;
            while (ea < a.size() && std::isdigit(static_cast<unsigned char>(a[ea]))) ++ea;
            size_t eb = zb;
            while (eb < b.size() && std::isdigit(static_cast<unsigned char>(b[eb]))) ++eb;

            const size_t len_a = ea - za;
            const size_t len_b = eb - zb;
            if (len_a != len_b) return (len_a < len_b) ? -1 : 1;
            for (size_t k = 0; k < len_a; ++k) {
                if (a[za + k] != b[zb + k]) return (a[za + k] < b[zb + k]) ? -1 : 1;
            }
            if ((za - ia) != (zb - ib)) return ((za - ia) > (zb - ib)) ? -1 : 1;
            ia = ea;
            ib = eb;
            continue;
        }
        const char la = lower_c(static_cast<char>(ca));
        const char lb = lower_c(static_cast<char>(cb));
        if (la != lb) return (la < lb) ? -1 : 1;
        ++ia;
        ++ib;
    }
    if (ia == a.size() && ib == b.size()) return 0;
    return (ia == a.size()) ? -1 : 1;
}

bool parse_byte_quantity(std::string_view sv, uint64_t& out_bytes) noexcept {
    if (sv.empty()) return false;
    size_t idx = 0;
    double val = 0.0;
    bool has_digit = false;
    while (idx < sv.size() && (std::isdigit(static_cast<unsigned char>(sv[idx])) || sv[idx] == '.')) {
        if (std::isdigit(static_cast<unsigned char>(sv[idx]))) has_digit = true;
        ++idx;
    }
    if (!has_digit) return false;
    val = std::strtod(std::string(sv.substr(0, idx)).c_str(), nullptr);
    const std::string unit = lower_str(sv.substr(idx));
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
        {"name",       "Name",          280, true,  false},
        {"modified",   "Date Modified", 150, true,  false},
        {"type",       "Type",          135, true,  false},
        {"size",       "Size",          100, true,  true },
        {"created",    "Date Created",  150, false, false},
        {"attributes", "Attributes",     90, false, false},
        {"extension",  "Extension",      80, false, false},
        {"path",       "Path",          260, false, false},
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

std::string FileEntry::formatted_size() const {
    return is_directory ? "" : format_bytes(size_bytes);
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
    if (ext_lower == ".txt" || ext_lower == ".log" || ext_lower == ".md" || ext_lower == ".ini") return "Text Document";
    if (ext_lower == ".json" || ext_lower == ".xml" || ext_lower == ".yaml" || ext_lower == ".yml" || ext_lower == ".toml") {
        return "Configuration File";
    }
    if (ext_lower == ".cs" || ext_lower == ".cpp" || ext_lower == ".hpp" || ext_lower == ".c" || ext_lower == ".h" ||
        ext_lower == ".rs" || ext_lower == ".py" || ext_lower == ".js" || ext_lower == ".ts" || ext_lower == ".ps1") {
        return "Source Code (" + std::string(ext_lower.substr(1)) + ")";
    }
    if (ext_lower == ".mp3" || ext_lower == ".wav" || ext_lower == ".flac" || ext_lower == ".ogg") return "Audio File";
    if (ext_lower == ".mp4" || ext_lower == ".mkv" || ext_lower == ".webm" || ext_lower == ".avi") return "Video File";
    if (ext_lower == ".pdf") return "PDF Document";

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
        } else if (spec.column_id == "modified") {
            if (a.modified_unix_sec != b.modified_unix_sec) cmp = (a.modified_unix_sec < b.modified_unix_sec) ? -1 : 1;
        } else if (spec.column_id == "created") {
            if (a.created_unix_sec != b.created_unix_sec) cmp = (a.created_unix_sec < b.created_unix_sec) ? -1 : 1;
        } else if (spec.column_id == "type") {
            cmp = natural_compare_ci(a.type_label, b.type_label);
        } else if (spec.column_id == "extension") {
            cmp = natural_compare_ci(a.extension, b.extension);
        } else if (spec.column_id == "attributes") {
            if (a.win32_attributes != b.win32_attributes) cmp = (a.win32_attributes < b.win32_attributes) ? -1 : 1;
        } else if (spec.column_id == "path") {
            cmp = natural_compare_ci(a.full_path, b.full_path);
        }
        if (cmp == 0) {
            cmp = natural_compare_ci(a.name, b.name);
        }
        return spec.ascending ? (cmp < 0) : (cmp > 0);
    });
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

    const float clamped_scroll = std::max(0.0f, std::min(scroll_y_px,
        std::max(0.0f, slice.total_content_height_px - viewport_height_px)));

    const size_t first_row = static_cast<size_t>(std::floor(clamped_scroll / row_height_px));
    const size_t visible_rows = static_cast<size_t>(std::ceil(viewport_height_px / row_height_px)) + 2;
    const size_t end_row = std::min(total_rows, first_row + visible_rows);

    slice.first_index = std::min(total_items, first_row * cols);
    slice.end_index   = std::min(total_items, end_row * cols);
    slice.first_row_offset_px = static_cast<float>(first_row) * row_height_px - clamped_scroll;
    return slice;
}

SearchQuery SearchQuery::parse(std::string_view query_text, int64_t now_unix_sec) {
    SearchQuery q;
    q.raw_query = std::string(query_text);
    if (now_unix_sec <= 0) {
        now_unix_sec = static_cast<int64_t>(std::time(nullptr));
    }

    size_t pos = 0;
    std::vector<std::string> free_terms;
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

        const std::string low = lower_str(tok);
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
                // Named buckets: tiny, small, medium, large, huge
                const std::string bucket = lower_str(expr);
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

        if (tok.size() >= 2 && tok.front() == '"' && tok.back() == '"') {
            tok = tok.substr(1, tok.size() - 2);
        }
        if (tok.find('*') != std::string_view::npos || tok.find('?') != std::string_view::npos) {
            if (!q.name_glob.empty()) q.name_glob.push_back(';');
            q.name_glob += std::string(tok);
        } else {
            free_terms.emplace_back(tok);
        }
    }

    for (size_t i = 0; i < free_terms.size(); ++i) {
        if (i > 0) q.text_substring.push_back(' ');
        q.text_substring += lower_str(free_terms[i]);
    }
    return q;
}

bool SearchQuery::matches(const FileEntry& entry) const {
    if (!name_glob.empty() && !PathUtils::glob_match(name_glob, entry.name)) {
        return false;
    }
    if (!text_substring.empty()) {
        const std::string low_name = lower_str(entry.name);
        if (low_name.find(text_substring) == std::string::npos) {
            return false;
        }
    }
    if (!kind_filter.empty()) {
        if (kind_filter == "folder" || kind_filter == "dir") {
            if (!entry.is_directory) return false;
        } else if (kind_filter == "file") {
            if (entry.is_directory) return false;
        } else if (kind_filter == "image") {
            if (!PathUtils::glob_match("*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp;*.ico;*.svg;*.tiff", entry.name)) return false;
        } else if (kind_filter == "code") {
            if (!PathUtils::glob_match("*.cs;*.cpp;*.hpp;*.c;*.h;*.rs;*.py;*.js;*.ts;*.json;*.ps1;*.md", entry.name)) return false;
        } else if (kind_filter == "audio") {
            if (!PathUtils::glob_match("*.mp3;*.wav;*.flac;*.ogg;*.m4a", entry.name)) return false;
        } else if (kind_filter == "video") {
            if (!PathUtils::glob_match("*.mp4;*.mkv;*.webm;*.avi;*.mov", entry.name)) return false;
        } else if (kind_filter == "archive") {
            if (!PathUtils::glob_match("*.zip;*.7z;*.rar;*.tar;*.gz", entry.name)) return false;
        }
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

int FuzzyMatcher::score(std::string_view needle, std::string_view haystack) noexcept {
    if (needle.empty()) return 1;
    size_t ni = 0;
    int total = 0;
    int streak = 0;
    for (size_t hi = 0; hi < haystack.size() && ni < needle.size(); ++hi) {
        if (needle[ni] == ' ') {
            ++ni;
            if (ni >= needle.size()) break;
        }
        if (lower_c(needle[ni]) == lower_c(haystack[hi])) {
            int bonus = 10 + streak * 6;
            if (hi == 0 || haystack[hi - 1] == ' ' || haystack[hi - 1] == ':' || haystack[hi - 1] == '-' || haystack[hi - 1] == '/') {
                bonus += 15; // word boundary bonus
            }
            total += bonus;
            ++streak;
            ++ni;
        } else {
            streak = 0;
        }
    }
    while (ni < needle.size() && needle[ni] == ' ') ++ni;
    if (ni < needle.size()) return 0;
    return total;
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
