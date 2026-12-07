#pragma once
/// @file PathUtils.hpp
/// @brief Windows path normalization, \\?\ long-path safety, %ENV%, shell:, ::{CLSID}, breadcrumbs, and autocomplete.

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core {

struct BreadcrumbSegment {
    std::string label;
    std::string full_path;
};

class PathUtils {
public:
    using EnvLookupFn = std::function<std::string(std::string_view)>;

    /// @summary Construct `std::filesystem::path` safely from UTF-8 on Windows & POSIX (NEVER uses narrow ANSI codepage!).
    static std::filesystem::path from_utf8(std::string_view utf8_path);

    /// @summary Convert `std::filesystem::path` safely to UTF-8 `std::string` (NEVER throws error 1113 `No mapping for the Unicode character`!).
    static std::string to_utf8(const std::filesystem::path& p);

    /// @summary Normalize slashes to `\`, collapse `.` and `..`, preserve drive roots (`C:\`), UNC (`\\server\share`), and `shell:`/`::{...}`.
    static std::string normalize_windows_path(std::string_view raw_path);

    /// @summary Convert normalized path to Win32 extended-length path (`\\?\C:\...` or `\\?\UNC\server\share\...`) when needed.
    static std::string to_extended_long_path(std::string_view normalized_path);

    /// @summary Strip `\\?\` or `\\?\UNC\` prefix for user-friendly display.
    static std::string strip_extended_prefix(std::string_view path);

    /// @summary Expand `%VAR%` environment tokens using `lookup` (defaults to OS environment).
    static std::string expand_env_vars(std::string_view input, EnvLookupFn lookup = nullptr);

    /// @summary Resolve `shell:Downloads`, `shell:Desktop`, `::{645FF040-...}` (Recycle Bin), etc.
    static std::string resolve_shell_uri(std::string_view input, std::string_view user_profile_dir);

    /// @summary Full pipeline for address bar input: trim, unquote, expand `%ENV%`, resolve `shell:`, normalize.
    static std::string resolve_address_input(
        std::string_view input,
        std::string_view user_profile_dir,
        EnvLookupFn env_lookup = nullptr);

    /// @summary Split a normalized path into clickable breadcrumb segments.
    static std::vector<BreadcrumbSegment> split_breadcrumbs(std::string_view normalized_path);

    /// @summary Return parent directory path (or empty string when already at drive/UNC/virtual root).
    static std::string parent_path(std::string_view normalized_path);

    /// @summary Extract leaf file/folder name from path.
    static std::string file_name(std::string_view path);

    /// @summary Extract lowercased extension including leading dot (e.g. `.png`), or empty string.
    static std::string extension_lower(std::string_view path);

    /// @summary Case-insensitive wildcard glob match (`*`, `?`, semicolon-separated patterns like `*.ps1;*.cs`).
    static bool glob_match(std::string_view pattern_list, std::string_view candidate);

    /// @summary Filter and rank autocomplete candidates from filesystem entries + recent history.
    static std::vector<std::string> suggest_completions(
        std::string_view typed_prefix,
        const std::vector<std::string>& fs_candidates,
        const std::vector<std::string>& history_entries,
        size_t max_results = 12);
};

} // namespace expstrap::core
