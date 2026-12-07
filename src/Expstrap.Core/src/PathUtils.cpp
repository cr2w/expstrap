#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <unordered_set>
#include <cwchar>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <objbase.h>   // CoTaskMemFree
  #include <shlobj.h>    // SHGetKnownFolderPath
  #include <shellapi.h>  // ExpandEnvironmentStringsW (windows.h usually provides it)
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

bool same_windows_path_ci(std::string_view a, std::string_view b) {
    // Normalize both sides then compare ASCII case-insensitively (drive letters, separators).
    return to_lower_ascii(PathUtils::normalize_windows_path(a)) ==
           to_lower_ascii(PathUtils::normalize_windows_path(b));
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

namespace {

/// Well-known KNOWNFOLDERID GUIDs (inline initializers: consistent across MSVC and MinGW).
struct KnownFolderGuid {
    unsigned long a; unsigned short b, c; unsigned char d[8];
};

struct KnownFolderSpec {
    KnownFolderGuid guid;
    const wchar_t* reg_value;   // HKCU\...\User Shell Folders fallback value name (L"" = no registry fallback)
    const char* fallback_sub;   // last-resort subfolder under the profile dir (en-US names; L"" = profile root itself)
};

constexpr KnownFolderSpec kKfDesktop        = {{0xB4BFCC3A, 0xDB2C, 0x424C, {0xB0,0x29,0x7F,0xE9,0x9A,0x87,0xC6,0x41}}, L"Desktop",                            "Desktop"};
constexpr KnownFolderSpec kKfDownloads      = {{0x374DE290, 0x123F, 0x4565, {0x91,0x64,0x39,0xC4,0x92,0x5E,0x46,0x7B}}, L"{374DE290-123F-4565-9164-39C4925E467B}", "Downloads"};
constexpr KnownFolderSpec kKfDocuments      = {{0xFDD39AD0, 0x238F, 0x46AF, {0xAD,0xB4,0x6C,0x85,0x48,0x03,0x69,0xC7}}, L"Personal",                            "Documents"};
constexpr KnownFolderSpec kKfPictures       = {{0x33E28130, 0x4E1E, 0x4676, {0x83,0x5A,0x98,0x39,0x5C,0x3B,0xC3,0xBB}}, L"My Pictures",                         "Pictures"};
constexpr KnownFolderSpec kKfMusic          = {{0x4BD8D571, 0x6D19, 0x48D3, {0xBE,0x97,0x42,0x22,0x20,0x08,0x0E,0x43}}, L"My Music",                            "Music"};
constexpr KnownFolderSpec kKfVideos         = {{0x18989B1D, 0x99B5, 0x455B, {0x84,0x1C,0xAB,0x7C,0x74,0xE4,0xDD,0xFC}}, L"My Video",                            "Videos"};
constexpr KnownFolderSpec kKfProfile        = {{0x5E6C858F, 0x0E22, 0x4760, {0xBA,0x60,0x37,0xEA,0x49,0xF0,0x8A,0xD4}}, L"",                                  ""};
constexpr KnownFolderSpec kKfRoamingAppData = {{0x3EB685DB, 0x65F9, 0x4CF6, {0xA0,0x03,0xEB,0xEF,0xA1,0x73,0x43,0xC5}}, L"AppData",                     "AppData\\Roaming"};
constexpr KnownFolderSpec kKfLocalAppData   = {{0xF1B32785, 0x6FBA, 0x4FCF, {0x9D,0x55,0x7B,0x8E,0x7F,0x15,0x70,0x91}}, L"Local AppData",               "AppData\\Local"};
constexpr KnownFolderSpec kKfStartup        = {{0xB97D20B7, 0x8E2F, 0x49F7, {0xD8,0x1B,0x99,0x70,0xC1,0x07,0x6F,0x56}}, L"Startup",                     "AppData\\Roaming\\Microsoft\\Windows\\Start Menu\\Programs\\Startup"};

#if defined(_WIN32)
std::string narrow_wide_utf8(const wchar_t* w) {
    if (!w) return {};
    const int len = static_cast<int>(wcslen(w));
    if (len == 0) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, out.data(), needed, nullptr, nullptr);
    return out;
}

std::string expand_win_env(const wchar_t* raw) {
    wchar_t expanded[2048]{};
    if (ExpandEnvironmentStringsW(raw, expanded, 2048) == 0) return {};
    return narrow_wide_utf8(expanded);
}

/// HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders fallback
/// (covers custom/redirected drives and localized Windows installs).
std::string read_user_shell_folder(const wchar_t* value_name) {
    if (!value_name || !*value_name) return {};
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                      0, KEY_READ, &hk) != ERROR_SUCCESS) {
        return {};
    }
    wchar_t raw[2048]{};
    DWORD cb = sizeof(raw);
    DWORD type = 0;
    std::string out;
    if (RegQueryValueExW(hk, value_name, nullptr, &type, reinterpret_cast<LPBYTE>(raw), &cb) == ERROR_SUCCESS) {
        raw[2047] = L'\0';
        out = expand_win_env(raw);
    }
    RegCloseKey(hk);
    return out;
}

#endif // defined(_WIN32)

