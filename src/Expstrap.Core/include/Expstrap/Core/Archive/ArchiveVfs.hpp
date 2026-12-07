#pragma once
/// @file ArchiveVfs.hpp
/// @brief Read-only virtual folder filesystem (§3.2) for browsing `.zip`, `.7z`, `.tar`, `.tar.gz`/`.tgz`,
///        and `.rar` archives without full extraction.
///        - Uses 100% safe bounds-checked C++ parsers (zero native third-party DLLs — immune to 0xC0000005).
///        - Address scheme: `zip://C:\path\archive.zip/subfolder`, `7z://...`, `tar://...`, `rar://...`
///        - Supports nested breadcrumb navigation, on-demand single-entry extraction to portable temp cache,
///          copy-out, preview, and informative RAR v4/v5 header listing + licensing notice.

#include "Expstrap/Core/FileModel.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core::archive {

enum class ArchiveFormat {
    Unknown = 0,
    Zip,
    SevenZip,
    Tar,
    TarGz,
    Rar
};

struct ParsedArchiveUri {
    bool valid = false;
    ArchiveFormat format = ArchiveFormat::Unknown;
    std::string scheme;         // "zip", "7z", "tar", "rar"
    std::string archive_path;   // Physical path on disk, e.g. "C:\Downloads\pack.zip"
    std::string inner_dir;      // Normalized forward-slash inner directory, e.g. "" or "src/utils"
};

struct RawArchiveItem {
    std::string inner_path; // forward-slash normalized, e.g. "docs/readme.md"
    bool        is_dir = false;
    uint64_t    uncompressed_bytes = 0;
    uint64_t    compressed_bytes   = 0;
    int64_t     modified_unix_sec  = 0;
    uint16_t    method = 0;
    size_t      payload_offset = 0;
};

class ArchiveVirtualFs {
public:
    /// @summary Return true if file extension is `.zip`, `.7z`, `.tar`, `.tar.gz`, `.tgz`, or `.rar`.
    static bool is_archive_file_path(std::string_view file_path) noexcept;
    static ArchiveFormat detect_format(std::string_view file_path) noexcept;

    /// @summary Build canonical URI such as `zip://C:\foo\bar.zip` or `zip://C:\foo\bar.zip/subdir`.
    static std::string make_archive_uri(std::string_view archive_file_path, std::string_view inner_dir = {});
    static bool is_archive_uri(std::string_view uri) noexcept;
    static ParsedArchiveUri parse_archive_uri(std::string_view uri);

    /// @summary Parse archive central directory / header table safely in memory.
    static bool read_toc(
        const std::filesystem::path& archive_file,
        std::vector<RawArchiveItem>& items_out,
        std::string* notice_or_error_out = nullptr);

    /// @summary List immediate child `FileEntry` rows inside `uri` (`zip://path/to/a.zip/sub`) for a tab view!
    static std::vector<FileEntry> list_virtual_directory(
        std::string_view uri,
        std::string* status_banner_out = nullptr);

    /// @summary Extract a single inner file on demand into `cache_root` so Quick View, Preview, Copy-Out, or Open works seamlessly.
    static bool extract_single_entry_to_cache(
        const std::filesystem::path& archive_file,
        std::string_view inner_file_path,
        const std::filesystem::path& cache_root,
        std::filesystem::path& extracted_file_out,
        std::string* error_out = nullptr);
};

} // namespace expstrap::core::archive
