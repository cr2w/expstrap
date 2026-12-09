#pragma once
/// @file ThumbnailCache.hpp
/// @brief Out-of-process worker IPC supervisor (`expstrap-thumbsvc.exe`), zero-UI-thread priority async queue (§1.2),
///        disk-hashed thumbnail cache (`expstrap/data/cache/thumbs/`), composite 2x2 folder media thumbnails,
///        6 distinct folder/file icon sets (`system`, `fluent`, `minimal-outline`, `minimal-filled`, `duotone`, `flat-solid`) (§3.5),
///        and user icon override loader (`expstrap/data/icons/`).

#include "ShellContextMenu.hpp"
#include "Expstrap/Core/Ipc/ThumbnailProtocol.hpp"
#include "Expstrap/Core/ThemeSchema.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace expstrap::shell {

enum class ThumbnailPriority : uint8_t {
    Visible = 0, // Currently on-screen rows/tiles
    Near    = 1, // Within +/- 1 viewport page
    Idle    = 2  // Background pre-generation
};

class ThumbnailCache {
public:
    explicit ThumbnailCache(std::filesystem::path portable_cache_dir = {});
    ~ThumbnailCache();

    void set_cache_dir(std::filesystem::path dir);
    void set_icons_override_dir(std::filesystem::path icons_dir);
    void set_out_of_proc_enabled(bool enabled) noexcept { out_of_proc_enabled_.store(enabled); }
    bool is_out_of_proc_enabled() const noexcept { return out_of_proc_enabled_.load(); }

    /// @summary Register UI notification callback invoked from worker threads when new thumbnails arrive
    ///          (MainWindow posts `WM_EXPSTRAP_THUMB_READY` coalesced so UI never blocks!).
    void set_ready_callback(std::function<void()> cb);

    uint32_t worker_restart_count() const noexcept { return worker_restarts_.load(); }
    size_t pending_async_count() const noexcept;
    uint64_t completed_async_count() const noexcept { return completed_jobs_.load(); }

    /// @summary Bump viewport generation (cancels queued out-of-view jobs from an earlier folder or scroll jump §1.2).
    uint64_t advance_viewport_epoch() noexcept { return ++viewport_epoch_; }
    uint64_t current_viewport_epoch() const noexcept { return viewport_epoch_.load(); }

    /// @summary Non-blocking UI-thread query (§1.2):
    ///          - Returns `true` immediately if already in memory cache (`0.00 ms` I/O).
    ///          - Otherwise enqueues an async priority job (`Visible` -> `Near` -> `Idle`) and returns `false`
    ///            so the UI paints a crisp vector/icon placeholder in `<0.05 ms` and repaints when ready!
    bool try_get_or_request_thumbnail_async(
        std::string_view file_path,
        int max_edge_px,
        RgbaIconBitmap& out,
        ThumbnailPriority priority = ThumbnailPriority::Visible,
        bool is_folder_composite = false);

    /// @summary Non-blocking UI-thread icon query across all 6 icon sets (§3.5):
    ///          `icon_set`: `"system"`, `"fluent"`, `"minimal-outline"`, `"minimal-filled"`, `"duotone"`, `"flat-solid"`.
    bool get_icon_fast_or_async(
        std::string_view path_or_ext,
        bool is_directory,
        bool large_icon,
        std::string_view icon_set,
        core::RgbaColor accent_or_tint,
        RgbaIconBitmap& out,
        bool monochrome_tint = false);   // §8 (v0.0.6): recolor ALL icons to `accent_or_tint` (per-category colors off)

    /// @summary Render any of the 6 vector-styled folder/file icon sets directly into a crisp BGRA bitmap (`16..64 px`).
    static RgbaIconBitmap render_styled_icon(
        std::string_view icon_set,
        std::string_view ext_lower,
        bool is_dir,
        int px_size,
        core::RgbaColor accent_or_tint,
        bool monochrome_tint = false);   // §8: when set, per-category colors are replaced by the tint

