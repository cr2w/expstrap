#pragma once
/// @file ShellFileOperations.hpp
/// @brief Native COM `IFileOperation` implementation of `IFileOperationBackend`, plus `CF_HDROP` clipboard,
///        OLE drag-and-drop initiation, native Shell Properties fallback, and `BCrypt` SHA-256 acceleration.

#include "Expstrap/Core/FileOperations.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace expstrap::shell {

class Win32ShellFileOperation final : public core::IFileOperationBackend {
public:
    explicit Win32ShellFileOperation(void* owner_hwnd = nullptr) noexcept : owner_hwnd_(owner_hwnd) {}
    void set_owner_hwnd(void* hwnd) noexcept { owner_hwnd_ = hwnd; }

    core::FileOpResult copy_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        core::ConflictResolution conflict_policy,
        core::FileOpProgressCallback progress = nullptr) override;

    core::FileOpResult move_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        core::ConflictResolution conflict_policy,
        core::FileOpProgressCallback progress = nullptr) override;

    core::FileOpResult delete_items(
        const std::vector<std::string>& targets,
        bool recycle_bin,
        core::FileOpProgressCallback progress = nullptr) override;

    core::FileOpResult rename_item(
        std::string_view target_path,
        std::string_view new_leaf_name) override;

    core::FileOpResult create_folder(std::string_view folder_path) override;
    core::FileOpResult create_empty_file(std::string_view file_path) override;

    /// @summary Open the native Windows Shell file/folder Properties dialog (`SEE_MASK_INVOKEIDLIST` "properties").
    static bool show_system_properties(void* owner_hwnd, std::string_view target_path);

    /// @summary Copy file paths to clipboard as `CF_HDROP` (+ Preferred DropEffect for cut vs copy).
    static bool clipboard_set_files(void* owner_hwnd, const std::vector<std::string>& paths, bool is_cut);

    /// @summary Read file paths from clipboard (`CF_HDROP`), returning paths and setting `*is_cut_out`.
    static std::vector<std::string> clipboard_get_files(void* owner_hwnd, bool* is_cut_out = nullptr);

    /// @summary Copy UTF-8 text to the Windows clipboard (`CF_UNICODETEXT`).
    static bool clipboard_set_text(void* owner_hwnd, std::string_view text);

    /// @summary Start native OLE drag-and-drop (`SHCreateShellItemArray` -> `IDataObject` -> `SHDoDragDrop`) for external & internal targets.
    static bool begin_shell_drag_drop(const std::vector<std::string>& paths);

    /// @summary Compute file SHA-256 using Windows `BCrypt` CNG API (falling back to `core::Sha256`).
    static bool compute_file_sha256(std::string_view path, std::string& out_hex, std::string* error_out = nullptr);

private:
    void* owner_hwnd_ = nullptr;
    core::StdFsFileOperationBackend fallback_;
};

} // namespace expstrap::shell
