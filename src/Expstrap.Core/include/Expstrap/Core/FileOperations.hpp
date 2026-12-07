#pragma once
/// @file FileOperations.hpp
/// @brief Testable file-operation backend interface (`IFileOperationBackend`), undo/redo stack,
///        SHA-256 calculator, built-in dependency-free ZIP pack/unpack, and rotating structured logger.

#include "Expstrap/Core/Json.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core {

enum class ConflictResolution {
    RenameWithSuffix,
    Overwrite,
    Skip,
    Cancel
};

struct FileOpProgress {
    std::string operation_title;
    std::string current_item;
    uint64_t completed_items = 0;
    uint64_t total_items     = 0;
    uint64_t completed_bytes = 0;
    uint64_t total_bytes     = 0;
    bool cancelled           = false;
};

using FileOpProgressCallback = std::function<bool(const FileOpProgress&)>;
using ConflictPromptCallback = std::function<ConflictResolution(std::string_view src, std::string_view dst)>;

struct FileOpResult {
    bool success = true;
    bool aborted = false;
    std::string error_message;
    std::vector<std::string> produced_paths;
};

/// @summary Abstract backend implemented by `Win32ShellFileOperation` (`IFileOperation` COM) in production
///          and by `MockFileOperationBackend` / `StdFsFileOperationBackend` in cross-platform unit tests.
class IFileOperationBackend {
public:
    virtual ~IFileOperationBackend() = default;

    virtual FileOpResult copy_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution conflict_policy,
        FileOpProgressCallback progress = nullptr) = 0;

    virtual FileOpResult move_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution conflict_policy,
        FileOpProgressCallback progress = nullptr) = 0;

    virtual FileOpResult delete_items(
        const std::vector<std::string>& targets,
        bool recycle_bin,
        FileOpProgressCallback progress = nullptr) = 0;

    virtual FileOpResult rename_item(
        std::string_view target_path,
        std::string_view new_leaf_name) = 0;

    virtual FileOpResult create_folder(std::string_view folder_path) = 0;
    virtual FileOpResult create_empty_file(std::string_view file_path) = 0;
};

enum class UndoActionKind {
    CopyCreated,
    MovedItems,
    RenamedItem,
    CreatedFolder,
    CreatedFile
};

struct UndoRecord {
    UndoActionKind kind;
    std::vector<std::string> source_paths;
    std::vector<std::string> result_paths;
    std::string original_dir;
    std::string target_dir;
    std::string old_name;
    std::string new_name;
};

/// @summary High-level coordinator wrapping `IFileOperationBackend` with full Ctrl+Z / Ctrl+Y undo/redo support.
class FileOperationCoordinator {
public:
    explicit FileOperationCoordinator(IFileOperationBackend& backend) noexcept : backend_(backend) {}

    FileOpResult copy_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution policy = ConflictResolution::RenameWithSuffix,
        FileOpProgressCallback progress = nullptr);

    FileOpResult move_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution policy = ConflictResolution::RenameWithSuffix,
        FileOpProgressCallback progress = nullptr);

    FileOpResult delete_items(
        const std::vector<std::string>& targets,
        bool recycle_bin = true,
        FileOpProgressCallback progress = nullptr);

    FileOpResult rename_item(std::string_view target_path, std::string_view new_leaf_name);
    FileOpResult create_folder(std::string_view folder_path);
    FileOpResult create_empty_file(std::string_view file_path);

    bool can_undo() const noexcept { return !undo_stack_.empty(); }
    bool can_redo() const noexcept { return !redo_stack_.empty(); }
    FileOpResult undo();
    FileOpResult redo();

private:
    IFileOperationBackend& backend_;
    std::vector<UndoRecord> undo_stack_;
    std::vector<UndoRecord> redo_stack_;
};

/// @summary Portable std::filesystem implementation used for tests and non-COM fallback.
class StdFsFileOperationBackend final : public IFileOperationBackend {
public:
    FileOpResult copy_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution conflict_policy,
        FileOpProgressCallback progress = nullptr) override;

    FileOpResult move_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution conflict_policy,
        FileOpProgressCallback progress = nullptr) override;

    FileOpResult delete_items(
        const std::vector<std::string>& targets,
        bool recycle_bin,
        FileOpProgressCallback progress = nullptr) override;

    FileOpResult rename_item(std::string_view target_path, std::string_view new_leaf_name) override;
    FileOpResult create_folder(std::string_view folder_path) override;
    FileOpResult create_empty_file(std::string_view file_path) override;
};

/// @summary Pure C++20 FIPS 180-4 SHA-256 implementation (augmented on Windows by BCrypt when desired).
class Sha256 {
public:
    static std::string hash_bytes_hex(const uint8_t* data, size_t len) noexcept;
    static std::string hash_string_hex(std::string_view text) noexcept {
        return hash_bytes_hex(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    }
    static bool hash_file_hex(const std::filesystem::path& file_path, std::string& out_hex, std::string* error_out = nullptr);
};

/// @summary Built-in zero-dependency ZIP archive writer and extractor (PKZIP APPNOTE 6.3 STORE + raw DEFLATE reader).
class ZipArchive {
public:
    static bool compress_to_zip(
        const std::vector<std::filesystem::path>& input_paths,
        const std::filesystem::path& output_zip_path,
        std::string* error_out = nullptr);

    static bool extract_zip(
        const std::filesystem::path& zip_path,
        const std::filesystem::path& destination_dir,
        std::string* error_out = nullptr);
};

/// @summary Portable rotating structured JSON-lines logger (`expstrap/data/logs/expstrap.log`).
class RotatingLogger {
public:
    explicit RotatingLogger(
        std::filesystem::path log_file_path = {},
        size_t max_bytes = 2 * 1024 * 1024,
        int max_files = 3,
        bool enabled = true);

    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }
    bool is_enabled() const noexcept { return enabled_; }

    void log(std::string_view level, std::string_view component, std::string_view message);

private:
    std::filesystem::path log_path_;
    size_t max_bytes_;
    int max_files_;
    bool enabled_;
    std::mutex mutex_;

    void rotate_if_needed_unlocked();
};

/// @summary Portable settings model stored at `expstrap/data/settings.json`.
struct AppSettings {
    bool first_run_completed          = false;
    std::string theme_id              = "default";
    std::string default_start_folder  = "shell:Home";
    bool enable_native_shell_menu     = true;
    std::string language              = "en-US";
    bool restore_last_session         = true;
    bool show_hidden_files            = false;
    bool show_system_files            = false;
    bool show_preview_pane            = true;
    bool show_sidebar                 = true;
    bool dual_pane                    = false;
    bool always_on_top                = false;
    bool enable_global_hotkey         = false;
    std::string global_hotkey         = "Win+Shift+E";
    bool logging_enabled              = true;
    std::vector<std::string> pinned_folders;
    std::vector<std::string> recent_folders;

    static bool from_json_string(std::string_view text, AppSettings& out, std::string* error_out = nullptr);
    std::string to_json_string(int indent = 2) const;
};

} // namespace expstrap::core
