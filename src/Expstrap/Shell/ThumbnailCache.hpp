#pragma once
/// @file ThumbnailCache.hpp
/// @brief Out-of-process worker IPC supervisor (`expstrap-thumbsvc.exe`), disk-hashed thumbnail cache
///        (`expstrap/data/cache/thumbs/`), composite 2x2 folder media thumbnails, shell overlay icons,
///        and user icon override loader (`expstrap/data/icons/`).

#include "ShellContextMenu.hpp"
#include "Expstrap/Core/Ipc/ThumbnailProtocol.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace expstrap::shell {

class ThumbnailCache {
public:
    explicit ThumbnailCache(std::filesystem::path portable_cache_dir = {});
    ~ThumbnailCache();

    void set_cache_dir(std::filesystem::path dir);
    void set_icons_override_dir(std::filesystem::path icons_dir);
    void set_out_of_proc_enabled(bool enabled) noexcept { out_of_proc_enabled_.store(enabled); }
    bool is_out_of_proc_enabled() const noexcept { return out_of_proc_enabled_.load(); }

    uint32_t worker_restart_count() const noexcept { return worker_restarts_.load(); }

    /// @summary Return cached BGRA32 icon/thumbnail if already loaded in RAM or disk cache (`cache/thumbs/`).
    bool try_get_cached(std::string_view key, RgbaIconBitmap& out) const;

    /// @summary Load image/video/PDF/Office thumbnail via out-of-proc `expstrap-thumbsvc.exe` (1500 ms timeout + auto-restart backoff).
    ///          NEVER invokes native shell thumbnail codecs in-process when `out_of_proc_enabled_` is true!
    bool load_image_thumbnail(std::string_view file_path, int max_edge_px, RgbaIconBitmap& out);

    /// @summary Composite 2x2 preview mosaic of the first up to 4 media files inside `folder_path` (§2.5).
    bool load_folder_composite_thumbnail(std::string_view folder_path, int max_edge_px, RgbaIconBitmap& out);

    /// @summary Query real system shell icon + overlays (`SHGFI_ADDOVERLAYS`) via worker, safe `SHGFI_USEFILEATTRIBUTES` fallback, or user override in `expstrap/data/icons/`.
    bool load_shell_icon(std::string_view path_or_ext, bool is_directory, RgbaIconBitmap& out, bool large_icon = false);

    /// @summary Compute deterministic icon cache key (per-path for `.exe`/`.lnk`/`.ico`/`.url`/drives/special folders, per-extension for regular files).
    static std::string compute_icon_cache_key(std::string_view path_or_ext, bool is_directory, bool large_icon);

    /// @summary Test helper: send `SimulateCrashTest` to worker, verify main process survives, and verify backoff restart.
    bool send_worker_crash_probe_for_test();

    void clear_memory_cache();
    void clear_disk_cache();

private:
    std::filesystem::path cache_dir_;
    std::filesystem::path icons_override_dir_;
    std::atomic<bool> out_of_proc_enabled_{true};
    mutable std::mutex mutex_;
    mutable std::unordered_map<std::string, RgbaIconBitmap> mem_cache_;

    // Out-of-proc worker supervisor state
    mutable std::mutex worker_mutex_;
    void* worker_proc_handle_ = nullptr;
    void* worker_pipe_handle_ = nullptr;
    uint32_t consecutive_deaths_ = 0;
    std::atomic<uint32_t> worker_restarts_{0};
    std::chrono::steady_clock::time_point next_allowed_spawn_{};

    bool ensure_worker_connected_unlocked();
    void teardown_worker_unlocked(bool record_death);
    bool call_worker_rpc(const core::ipc::WorkerFrame& req, core::ipc::WorkerFrame& resp_out, uint32_t timeout_ms);

    std::filesystem::path disk_cache_path(std::string_view key) const;
    bool read_disk_entry(const std::filesystem::path& file, RgbaIconBitmap& out) const;
    void write_disk_entry(const std::filesystem::path& file, const RgbaIconBitmap& bmp) const;
    static RgbaIconBitmap synthesize_fallback_icon(std::string_view ext_or_kind, bool is_dir);
};

} // namespace expstrap::shell
