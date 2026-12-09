#pragma once
/// @file ShellFileOperations.hpp
/// @brief Native COM `IFileOperation` implementation of `IFileOperationBackend`, plus `CF_HDROP` clipboard,
///        OLE drag-and-drop initiation, native Shell Properties fallback, and `BCrypt` SHA-256 acceleration.

#include "Expstrap/Core/FileOperations.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::shell {

class Win32ShellFileOperation final : public core::IFileOperationBackend {
public:
    explicit Win32ShellFileOperation(void* owner_hwnd = nullptr) noexcept : owner_hwnd_(owner_hwnd) {}
    void set_owner_hwnd(void* hwnd) noexcept { owner_hwnd_ = hwnd; }
    void set_use_windows_dialogs(bool use_win_ui) noexcept { use_windows_dialogs_ = use_win_ui; }
    void set_ops_logger(core::RotatingLogger* logger) noexcept { ops_logger_ = logger; }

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

    /// @summary Read UTF-8 text from the Windows clipboard (`CF_UNICODETEXT`); empty on failure.
    static bool clipboard_get_text(void* owner_hwnd, std::string& out_text);

    /// @summary Start native OLE drag-and-drop (`SHCreateShellItemArray` -> `IDataObject` + `CF_HDROP` -> `SHDoDragDrop`) for external & internal targets.
    static bool begin_shell_drag_drop(const std::vector<std::string>& paths);

    /// @summary Copy a dropped OLE data object into `destination_dir` using the shell copy engine
    ///          (`SHCreateShellItemArrayFromDataObject` + `IFileOperation::CopyItems`) — understands
    ///          CF_HDROP and CIDA PIDL arrays, including virtual 7-Zip items. Returns false when
    ///          the data object can't be mapped (caller falls back to manual path copy).
    static bool copy_dropped_data_object(void* owner_hwnd, void* data_object, std::string_view destination_dir);

    /// @summary Format a human-readable Windows/HRESULT error explanation for expstrap's error dialog (§3.2).
    static std::string describe_hresult_human(long hr);

    /// @summary Register/revoke a full OLE `IDropTarget` on `hwnd` supporting both standard `CF_HDROP`
    ///          AND virtual archive streams (`CFSTR_FILEDESCRIPTORW` / `CFSTR_FILEDESCRIPTORA` + `CFSTR_FILECONTENTS`
    ///          used by 7-Zip, WinRAR, and Outlook) (§1.9).
    struct DropHoverEvent {
        int client_x = 0;
        int client_y = 0;
        bool is_virtual_stream = false;
        size_t item_count      = 0;
    };
    using DropHoverCallback  = std::function<std::string(const DropHoverEvent& ev)>; // returns target folder path (or empty if invalid)
    using DropLeaveCallback  = std::function<void()>;
    using DropFilesCallback  = std::function<void(const std::vector<std::string>& paths, std::string_view dest_folder, bool force_copy)>;

    static void* register_ole_drop_target(
        void* hwnd,
        DropHoverCallback on_hover,
        DropLeaveCallback on_leave,
        DropFilesCallback on_drop);
    static void revoke_ole_drop_target(void* hwnd, void* drop_target_token);

    /// @summary Compute file SHA-256 using Windows `BCrypt` CNG API (falling back to `core::Sha256`).
    static bool compute_file_sha256(std::string_view path, std::string& out_hex, std::string* error_out = nullptr);

private:
    void* owner_hwnd_ = nullptr;
    bool use_windows_dialogs_ = false;
    core::RotatingLogger* ops_logger_ = nullptr;
    core::StdFsFileOperationBackend fallback_;
};

} // namespace expstrap::shell
