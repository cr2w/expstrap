#include "Expstrap/Core/PathUtils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <unordered_set>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

namespace expstrap::core {

std::filesystem::path PathUtils::from_utf8(std::string_view utf8_path) {
    if (utf8_path.empty()) return {};
#if defined(_WIN32)
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8_path.data(), static_cast<int>(utf8_path.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring w(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8_path.data(), static_cast<int>(utf8_path.size()), w.data(), needed);
    return std::filesystem::path(std::move(w));
#else
    return std::filesystem::path(utf8_path);
#endif
}

std::string PathUtils::to_utf8(const std::filesystem::path& p) {
    if (p.empty()) return {};
#if defined(_WIN32)
    const std::wstring& w = p.native();
    if (w.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
#else
    return p.string();
#endif
}

namespace {

char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

char ascii_upper(char c) noexcept {
    return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) out[i] = ascii_lower(sv[i]);
    return out;
}

std::string_view trim_sv(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    if (sv.size() >= 2 && ((sv.front() == '"' && sv.back() == '"') || (sv.front() == '\'' && sv.back() == '\''))) {
        sv.remove_prefix(1);
        sv.remove_suffix(1);
    }
    return sv;
}

bool glob_single(std::string_view pat, std::string_view str) noexcept {
    size_t p = 0, s = 0;
    size_t star_p = std::string_view::npos;
    size_t match_s = 0;

    while (s < str.size()) {
        if (p < pat.size() && (pat[p] == '?' || ascii_lower(pat[p]) == ascii_lower(str[s]))) {
            ++p;
            ++s;
        } else if (p < pat.size() && pat[p] == '*') {
            star_p = p++;
            match_s = s;
        } else if (star_p != std::string_view::npos) {
            p = star_p + 1;
            s = ++match_s;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

} // namespace

std::string PathUtils::strip_extended_prefix(std::string_view path) {
    if (path.substr(0, 8) == "\\\\?\\UNC\\" || path.substr(0, 8) == "\\\\?\\unc\\") {
        return "\\\\" + std::string(path.substr(8));
    }
    if (path.substr(0, 4) == "\\\\?\\") {
        return std::string(path.substr(4));
    }
    return std::string(path);
}

std::string PathUtils::normalize_windows_path(std::string_view raw_path) {
    std::string_view trimmed = trim_sv(raw_path);
    if (trimmed.empty()) return {};

    // Virtual URIs like home:, shell:RecycleBinFolder, ::{CLSID}
    const std::string lower_head = to_lower_ascii(trimmed.substr(0, std::min<size_t>(trimmed.size(), 10)));
    if (lower_head == "home" || lower_head == "home:" || lower_head.rfind("shell:", 0) == 0 ||
        trimmed.rfind("::{", 0) == 0) {
        if (lower_head == "home" || lower_head == "home:") return "shell:Home";
        return std::string(trimmed);
    }

    std::string s = strip_extended_prefix(trimmed);
    for (char& c : s) {
        if (c == '/') c = '\\';
    }

    bool is_unc = (s.size() >= 2 && s[0] == '\\' && s[1] == '\\');
    std::string prefix;
    size_t idx = 0;

    if (is_unc) {
        idx = 2;
        // Extract \\server\share
        const size_t first_sep = s.find('\\', idx);
        if (first_sep == std::string::npos) {
            return "\\\\" + s.substr(2);
        }
        const size_t second_sep = s.find('\\', first_sep + 1);
        if (second_sep == std::string::npos) {
            return "\\\\" + s.substr(2);
        }
        prefix = s.substr(0, second_sep);
        idx = second_sep + 1;
    } else if (s.size() >= 2 && std::isalpha(static_cast<unsigned char>(s[0])) && s[1] == ':') {
        prefix.push_back(ascii_upper(s[0]));
        prefix.push_back(':');
        idx = 2;
        if (idx < s.size() && s[idx] == '\\') ++idx;
    } else if (!s.empty() && s[0] == '\\') {
        prefix = "\\";
        idx = 1;
    }

    std::vector<std::string> parts;
    while (idx < s.size()) {
        const size_t next = s.find('\\', idx);
        const std::string_view comp = (next == std::string::npos)
            ? std::string_view(s).substr(idx)
            : std::string_view(s).substr(idx, next - idx);
        idx = (next == std::string::npos) ? s.size() : next + 1;

        if (comp.empty() || comp == ".") {
            continue;
        }
        if (comp == "..") {
            if (!parts.empty() && parts.back() != "..") {
                parts.pop_back();
            } else if (prefix.empty()) {
                parts.emplace_back("..");
            }
            continue;
        }
        parts.emplace_back(comp);
    }

    std::string result = prefix;
    if (result.size() == 2 && result[1] == ':') {
        result.push_back('\\');
    } else if (is_unc && !parts.empty()) {
        result.push_back('\\');
    }

    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0 || (!result.empty() && result.back() != '\\')) {
            result.push_back('\\');
        }
        result += parts[i];
    }

    if (result.empty()) return ".";
    return result;
}

std::string PathUtils::to_extended_long_path(std::string_view normalized_path) {
    if (normalized_path.empty()) return {};
    if (normalized_path.substr(0, 4) == "\\\\?\\") {
        return std::string(normalized_path);
    }
    if (normalized_path.rfind("shell:", 0) == 0 || normalized_path.rfind("::{", 0) == 0) {
        return std::string(normalized_path);
    }
    // Always support >240 char paths or explicit conversion on Windows absolute paths
    if (normalized_path.size() >= 2 && normalized_path[0] == '\\' && normalized_path[1] == '\\') {
        return "\\\\?\\UNC\\" + std::string(normalized_path.substr(2));
    }
    if (normalized_path.size() >= 3 &&
        std::isalpha(static_cast<unsigned char>(normalized_path[0])) &&
        normalized_path[1] == ':' && normalized_path[2] == '\\') {
        return "\\\\?\\" + std::string(normalized_path);
    }
    return std::string(normalized_path);
}

std::string PathUtils::expand_env_vars(std::string_view input, EnvLookupFn lookup) {
    if (!lookup) {
        lookup = [](std::string_view name) -> std::string {
            const std::string key(name);
            const char* val = std::getenv(key.c_str());
            return val ? std::string(val) : std::string{};
        };
    }

    std::string out;
    out.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        if (input[i] == '%') {
            const size_t close = input.find('%', i + 1);
            if (close != std::string_view::npos && close > i + 1) {
                const std::string_view var_name = input.substr(i + 1, close - i - 1);
                const std::string resolved = lookup(var_name);
                if (!resolved.empty()) {
                    out += resolved;
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(input[i++]);
    }
    return out;
}

std::string PathUtils::resolve_shell_uri(std::string_view input, std::string_view user_profile_dir) {
    const std::string_view trimmed = trim_sv(input);
    const std::string lower = to_lower_ascii(trimmed);
    const std::string base = user_profile_dir.empty()
        ? "C:\\Users\\Default"
        : normalize_windows_path(user_profile_dir);

    auto join_profile = [&](std::string_view sub) {
        return normalize_windows_path(base + "\\" + std::string(sub));
    };

    if (lower == "home" || lower == "home:" || lower == "shell:home") {
        return "shell:Home";
    }
    // Known CLSIDs
    if (lower == "::{645ff040-5081-101b-9f08-00aa002f954e}" || lower == "shell:recyclebinfolder") {
        return "shell:RecycleBinFolder";
    }
    if (lower == "::{20d04fe0-3aea-1069-a2d8-08002b30309d}" || lower == "shell:mycomputerfolder" || lower == "this pc") {
        return "shell:MyComputerFolder";
    }
    if (lower == "::{f02c1a0d-be21-4350-88b0-7367fc96ef3c}" || lower == "shell:networkplacesfolder") {
        return "shell:NetworkPlacesFolder";
    }

    if (lower.rfind("shell:", 0) == 0) {
        const std::string key = lower.substr(6);
        if (key == "desktop") return join_profile("Desktop");
        if (key == "downloads" || key == "{374de290-123f-4565-9164-39c4925e467b}") return join_profile("Downloads");
        if (key == "personal" || key == "documents") return join_profile("Documents");
        if (key == "mypictures" || key == "pictures") return join_profile("Pictures");
        if (key == "mymusic" || key == "music") return join_profile("Music");
        if (key == "myvideo" || key == "videos") return join_profile("Videos");
        if (key == "profile" || key == "usersfilesfolder") return base;
        if (key == "appdata") return join_profile("AppData\\Roaming");
        if (key == "local appdata" || key == "localappdata") return join_profile("AppData\\Local");
        if (key == "startup") return join_profile("AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup");
        return std::string(trimmed);
    }

    return std::string(trimmed);
}

std::string PathUtils::resolve_address_input(
    std::string_view input,
    std::string_view user_profile_dir,
    EnvLookupFn env_lookup) {
    const std::string_view trimmed = trim_sv(input);
    if (trimmed.empty()) return "shell:Home";

    const std::string expanded = expand_env_vars(trimmed, std::move(env_lookup));
    const std::string shell_resolved = resolve_shell_uri(expanded, user_profile_dir);
    return normalize_windows_path(shell_resolved);
}

std::vector<BreadcrumbSegment> PathUtils::split_breadcrumbs(std::string_view normalized_path) {
    std::vector<BreadcrumbSegment> crumbs;
    if (normalized_path.empty() || normalized_path == "shell:Home") {
        crumbs.push_back({"Home", "shell:Home"});
        return crumbs;
    }
    if (normalized_path.rfind("shell:", 0) == 0 || normalized_path.rfind("::{", 0) == 0) {
        std::string label(normalized_path);
        if (normalized_path == "shell:RecycleBinFolder") label = "Recycle Bin";
        else if (normalized_path == "shell:MyComputerFolder") label = "This PC";
        else if (normalized_path == "shell:NetworkPlacesFolder") label = "Network";
        else if (normalized_path.rfind("shell:", 0) == 0) label = std::string(normalized_path.substr(6));
        crumbs.push_back({std::move(label), std::string(normalized_path)});
        return crumbs;
    }

    const std::string clean = strip_extended_prefix(normalized_path);
    if (clean.size() >= 2 && clean[0] == '\\' && clean[1] == '\\') {
        // UNC path \\server\share\dir1\dir2
        const size_t first = clean.find('\\', 2);
        const size_t second = (first == std::string::npos) ? std::string::npos : clean.find('\\', first + 1);
        if (second == std::string::npos) {
            crumbs.push_back({clean, clean});
            return crumbs;
        }
        std::string accum = clean.substr(0, second);
        crumbs.push_back({accum, accum});
        size_t pos = second + 1;
        while (pos < clean.size()) {
            const size_t next = clean.find('\\', pos);
            const std::string part = (next == std::string::npos) ? clean.substr(pos) : clean.substr(pos, next - pos);
            if (!part.empty()) {
                accum += "\\" + part;
                crumbs.push_back({part, accum});
            }
            if (next == std::string::npos) break;
            pos = next + 1;
        }
        return crumbs;
    }

    if (clean.size() >= 2 && std::isalpha(static_cast<unsigned char>(clean[0])) && clean[1] == ':') {
        const std::string drive_root = std::string(1, ascii_upper(clean[0])) + ":\\";
        crumbs.push_back({drive_root.substr(0, 2), drive_root});
        size_t pos = (clean.size() >= 3 && clean[2] == '\\') ? 3 : 2;
        std::string accum = drive_root.substr(0, 2);
        while (pos < clean.size()) {
            const size_t next = clean.find('\\', pos);
            const std::string part = (next == std::string::npos) ? clean.substr(pos) : clean.substr(pos, next - pos);
            if (!part.empty()) {
                accum += "\\" + part;
                crumbs.push_back({part, accum});
            }
            if (next == std::string::npos) break;
            pos = next + 1;
        }
        return crumbs;
    }

    crumbs.push_back({clean, clean});
    return crumbs;
}

std::string PathUtils::parent_path(std::string_view normalized_path) {
    const std::string clean = strip_extended_prefix(normalized_path);
    if (clean.empty() || clean == "shell:Home") return {};
    if (clean.rfind("shell:", 0) == 0 || clean.rfind("::{", 0) == 0) {
        return "shell:Home";
    }
    if (clean.size() == 3 && std::isalpha(static_cast<unsigned char>(clean[0])) && clean[1] == ':' && clean[2] == '\\') {
        return "shell:Home";
    }
    const size_t slash = clean.find_last_of('\\');
    if (slash == std::string::npos) return {};
    if (slash == 2 && clean.size() > 3 && clean[1] == ':') {
        return clean.substr(0, 3);
    }
    if (clean.size() >= 2 && clean[0] == '\\' && clean[1] == '\\') {
        const size_t first = clean.find('\\', 2);
        const size_t second = (first == std::string::npos) ? std::string::npos : clean.find('\\', first + 1);
        if (second == std::string::npos || slash <= second) {
            return "shell:NetworkPlacesFolder";
        }
    }
    return clean.substr(0, slash);
}

std::string PathUtils::file_name(std::string_view path) {
    std::string clean = strip_extended_prefix(path);
    while (clean.size() > 3 && (clean.back() == '\\' || clean.back() == '/')) {
        clean.pop_back();
    }
    if (clean.size() == 3 && clean[1] == ':' && (clean[2] == '\\' || clean[2] == '/')) {
        return clean.substr(0, 2);
    }
    const size_t pos = clean.find_last_of("\\/");
    return (pos == std::string::npos) ? clean : clean.substr(pos + 1);
}

std::string PathUtils::extension_lower(std::string_view path) {
    const std::string leaf = file_name(path);
    const size_t dot = leaf.find_last_of('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == leaf.size()) {
        return {};
    }
    return to_lower_ascii(std::string_view(leaf).substr(dot));
}

bool PathUtils::glob_match(std::string_view pattern_list, std::string_view candidate) {
    size_t pos = 0;
    while (pos <= pattern_list.size()) {
        const size_t semi = pattern_list.find_first_of(";|,", pos);
        const std::string_view pat = trim_sv(
            semi == std::string_view::npos ? pattern_list.substr(pos) : pattern_list.substr(pos, semi - pos));
        if (!pat.empty() && glob_single(pat, candidate)) {
            return true;
        }
        if (semi == std::string_view::npos) break;
        pos = semi + 1;
    }
    return false;
}

std::vector<std::string> PathUtils::suggest_completions(
    std::string_view typed_prefix,
    const std::vector<std::string>& fs_candidates,
    const std::vector<std::string>& history_entries,
    size_t max_results) {
    std::vector<std::string> out;
    if (typed_prefix.empty() || max_results == 0) return out;

    std::string norm_prefix(trim_sv(typed_prefix));
    for (char& c : norm_prefix) {
        if (c == '/') c = '\\';
    }
    const std::string lower_prefix = to_lower_ascii(norm_prefix);

    std::unordered_set<std::string> seen;
    auto try_add = [&](const std::string& item) {
        if (out.size() >= max_results) return;
        const std::string lower_item = to_lower_ascii(item);
        if (lower_item.rfind(lower_prefix, 0) == 0 && seen.insert(lower_item).second) {
            out.push_back(item);
        }
    };

    for (const auto& c : fs_candidates) try_add(c);
    for (const auto& h : history_entries) try_add(h);

    // Secondary substring match on history if prefix matches were sparse
    if (out.size() < max_results) {
        for (const auto& h : history_entries) {
            if (out.size() >= max_results) break;
            const std::string lower_item = to_lower_ascii(h);
            if (lower_item.find(lower_prefix) != std::string::npos && seen.insert(lower_item).second) {
                out.push_back(h);
            }
        }
    }
    return out;
}

} // namespace expstrap::core
