#pragma once
/// @file ThumbnailCache.hpp
/// @brief Lazy, cancellable file icon and WIC image thumbnail loader with memory + portable disk cache (`expstrap/data/cache/`).

#include "ShellContextMenu.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace expstrap::shell {

class ThumbnailCache {
public:
    explicit ThumbnailCache(std::filesystem::path portable_cache_dir = {});

    void set_cache_dir(std::filesystem::path dir);

    /// @summary Return cached BGRA32 icon/thumbnail if already loaded in RAM or disk cache; otherwise return empty.
    bool try_get_cached(std::string_view key, RgbaIconBitmap& out) const;

    /// @summary Synchronously decode an image thumbnail (up to `max_edge_px`) via WIC and persist raw cache entry.
    bool load_image_thumbnail(std::string_view file_path, int max_edge_px, RgbaIconBitmap& out);

    /// @summary Query small system shell icon (`SHGetFileInfoW`) cached by extension / folder attribute.
    bool load_shell_icon(std::string_view path_or_ext, bool is_directory, RgbaIconBitmap& out);

    void clear_memory_cache();

private:
    std::filesystem::path cache_dir_;
    mutable std::mutex mutex_;
    mutable std::unordered_map<std::string, RgbaIconBitmap> mem_cache_;

    std::filesystem::path disk_cache_path(std::string_view key) const;
    bool read_disk_entry(const std::filesystem::path& file, RgbaIconBitmap& out) const;
    void write_disk_entry(const std::filesystem::path& file, const RgbaIconBitmap& bmp) const;
};

} // namespace expstrap::shell
