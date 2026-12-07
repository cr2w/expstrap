#pragma once
/// @file ShellEnumerator.hpp
/// @brief High-speed Windows directory enumeration (`FindFirstFileExW` + `FindExInfoBasic` + `FIND_FIRST_EX_LARGE_FETCH`),
///        drive discovery with free-space indicators, live `ReadDirectoryChangesW` folder watcher, and Windows Search
///        index (`SystemIndex`) + cancellable async recursive search.

#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/SearchIndex.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace expstrap::shell {

struct DriveInfo {
    std::string root_path;   // "C:\"
    std::string label;       // "Local Disk (C:)"
    std::string fs_name;     // "NTFS"
    uint64_t total_bytes = 0;
    uint64_t free_bytes  = 0;
    bool is_removable    = false;
    bool is_network      = false;

    double used_ratio() const noexcept {
        if (total_bytes == 0) return 0.0;
        const uint64_t used = total_bytes > free_bytes ? (total_bytes - free_bytes) : 0;
        return static_cast<double>(used) / static_cast<double>(total_bytes);
    }
};

struct QuickLink {
    std::string label;
    std::string icon;
    std::string target_path;
    bool is_cloud = false;
};

class ShellEnumerator {
public:
    /// @summary Enumerate `directory_path` using `FindFirstFileExW(..., FindExInfoBasic, ..., FIND_FIRST_EX_LARGE_FETCH)`
    ///          with `\\?\` long-path support.
    static std::vector<core::FileEntry> enumerate_directory(
        std::string_view directory_path,
        bool include_hidden,
        bool include_system,
        double* elapsed_ms_out = nullptr);

    /// @summary Discover logical drives (`GetLogicalDrives` + `GetDiskFreeSpaceExW` + `GetVolumeInformationW`).
    static std::vector<DriveInfo> list_drives();

    /// @summary Discover standard Windows quick links (Desktop, Downloads, Documents, Pictures, Music, Videos, Recycle Bin, Network).
    static std::vector<QuickLink> list_quick_links();

    /// @summary Return current user profile directory (UTF-8).
    static std::string user_profile_directory();

    /// @summary Check whether Voidtools Everything IPC window (`EVERYTHING_TASKBAR_NOTIFICATION`) or `es.exe` is available.
    static bool is_everything_available();

    /// @summary 3-tier search engine (§3.1):
    ///          Tier 1: Voidtools Everything IPC / `es.exe` (UTF-16 wide, instant <10 ms, full Russian/CJK/emoji)
    ///          Tier 2: Windows Search `SystemIndex` OLE DB
    ///          Tier 3: expstrap's own `LocalSearchIndex` (<50 ms) or live cancellable directory walk
    static std::vector<core::FileEntry> search_three_tier(
        std::string_view root_dir,
        bool recursive,
        const core::SearchQuery& query,
        const std::atomic<bool>& cancel_token,
        bool allow_everything,
        bool allow_windows_index,
        core::LocalSearchIndex* local_index,
        size_t max_results = 2000,
        core::SearchTier* tier_used_out = nullptr,
        double* elapsed_ms_out = nullptr);

    /// @summary Legacy wrapper forwarding to `search_three_tier`.
    static std::vector<core::FileEntry> search_directory(
        std::string_view root_dir,
        const core::SearchQuery& query,
        const std::atomic<bool>& cancel_token,
        size_t max_results = 2000,
        bool* used_windows_index_out = nullptr);
};

/// @summary Live directory change watcher using `ReadDirectoryChangesW` on a dedicated background thread.
class DirectoryWatcher {
public:
    using ChangeCallback = std::function<void()>;

    DirectoryWatcher() = default;
    ~DirectoryWatcher() { stop(); }

    DirectoryWatcher(const DirectoryWatcher&) = delete;
    DirectoryWatcher& operator=(const DirectoryWatcher&) = delete;

    void watch(std::string_view directory_path, ChangeCallback on_change);
    void stop();

private:
    std::atomic<bool> stop_flag_{false};
    std::thread worker_;
#if defined(_WIN32)
    void* cancel_event_ = nullptr;
#endif
};

} // namespace expstrap::shell