    /// @summary Return cached BGRA32 icon/thumbnail if already loaded in RAM or disk cache (`cache/thumbs/`).
    bool try_get_cached(std::string_view key, RgbaIconBitmap& out) const;
    bool try_get_memory_only(std::string_view key, RgbaIconBitmap& out) const;

    /// @summary Synchronous worker-side image/video/PDF/Office thumbnail load via `expstrap-thumbsvc.exe`.
    bool load_image_thumbnail(std::string_view file_path, int max_edge_px, RgbaIconBitmap& out);

    /// @summary Composite 2x2 preview mosaic of the first up to 4 media files inside `folder_path` (§2.5).
    bool load_folder_composite_thumbnail(std::string_view folder_path, int max_edge_px, RgbaIconBitmap& out);

    /// @summary Synchronous shell icon + overlays (`SHGFI_ADDOVERLAYS`) via worker or safe fallback.
    bool load_shell_icon(std::string_view path_or_ext, bool is_directory, RgbaIconBitmap& out, bool large_icon = false);

    /// @summary Compute deterministic icon cache key.
    static std::string compute_icon_cache_key(std::string_view path_or_ext, bool is_directory, bool large_icon);

    /// @summary Test helper: send `SimulateCrashTest` to worker, verify main process survives, and verify backoff restart.
    bool send_worker_crash_probe_for_test();

    void clear_memory_cache();
    void clear_disk_cache();

private:
    struct AsyncJob {
        enum class Kind : uint8_t { ImageThumb = 0, FolderComposite = 1, ShellIcon = 2 };
        Kind kind = Kind::ImageThumb;
        ThumbnailPriority priority = ThumbnailPriority::Visible;
        uint64_t epoch    = 0;
        uint64_t seq      = 0;
        std::string key;
        std::string path;
        int max_edge_px   = 96;
        bool is_dir       = false;
        bool large_icon   = false;
        bool is_video     = false;
    };

    std::filesystem::path cache_dir_;
    std::filesystem::path icons_override_dir_;
    std::atomic<bool> out_of_proc_enabled_{true};
    mutable std::mutex mutex_;
    mutable std::unordered_map<std::string, RgbaIconBitmap> mem_cache_;
    mutable std::unordered_set<std::string> failed_keys_;

    // Async priority queue & worker pool (§1.2: <= 2 concurrent video decodes, 0 UI blocking)
    mutable std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::vector<AsyncJob> pending_queue_;
    std::unordered_set<std::string> in_flight_keys_;
    std::vector<std::thread> pool_threads_;
    std::atomic<bool> shutting_down_{false};
    std::atomic<int> active_video_decodes_{0};
    std::atomic<uint64_t> viewport_epoch_{1};
    std::atomic<uint64_t> job_seq_{0};
    std::atomic<uint64_t> completed_jobs_{0};
    std::mutex cb_mutex_;
    std::function<void()> ready_cb_;

    // Out-of-proc worker supervisor state
    mutable std::mutex worker_mutex_;
    void* worker_proc_handle_ = nullptr;
    void* worker_pipe_handle_ = nullptr;
    uint32_t consecutive_deaths_ = 0;
    std::atomic<uint32_t> worker_restarts_{0};
    std::chrono::steady_clock::time_point next_allowed_spawn_{};

    void start_async_pool();
    void stop_async_pool();
    void async_worker_loop();
    void enqueue_job(AsyncJob job);

    bool ensure_worker_connected_unlocked();
    void teardown_worker_unlocked(bool record_death);
    bool call_worker_rpc(const core::ipc::WorkerFrame& req, core::ipc::WorkerFrame& resp_out, uint32_t timeout_ms);

    std::filesystem::path disk_cache_path(std::string_view key) const;
    bool read_disk_entry(const std::filesystem::path& file, RgbaIconBitmap& out) const;
    void write_disk_entry(const std::filesystem::path& file, const RgbaIconBitmap& bmp) const;
    static RgbaIconBitmap synthesize_fallback_icon(std::string_view ext_or_kind, bool is_dir);
};

} // namespace expstrap::shell