/// Resolve the REAL known folder (redirected / OneDrive-KFM / localized Windows).
/// Only if every API failed does it fall back to a profile-relative guess.
/// `allow_known_folder_api` is false when the caller supplied a custom profile root that is NOT the
/// current machine's — there the join must be deterministic (and machine-independent) instead.
std::string resolve_known_folder(const KnownFolderSpec& spec, const std::string& profile_base,
                                 bool allow_known_folder_api) {
#if defined(_WIN32)
    if (allow_known_folder_api) {
    const GUID guid = {spec.guid.a, spec.guid.b, spec.guid.c,
                       {spec.guid.d[0], spec.guid.d[1], spec.guid.d[2], spec.guid.d[3],
                        spec.guid.d[4], spec.guid.d[5], spec.guid.d[6], spec.guid.d[7]}};
    PWSTR kf_path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(guid, 0, nullptr, &kf_path)) && kf_path) {
        std::string out = narrow_wide_utf8(kf_path);
        CoTaskMemFree(kf_path);
        if (!out.empty()) return PathUtils::normalize_windows_path(out);
    }
    std::string out = read_user_shell_folder(spec.reg_value);
    if (!out.empty()) return PathUtils::normalize_windows_path(out);
    }
#else
    (void)spec;
    (void)allow_known_folder_api;
#endif
    if (profile_base.empty()) return {};
    if (spec.fallback_sub[0] == '\0') return profile_base;
    return PathUtils::normalize_windows_path(profile_base + "\\" + spec.fallback_sub);
}

std::string profile_directory_fallback() {
#if defined(_WIN32)
    const GUID guid = {kKfProfile.guid.a, kKfProfile.guid.b, kKfProfile.guid.c,
                       {kKfProfile.guid.d[0], kKfProfile.guid.d[1], kKfProfile.guid.d[2], kKfProfile.guid.d[3],
                        kKfProfile.guid.d[4], kKfProfile.guid.d[5], kKfProfile.guid.d[6], kKfProfile.guid.d[7]}};
    PWSTR kf_path = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(guid, 0, nullptr, &kf_path)) && kf_path) {
        std::string out = narrow_wide_utf8(kf_path);
        CoTaskMemFree(kf_path);
        if (!out.empty()) return PathUtils::normalize_windows_path(out);
    }
    wchar_t buf[1024]{};
    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, 1024);
    if (n > 0 && n < 1024) return PathUtils::normalize_windows_path(narrow_wide_utf8(buf));
    return "C:\\Users\\Public";
#else
    const char* home = std::getenv("HOME");
    return home ? std::string(home) : std::string(".");
#endif
}

} // namespace

std::string PathUtils::resolve_shell_uri(std::string_view input, std::string_view user_profile_dir) {
    const std::string_view trimmed = trim_sv(input);
    const std::string lower = to_lower_ascii(trimmed);
    const std::string base = user_profile_dir.empty()
        ? profile_directory_fallback()
        : normalize_windows_path(user_profile_dir);
    // Only consult SHGetKnownFolderPath when the base IS the current machine's profile (or was
    // left empty). A caller-supplied profile root that differs from the machine's own is an
    // explicit alternate base — join under it deterministically (machine-independent result).
    const bool base_is_machine_profile = same_windows_path_ci(base, profile_directory_fallback());
    auto known = [&](const KnownFolderSpec& spec) { return resolve_known_folder(spec, base, base_is_machine_profile); };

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
        if (key == "desktop") return known(kKfDesktop);
        if (key == "downloads" || key == "{374de290-123f-4565-9164-39c4925e467b}") return known(kKfDownloads);
        if (key == "personal" || key == "documents") return known(kKfDocuments);
        if (key == "mypictures" || key == "pictures") return known(kKfPictures);
        if (key == "mymusic" || key == "music") return known(kKfMusic);
        if (key == "myvideo" || key == "videos") return known(kKfVideos);
        if (key == "profile" || key == "usersfilesfolder") return known(kKfProfile);
        if (key == "appdata") return known(kKfRoamingAppData);
        if (key == "local appdata" || key == "localappdata") return known(kKfLocalAppData);
        if (key == "startup") return known(kKfStartup);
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
    return UnicodeText::case_fold_utf8(std::string_view(leaf).substr(dot));
}

bool PathUtils::glob_match(std::string_view pattern_list, std::string_view candidate) {
    std::string normalized;
    normalized.reserve(pattern_list.size());
    for (char ch : pattern_list) {
        normalized.push_back((ch == '|' || ch == ',') ? ';' : ch);
    }
    return UnicodeText::glob_match_utf8(normalized, candidate);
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
    const std::string lower_prefix = UnicodeText::case_fold_utf8(norm_prefix);

    std::unordered_set<std::string> seen;
    auto try_add = [&](const std::string& item) {
        if (out.size() >= max_results) return;
        const std::string lower_item = UnicodeText::case_fold_utf8(item);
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
            const std::string lower_item = UnicodeText::case_fold_utf8(h);
            if (lower_item.find(lower_prefix) != std::string::npos && seen.insert(lower_item).second) {
                out.push_back(h);
            }
        }
    }
    return out;
}

} // namespace expstrap::core
