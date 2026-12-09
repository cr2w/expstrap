#include "ShellFileOperations.hpp"
#include "WinUtils.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>

#if defined(_WIN32)
  #include <shlobj.h>
  #include <shobjidl.h>
  #include <shellapi.h>
  #include <ole2.h>
  #include <bcrypt.h>
#endif

namespace expstrap::shell {

#if defined(_WIN32)
namespace {

class ProgressSink final : public IFileOperationProgressSink {
public:
    ProgressSink(
        std::string title,
        core::FileOpProgressCallback cb,
        std::vector<std::string>& produced_out)
        : title_(std::move(title)), cb_(std::move(cb)), produced_(produced_out) {}

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IFileOperationProgressSink) {
            *ppv = static_cast<IFileOperationProgressSink*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_count_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --ref_count_;
        if (r == 0) delete this;
        return r;
    }

    // IFileOperationProgressSink
    HRESULT STDMETHODCALLTYPE StartOperations() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT hrRename, IShellItem* psiNewlyCreated) override {
        if (SUCCEEDED(hrRename) && psiNewlyCreated) record_item(psiNewlyCreated);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreMoveItem(DWORD, IShellItem* psiItem, IShellItem*, LPCWSTR) override {
        return report_item(psiItem);
    }
    HRESULT STDMETHODCALLTYPE PostMoveItem(DWORD, IShellItem* psiItem, IShellItem*, LPCWSTR, HRESULT hrMove, IShellItem* psiNewlyCreated) override {
        if (FAILED(hrMove)) record_failure(psiItem, hrMove);
        else if (psiNewlyCreated) record_item(psiNewlyCreated);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreCopyItem(DWORD, IShellItem* psiItem, IShellItem*, LPCWSTR) override {
        return report_item(psiItem);
    }
    HRESULT STDMETHODCALLTYPE PostCopyItem(DWORD, IShellItem* psiItem, IShellItem*, LPCWSTR, HRESULT hrCopy, IShellItem* psiNewlyCreated) override {
        if (FAILED(hrCopy)) record_failure(psiItem, hrCopy);
        else if (psiNewlyCreated) record_item(psiNewlyCreated);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD, IShellItem* psiItem) override {
        return report_item(psiItem);
    }
    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD, IShellItem* psiItem, HRESULT hrDelete, IShellItem*) override {
        if (FAILED(hrDelete)) record_failure(psiItem, hrDelete);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostNewItem(DWORD, IShellItem* psiItem, LPCWSTR, LPCWSTR, DWORD, HRESULT hrNew, IShellItem* psiNewItem) override {
        if (FAILED(hrNew)) record_failure(psiItem, hrNew);
        else if (psiNewItem) record_item(psiNewItem);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT iWorkTotal, UINT iWorkSoFar) override {
        total_work_ = iWorkTotal;
        done_work_  = iWorkSoFar;
        if (cb_) {
            core::FileOpProgress p;
            p.operation_title = title_;
            p.current_item = current_item_;
            p.completed_items = done_work_;
            p.total_items = total_work_;
            if (!cb_(p)) {
                cancelled_ = true;
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ResetTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override { return S_OK; }

    struct ItemFailure { std::string leaf; long hr; };
    bool was_cancelled() const noexcept { return cancelled_; }
    const std::vector<ItemFailure>& failures() const noexcept { return item_failures_; }

private:
    std::atomic<ULONG> ref_count_{1};
    std::string title_;
    core::FileOpProgressCallback cb_;
    std::vector<std::string>& produced_;
    std::string current_item_;
    UINT total_work_ = 0;
    UINT done_work_  = 0;
    bool cancelled_  = false;
    std::vector<ItemFailure> item_failures_;

    HRESULT report_item(IShellItem* psi) {
        if (psi) {
            PWSTR name = nullptr;
            if (SUCCEEDED(psi->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) {
                current_item_ = win::wide_to_utf8(name);
                CoTaskMemFree(name);
            }
        }
        if (cb_) {
            core::FileOpProgress p{title_, current_item_, done_work_, total_work_, 0, 0, false};
            if (!cb_(p)) {
                cancelled_ = true;
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
        }
        return S_OK;
    }

    void record_failure(IShellItem* psiItem, long hr) {
        std::string leaf;
        if (psiItem) {
            PWSTR name = nullptr;
            if (SUCCEEDED(psiItem->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) {
                leaf = win::wide_to_utf8(name);
                CoTaskMemFree(name);
            }
        }
        item_failures_.push_back({leaf, hr});
    }

    void record_item(IShellItem* psi) {
        PWSTR fpath = nullptr;
        if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &fpath)) && fpath) {
            produced_.push_back(core::PathUtils::normalize_windows_path(win::wide_to_utf8(fpath)));
            CoTaskMemFree(fpath);
        }
    }
};

bool is_generic_hresult(long hr) noexcept {
    const unsigned long u = static_cast<unsigned long>(hr);
    return u == 0x80004005ul   // E_FAIL
        || u == 0x8000FFFFul   // E_UNEXPECTED
        || u == 0x8007139Ful;  // HRESULT_FROM_WIN32(ERROR_INVALID_FUNCTION) rarely carries cause either
}

std::string describe_failure_from_sink(const std::vector<ProgressSink::ItemFailure>& failures) {
    if (failures.empty()) return {};
    const auto& f = failures.front();
    std::string msg = f.leaf.empty() ? Win32ShellFileOperation::describe_hresult_human(f.hr)
                                     : f.leaf + ": " + Win32ShellFileOperation::describe_hresult_human(f.hr);
    if (failures.size() > 1) {
        msg += " (+" + std::to_string(failures.size() - 1) + " more item(s) failed the same operation)";
    }
    return msg;
}

IShellItem* create_shell_item(std::string_view utf8_path) {
    const std::string norm = core::PathUtils::normalize_windows_path(utf8_path);
    const std::wstring wide = win::utf8_to_wide(norm);
    IShellItem* item = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(wide.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        return item;
    }
    // Try \\?\ extended path for >260 char paths
    const std::wstring wlong = win::utf8_to_wide(core::PathUtils::to_extended_long_path(norm));
    SHCreateItemFromParsingName(wlong.c_str(), nullptr, IID_PPV_ARGS(&item));
    return item;
}

DWORD build_fof_flags(core::ConflictResolution policy, bool allow_undo, bool use_windows_dialogs) noexcept {
    // §3.2: By default `use_windows_dialogs` is FALSE so expstrap shows its own themed progress & error dialogs (`FOF_NO_UI`).
    // When the user explicitly toggles "Use Windows Native Progress Dialogs" ON in Settings, omit `FOF_NO_UI`!
    DWORD flags = FOFX_EARLYFAILURE;
    if (!use_windows_dialogs) {
        flags |= FOF_NO_UI;
    }
    if (allow_undo) {
        flags |= FOFX_ADDUNDORECORD | FOF_ALLOWUNDO;
    }
    if (policy == core::ConflictResolution::RenameWithSuffix) {
        flags |= FOF_RENAMEONCOLLISION;
    } else if (policy == core::ConflictResolution::Overwrite) {
        flags |= FOF_NOCONFIRMATION;
    }
    return flags;
}

} // namespace
#endif

std::string Win32ShellFileOperation::describe_hresult_human(long hr) {
    const unsigned long uhr = static_cast<unsigned long>(hr);
    char code[24];
    std::snprintf(code, sizeof(code), "0x%08lX", uhr);
    std::string reason;
    if (uhr == 0x80070005ul)      reason = "Access denied — check folder permissions or administrator rights.";
    else if (uhr == 0x80070020ul) reason = "The file is currently open or locked by another application.";
    else if (uhr == 0x80070070ul) reason = "Not enough free disk space on the destination drive.";
    else if (uhr == 0x800700CEul) reason = "The file path or name exceeds filesystem limits.";
    else if (uhr == 0x80070002ul || uhr == 0x80070003ul) reason = "The source file or folder no longer exists.";
    else if (uhr == 0x80070050ul || uhr == 0x800700B7ul) reason = "An item with the same name already exists at the destination.";
    else if (uhr == 0x80070091ul) reason = "The directory is not empty.";
    else if (uhr == 0x80070035ul) reason = "The network path was not found.";
    else if (uhr == 0x8007003Bul) reason = "A network error occurred while accessing the path.";
    else if (uhr == 0x80070052ul) reason = "The directory is full — no space left on the device.";
    else if (uhr == 0x80070015ul) reason = "The device is not ready.";
    else if (uhr == 0x800700C1ul) reason = "This file is not a valid program or command.";
    else if (uhr == 0x8007007Eul) reason = "A required system file is missing or could not be loaded.";
    else {
#if defined(_WIN32)
        wchar_t msg[512]{};
        const DWORD n = FormatMessageW(
            FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
            nullptr, static_cast<DWORD>(hr), 0, msg, 511, nullptr);
        if (n > 0) {
            reason = win::wide_to_utf8(std::wstring_view(msg, n));
            while (!reason.empty() && (reason.back() == '\r' || reason.back() == '\n' || reason.back() == ' ')) {
                reason.pop_back();
            }
        }
#endif
        if (reason.empty()) reason = "The operation could not be completed by the filesystem.";
    }
    return reason + " (" + code + ")";
}

core::FileOpResult Win32ShellFileOperation::copy_items(
    const std::vector<std::string>& sources,
    std::string_view destination_dir,
    core::ConflictResolution conflict_policy,
    core::FileOpProgressCallback progress) {
#if defined(_WIN32)
    IFileOperation* pfo = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo))) && pfo) {
        core::FileOpResult res;
        if (owner_hwnd_) pfo->SetOwnerWindow(static_cast<HWND>(owner_hwnd_));
        pfo->SetOperationFlags(build_fof_flags(conflict_policy, true, use_windows_dialogs_));

        auto* sink = new ProgressSink("Copying Items", std::move(progress), res.produced_paths);
        DWORD cookie = 0;
        pfo->Advise(sink, &cookie);

        IShellItem* dst_item = create_shell_item(destination_dir);
        if (!dst_item) {
            pfo->Unadvise(cookie);
            sink->Release();
            pfo->Release();
            auto fb = fallback_.copy_items(sources, destination_dir, conflict_policy, nullptr);
            if (ops_logger_) ops_logger_->log_file_op("copy", sources, destination_dir, fb.success ? 0u : 1u, fb.error_message);
            return fb;
        }

        for (const auto& s : sources) {
            if (IShellItem* si = create_shell_item(s)) {
                pfo->CopyItem(si, dst_item, nullptr, nullptr);
                si->Release();
            }
        }
        const HRESULT hr = pfo->PerformOperations();
        BOOL aborted = FALSE;
        pfo->GetAnyOperationsAborted(&aborted);
        res.aborted = aborted || sink->was_cancelled();
        res.success = SUCCEEDED(hr) && !res.aborted;
        if (!res.success && !res.aborted) {
            const std::string exact = describe_failure_from_sink(sink->failures());
            if (!exact.empty()) {
                res.error_message = exact;
            } else if (is_generic_hresult(hr)) {
                res.error_reason_unknown = true;
                res.error_message = "The Windows shell reported a generic failure with no per-item detail. " + describe_hresult_human(hr);
            } else {
                res.error_message = describe_hresult_human(hr);
            }
        }
        if (ops_logger_) {
            ops_logger_->log_file_op("copy", sources, destination_dir, res.success ? 0u : static_cast<uint32_t>(hr), res.error_message);
        }

        dst_item->Release();
        pfo->Unadvise(cookie);
        sink->Release();
        pfo->Release();
        return res;
    }
#endif
    auto fb = fallback_.copy_items(sources, destination_dir, conflict_policy, std::move(progress));
    if (ops_logger_) ops_logger_->log_file_op("copy", sources, destination_dir, fb.success ? 0u : 1u, fb.error_message);
    return fb;
}

core::FileOpResult Win32ShellFileOperation::move_items(
    const std::vector<std::string>& sources,
    std::string_view destination_dir,
    core::ConflictResolution conflict_policy,
    core::FileOpProgressCallback progress) {
#if defined(_WIN32)
    IFileOperation* pfo = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo))) && pfo) {
        core::FileOpResult res;
        if (owner_hwnd_) pfo->SetOwnerWindow(static_cast<HWND>(owner_hwnd_));
        pfo->SetOperationFlags(build_fof_flags(conflict_policy, true, use_windows_dialogs_));

        auto* sink = new ProgressSink("Moving Items", std::move(progress), res.produced_paths);
        DWORD cookie = 0;
        pfo->Advise(sink, &cookie);

        IShellItem* dst_item = create_shell_item(destination_dir);
        if (!dst_item) {
            pfo->Unadvise(cookie);
            sink->Release();
            pfo->Release();
            auto fb = fallback_.move_items(sources, destination_dir, conflict_policy, nullptr);
            if (ops_logger_) ops_logger_->log_file_op("move", sources, destination_dir, fb.success ? 0u : 1u, fb.error_message);
            return fb;
        }

        for (const auto& s : sources) {
            if (IShellItem* si = create_shell_item(s)) {
                pfo->MoveItem(si, dst_item, nullptr, nullptr);
                si->Release();
            }
        }
        const HRESULT hr = pfo->PerformOperations();
        BOOL aborted = FALSE;
        pfo->GetAnyOperationsAborted(&aborted);
        res.aborted = aborted || sink->was_cancelled();
        res.success = SUCCEEDED(hr) && !res.aborted;
        if (!res.success && !res.aborted) {
            const std::string exact = describe_failure_from_sink(sink->failures());
            if (!exact.empty()) {
                res.error_message = exact;
            } else if (is_generic_hresult(hr)) {
                res.error_reason_unknown = true;
                res.error_message = "The Windows shell reported a generic failure with no per-item detail. " + describe_hresult_human(hr);
            } else {
                res.error_message = describe_hresult_human(hr);
            }
        }
        if (ops_logger_) {
            ops_logger_->log_file_op("move", sources, destination_dir, res.success ? 0u : static_cast<uint32_t>(hr), res.error_message);
        }

        dst_item->Release();
        pfo->Unadvise(cookie);
        sink->Release();
        pfo->Release();
        return res;
    }
#endif
    auto fb = fallback_.move_items(sources, destination_dir, conflict_policy, std::move(progress));
    if (ops_logger_) ops_logger_->log_file_op("move", sources, destination_dir, fb.success ? 0u : 1u, fb.error_message);
    return fb;
}

core::FileOpResult Win32ShellFileOperation::delete_items(
    const std::vector<std::string>& targets,
    bool recycle_bin,
    core::FileOpProgressCallback progress) {
#if defined(_WIN32)
    IFileOperation* pfo = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo))) && pfo) {
        core::FileOpResult res;
        if (owner_hwnd_) pfo->SetOwnerWindow(static_cast<HWND>(owner_hwnd_));
        DWORD flags = (use_windows_dialogs_ ? 0u : FOF_NO_UI) | FOF_NOCONFIRMATION;
        if (recycle_bin) {
            flags |= FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE | FOFX_ADDUNDORECORD;
        }
        pfo->SetOperationFlags(flags);

        auto* sink = new ProgressSink(recycle_bin ? "Recycling Items" : "Deleting Permanently", std::move(progress), res.produced_paths);
        DWORD cookie = 0;
        pfo->Advise(sink, &cookie);

        for (const auto& t : targets) {
            if (IShellItem* si = create_shell_item(t)) {
                pfo->DeleteItem(si, nullptr);
                si->Release();
            }
        }
        const HRESULT hr = pfo->PerformOperations();
        BOOL aborted = FALSE;
        pfo->GetAnyOperationsAborted(&aborted);
        res.aborted = aborted || sink->was_cancelled();
        res.success = SUCCEEDED(hr) && !res.aborted;
        if (!res.success && !res.aborted) {
            const std::string exact = describe_failure_from_sink(sink->failures());
            if (!exact.empty()) {
                res.error_message = exact;
            } else if (is_generic_hresult(hr)) {
                res.error_reason_unknown = true;
                res.error_message = "The Windows shell reported a generic failure with no per-item detail. " + describe_hresult_human(hr);
            } else {
                res.error_message = describe_hresult_human(hr);
            }
        }
        if (ops_logger_) {
            ops_logger_->log_file_op(recycle_bin ? "recycle" : "delete", targets, "", res.success ? 0u : static_cast<uint32_t>(hr), res.error_message);
        }

        pfo->Unadvise(cookie);
        sink->Release();
        pfo->Release();
        return res;
    }
#endif
    auto fb = fallback_.delete_items(targets, recycle_bin, std::move(progress));
    if (ops_logger_) ops_logger_->log_file_op("delete", targets, "", fb.success ? 0u : 1u, fb.error_message);
    return fb;
}

core::FileOpResult Win32ShellFileOperation::rename_item(
    std::string_view target_path,
    std::string_view new_leaf_name) {
#if defined(_WIN32)
    IFileOperation* pfo = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo))) && pfo) {
        core::FileOpResult res;
        if (owner_hwnd_) pfo->SetOwnerWindow(static_cast<HWND>(owner_hwnd_));
        pfo->SetOperationFlags(FOF_NO_UI | FOFX_ADDUNDORECORD | FOF_ALLOWUNDO);

        auto* sink = new ProgressSink("Renaming", nullptr, res.produced_paths);
        DWORD cookie = 0;
        pfo->Advise(sink, &cookie);

        if (IShellItem* si = create_shell_item(target_path)) {
            const std::wstring wnew = win::utf8_to_wide(new_leaf_name);
            pfo->RenameItem(si, wnew.c_str(), nullptr);
            si->Release();
        }
        const HRESULT hr = pfo->PerformOperations();
        res.success = SUCCEEDED(hr);
        if (!res.success) {
            const std::string exact = describe_failure_from_sink(sink->failures());
            if (!exact.empty())                    res.error_message = exact;
            else if (is_generic_hresult(hr))       { res.error_reason_unknown = true; res.error_message = "The Windows shell reported a generic failure with no per-item detail. " + describe_hresult_human(hr); }
            else                                   res.error_message = describe_hresult_human(hr);
        }

        pfo->Unadvise(cookie);
        sink->Release();
        pfo->Release();
        if (res.success) return res;
    }
#endif
    return fallback_.rename_item(target_path, new_leaf_name);
}

core::FileOpResult Win32ShellFileOperation::create_folder(std::string_view folder_path) {
#if defined(_WIN32)
    const std::string parent = core::PathUtils::parent_path(folder_path);
    const std::string leaf   = core::PathUtils::file_name(folder_path);
    IFileOperation* pfo = nullptr;
    if (!parent.empty() && SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo))) && pfo) {
        core::FileOpResult res;
        pfo->SetOperationFlags(FOF_NO_UI | FOF_RENAMEONCOLLISION | FOFX_ADDUNDORECORD | FOF_ALLOWUNDO);
        auto* sink = new ProgressSink("New Folder", nullptr, res.produced_paths);
        DWORD cookie = 0;
        pfo->Advise(sink, &cookie);

        if (IShellItem* parent_si = create_shell_item(parent)) {
            const std::wstring wleaf = win::utf8_to_wide(leaf);
            pfo->NewItem(parent_si, FILE_ATTRIBUTE_DIRECTORY, wleaf.c_str(), nullptr, nullptr);
            parent_si->Release();
        }
        const HRESULT hr = pfo->PerformOperations();
        res.success = SUCCEEDED(hr);
        pfo->Unadvise(cookie);
        sink->Release();
        pfo->Release();
        if (res.success) return res;
    }
#endif
    return fallback_.create_folder(folder_path);
}

core::FileOpResult Win32ShellFileOperation::create_empty_file(std::string_view file_path) {
#if defined(_WIN32)
    const std::string parent = core::PathUtils::parent_path(file_path);
    const std::string leaf   = core::PathUtils::file_name(file_path);
    IFileOperation* pfo = nullptr;
    if (!parent.empty() && SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo))) && pfo) {
        core::FileOpResult res;
        pfo->SetOperationFlags(FOF_NO_UI | FOF_RENAMEONCOLLISION | FOFX_ADDUNDORECORD | FOF_ALLOWUNDO);
        auto* sink = new ProgressSink("New File", nullptr, res.produced_paths);
        DWORD cookie = 0;
        pfo->Advise(sink, &cookie);

        if (IShellItem* parent_si = create_shell_item(parent)) {
            const std::wstring wleaf = win::utf8_to_wide(leaf);
            pfo->NewItem(parent_si, FILE_ATTRIBUTE_NORMAL, wleaf.c_str(), nullptr, nullptr);
            parent_si->Release();
        }
        const HRESULT hr = pfo->PerformOperations();
        res.success = SUCCEEDED(hr);
        pfo->Unadvise(cookie);
        sink->Release();
        pfo->Release();
        if (res.success) return res;
    }
#endif
    return fallback_.create_empty_file(file_path);
}

bool Win32ShellFileOperation::show_system_properties(void* owner_hwnd, std::string_view target_path) {
#if defined(_WIN32)
    const std::wstring wpath = win::utf8_to_wide(core::PathUtils::normalize_windows_path(target_path));
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask  = SEE_MASK_INVOKEIDLIST;
    sei.hwnd   = static_cast<HWND>(owner_hwnd);
    sei.lpVerb = L"properties";
    sei.lpFile = wpath.c_str();
    sei.nShow  = SW_SHOW;
    return ShellExecuteExW(&sei) != FALSE;
#else
    (void)owner_hwnd;
    (void)target_path;
    return false;
#endif
}

bool Win32ShellFileOperation::clipboard_set_files(void* owner_hwnd, const std::vector<std::string>& paths, bool is_cut) {
#if defined(_WIN32)
    if (paths.empty()) return false;
    std::wstring double_null_list;
    for (const auto& p : paths) {
        double_null_list += win::utf8_to_wide(core::PathUtils::normalize_windows_path(p));
        double_null_list.push_back(L'\0');
    }
    double_null_list.push_back(L'\0');

    const size_t drop_bytes = sizeof(DROPFILES) + double_null_list.size() * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GHND, drop_bytes);
    if (!hMem) return false;

    auto* df = static_cast<DROPFILES*>(GlobalLock(hMem));
    if (!df) {
        GlobalFree(hMem);
        return false;
    }
    df->pFiles = sizeof(DROPFILES);
    df->fWide  = TRUE;
    std::memcpy(reinterpret_cast<uint8_t*>(df) + sizeof(DROPFILES),
                double_null_list.data(),
                double_null_list.size() * sizeof(wchar_t));
    GlobalUnlock(hMem);

    if (!OpenClipboard(static_cast<HWND>(owner_hwnd))) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    SetClipboardData(CF_HDROP, hMem);

    const UINT cf_effect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (HGLOBAL hEff = GlobalAlloc(GHND, sizeof(DWORD))) {
        if (auto* pdw = static_cast<DWORD*>(GlobalLock(hEff))) {
            *pdw = is_cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
            GlobalUnlock(hEff);
            SetClipboardData(cf_effect, hEff);
        } else {
            GlobalFree(hEff);
        }
    }
    CloseClipboard();
    return true;
#else
    (void)owner_hwnd; (void)paths; (void)is_cut;
    return false;
#endif
}

std::vector<std::string> Win32ShellFileOperation::clipboard_get_files(void* owner_hwnd, bool* is_cut_out) {
    std::vector<std::string> out;
    if (is_cut_out) *is_cut_out = false;
#if defined(_WIN32)
    if (!IsClipboardFormatAvailable(CF_HDROP)) return out;
    if (!OpenClipboard(static_cast<HWND>(owner_hwnd))) return out;

    if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
        const UINT count = DragQueryFileW(static_cast<HDROP>(hDrop), 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; ++i) {
            const UINT len = DragQueryFileW(static_cast<HDROP>(hDrop), i, nullptr, 0);
            std::wstring wbuf(len + 1, L'\0');
            DragQueryFileW(static_cast<HDROP>(hDrop), i, wbuf.data(), len + 1);
            wbuf.resize(len);
            out.push_back(core::PathUtils::normalize_windows_path(win::wide_to_utf8(wbuf)));
        }
    }

    if (is_cut_out) {
        const UINT cf_effect = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
        if (HANDLE hEff = GetClipboardData(cf_effect)) {
            if (const auto* pdw = static_cast<const DWORD*>(GlobalLock(hEff))) {
                *is_cut_out = (*pdw & DROPEFFECT_MOVE) != 0;
                GlobalUnlock(hEff);
            }
        }
    }
    CloseClipboard();
#else
    (void)owner_hwnd;
#endif
    return out;
}

bool Win32ShellFileOperation::clipboard_get_text(void* owner_hwnd, std::string& out_text) {
    out_text.clear();
#if defined(_WIN32)
    if (!OpenClipboard(static_cast<HWND>(owner_hwnd))) return false;
    const HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (!h) { CloseClipboard(); return false; }
    bool ok = false;
    if (auto* src = static_cast<const wchar_t*>(GlobalLock(h))) {
        const size_t wlen = std::wcslen(src);
        if (wlen > 0) {
            out_text = win::wide_to_utf8(std::wstring_view(src, wlen));
            // Collapse embedded newlines: this feeds single-line text fields (rename, search, address).
            for (auto& ch : out_text) { if (ch == '\n' || ch == '\r') ch = ' '; }
            ok = true;
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return ok;
#else
    (void)owner_hwnd;
    return false;
#endif
}

bool Win32ShellFileOperation::clipboard_set_text(void* owner_hwnd, std::string_view text) {
#if defined(_WIN32)
    const std::wstring wide = win::utf8_to_wide(text);
    const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GHND, bytes);
    if (!hMem) return false;
    if (auto* dst = static_cast<wchar_t*>(GlobalLock(hMem))) {
        std::memcpy(dst, wide.c_str(), bytes);
        GlobalUnlock(hMem);
    }
    if (!OpenClipboard(static_cast<HWND>(owner_hwnd))) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();
    SetClipboardData(CF_UNICODETEXT, hMem);
    CloseClipboard();
    return true;
#else
    (void)owner_hwnd; (void)text;
    return false;
#endif
}

bool Win32ShellFileOperation::copy_dropped_data_object(void* owner_hwnd, void* data_object, std::string_view destination_dir) {
#if defined(_WIN32)
    auto* data = static_cast<IDataObject*>(data_object);
    if (!data) return false;

    IShellItemArray* items = nullptr;
    if (FAILED(SHCreateShellItemArrayFromDataObject(data, IID_PPV_ARGS(&items))) || !items) {
        return false;
    }
    IShellItem* dst_item = create_shell_item(destination_dir);
    if (!dst_item) {
        items->Release();
        return false;
    }

    IFileOperation* pfo = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo))) && pfo) {
        if (owner_hwnd) pfo->SetOwnerWindow(static_cast<HWND>(owner_hwnd));
        // Show the shell progress dialog: the drop handler runs synchronously on the UI thread, and big
        // 7-Zip extractions need visible feedback (Explorer does the same).
        pfo->SetOperationFlags(build_fof_flags(core::ConflictResolution::RenameWithSuffix, true, /*use_windows_dialogs=*/true));
        const HRESULT hr_copy = pfo->CopyItems(items, dst_item);
        if (SUCCEEDED(hr_copy)) {
            ok = SUCCEEDED(pfo->PerformOperations());
        }
        pfo->Release();
    }

    dst_item->Release();
    items->Release();
    return ok;
#else
    (void)owner_hwnd; (void)data_object; (void)destination_dir;
    return false;
#endif
}

bool Win32ShellFileOperation::begin_shell_drag_drop(const std::vector<std::string>& paths) {
#if defined(_WIN32)
    if (paths.empty()) return false;
    std::vector<PIDLIST_ABSOLUTE> pidls;
    pidls.reserve(paths.size());
    for (const auto& p : paths) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        const std::wstring wp = win::utf8_to_wide(core::PathUtils::normalize_windows_path(p));
        if (SUCCEEDED(SHParseDisplayName(wp.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
            pidls.push_back(pidl);
        }
    }
    if (pidls.empty()) return false;

    IShellItemArray* arr = nullptr;
    bool ok = false;
    if (SUCCEEDED(SHCreateShellItemArrayFromIDLists(
            static_cast<UINT>(pidls.size()),
            const_cast<LPCITEMIDLIST*>(reinterpret_cast<PIDLIST_ABSOLUTE*>(pidls.data())),
            &arr)) && arr) {
        IDataObject* data_obj = nullptr;
        if (SUCCEEDED(arr->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data_obj))) && data_obj) {
            DWORD effect = 0;
            SHDoDragDrop(nullptr, data_obj, nullptr, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
            data_obj->Release();
            ok = true;
        }
        arr->Release();
    }
    for (auto pidl : pidls) ILFree(pidl);
    return ok;
#else
    (void)paths;
    return false;
#endif
}

bool Win32ShellFileOperation::compute_file_sha256(std::string_view path, std::string& out_hex, std::string* error_out) {
#if defined(_WIN32)
    const std::wstring wpath = win::utf8_to_wide(core::PathUtils::to_extended_long_path(path));
    HANDLE hFile = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        BCRYPT_ALG_HANDLE hAlg = nullptr;
        if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
            BCRYPT_HASH_HANDLE hHash = nullptr;
            if (BCryptCreateHash(hAlg, &hHash, nullptr, 0, nullptr, 0, 0) == 0) {
                std::vector<uint8_t> buf(128 * 1024);
                DWORD read_bytes = 0;
                bool ok = true;
                while (ReadFile(hFile, buf.data(), static_cast<DWORD>(buf.size()), &read_bytes, nullptr) && read_bytes > 0) {
                    if (BCryptHashData(hHash, buf.data(), read_bytes, 0) != 0) {
                        ok = false;
                        break;
                    }
                }
                uint8_t digest[32]{};
                if (ok && BCryptFinishHash(hHash, digest, 32, 0) == 0) {
                    char hex[65];
                    for (int i = 0; i < 32; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
                    hex[64] = '\0';
                    out_hex = hex;
                    BCryptDestroyHash(hHash);
                    BCryptCloseAlgorithmProvider(hAlg, 0);
                    CloseHandle(hFile);
                    return true;
                }
                BCryptDestroyHash(hHash);
            }
            BCryptCloseAlgorithmProvider(hAlg, 0);
        }
        CloseHandle(hFile);
    }
#endif
    return core::Sha256::hash_file_hex(core::PathUtils::from_utf8(path), out_hex, error_out);
}

#if defined(_WIN32)
namespace {

class ExpstrapOleDropTarget final : public IDropTarget {
public:
    ExpstrapOleDropTarget(
        HWND hwnd,
        Win32ShellFileOperation::DropHoverCallback on_hover,
        Win32ShellFileOperation::DropLeaveCallback on_leave,
        Win32ShellFileOperation::DropFilesCallback on_drop)
        : hwnd_(hwnd),
          on_hover_(std::move(on_hover)),
          on_leave_(std::move(on_leave)),
          on_drop_(std::move(on_drop)) {
        cf_fdesc_w_ = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW));
        cf_fdesc_a_ = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORA));
        cf_fcont_   = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILECONTENTS));
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = --refs_;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override {
        has_hdrop_   = false;
        has_virtual_ = false;
        item_count_  = 0;
        if (pDataObj) {
            FORMATETC fe_hdrop{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            if (SUCCEEDED(pDataObj->QueryGetData(&fe_hdrop))) {
                has_hdrop_ = true;
                STGMEDIUM stg{};
                if (SUCCEEDED(pDataObj->GetData(&fe_hdrop, &stg))) {
                    item_count_ = DragQueryFileW(static_cast<HDROP>(stg.hGlobal), 0xFFFFFFFF, nullptr, 0);
                    ReleaseStgMedium(&stg);
                }
            }
            if (!has_hdrop_) {
                FORMATETC fe_w{cf_fdesc_w_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
                FORMATETC fe_a{cf_fdesc_a_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
                if (SUCCEEDED(pDataObj->QueryGetData(&fe_w)) || SUCCEEDED(pDataObj->QueryGetData(&fe_a))) {
                    has_virtual_ = true;
                    item_count_  = 1;
                }
            }
        }
        return DragOver(grfKeyState, pt, pdwEffect);
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        if (!has_hdrop_ && !has_virtual_) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        POINT cpt{pt.x, pt.y};
        ScreenToClient(hwnd_, &cpt);
        std::string target_dir;
        if (on_hover_) {
            target_dir = on_hover_({cpt.x, cpt.y, has_virtual_, item_count_});
        }
        if (target_dir.empty() || target_dir.rfind("shell:", 0) == 0 || target_dir.find("://") != std::string::npos) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        if (has_virtual_ || (grfKeyState & MK_CONTROL) != 0) {
            *pdwEffect = DROPEFFECT_COPY;
        } else if ((grfKeyState & MK_SHIFT) != 0) {
            *pdwEffect = DROPEFFECT_MOVE;
        } else {
            *pdwEffect = (*pdwEffect & DROPEFFECT_COPY) ? DROPEFFECT_COPY : DROPEFFECT_MOVE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (on_leave_) on_leave_();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        POINT cpt{pt.x, pt.y};
        ScreenToClient(hwnd_, &cpt);
        std::string dest_dir;
        if (on_hover_) dest_dir = on_hover_({cpt.x, cpt.y, has_virtual_, item_count_});
        if (on_leave_) on_leave_();

        if (!pDataObj || dest_dir.empty() || dest_dir.rfind("shell:", 0) == 0 || dest_dir.find("://") != std::string::npos) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }

        // Case 1: Standard filesystem CF_HDROP (Explorer, 7-Zip temp-extracted files, browsers, etc.)
        FORMATETC fe_hdrop{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM stg{};
        if (SUCCEEDED(pDataObj->GetData(&fe_hdrop, &stg))) {
            std::vector<std::string> dropped;
            const UINT count = DragQueryFileW(static_cast<HDROP>(stg.hGlobal), 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < count; ++i) {
                const UINT len = DragQueryFileW(static_cast<HDROP>(stg.hGlobal), i, nullptr, 0);
                std::wstring wbuf(len + 1, L'\0');
                DragQueryFileW(static_cast<HDROP>(stg.hGlobal), i, wbuf.data(), len + 1);
                wbuf.resize(len);
                dropped.push_back(core::PathUtils::normalize_windows_path(win::wide_to_utf8(wbuf)));
            }
            ReleaseStgMedium(&stg);
            const bool force_copy = (grfKeyState & MK_CONTROL) != 0;
            if (!dropped.empty() && on_drop_) {
                on_drop_(dropped, dest_dir, force_copy);
            }
            *pdwEffect = force_copy ? DROPEFFECT_COPY : DROPEFFECT_MOVE;
            return S_OK;
        }

        // Case 2: Virtual stream drop (`CFSTR_FILEDESCRIPTORW`/`A` + `CFSTR_FILECONTENTS` — 7-Zip, WinRAR, Outlook) (§1.9)
        auto sanitize_rel = [](std::string rel) -> std::string {
            for (char& c : rel) if (c == '/') c = '\\';
            // Prevent zip-slip `..` traversal!
            while (rel.find("..\\") != std::string::npos) {
                rel.erase(rel.find("..\\"), 3);
            }
            while (!rel.empty() && (rel.front() == '\\' || rel.front() == ':')) rel.erase(rel.begin());
            return rel;
        };

        auto write_virtual_item = [&](LONG idx, const std::string& rel_path, DWORD file_attrs) {
            if (rel_path.empty()) return;
            const std::string rel_sanitized = sanitize_rel(rel_path);
            const std::string full_target = dest_dir +
                (dest_dir.empty() || dest_dir.back() == '\\' ? "" : "\\") + rel_sanitized;
            if ((file_attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                std::error_code ec;
                std::filesystem::create_directories(core::PathUtils::from_utf8(full_target), ec);
                return;
            }
            std::error_code ec;
            std::filesystem::create_directories(core::PathUtils::from_utf8(core::PathUtils::parent_path(full_target)), ec);

            FORMATETC fe_content{cf_fcont_, nullptr, DVASPECT_CONTENT, idx, TYMED_ISTREAM | TYMED_HGLOBAL};
            STGMEDIUM cstg{};
            if (FAILED(pDataObj->GetData(&fe_content, &cstg))) return;

            const std::wstring wout = win::utf8_to_wide(core::PathUtils::to_extended_long_path(full_target));
            HANDLE hOut = CreateFileW(wout.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hOut != INVALID_HANDLE_VALUE) {
                if (cstg.tymed == TYMED_ISTREAM && cstg.pstm) {
                    std::vector<uint8_t> buf(64 * 1024);
                    ULONG got = 0;
                    while (SUCCEEDED(cstg.pstm->Read(buf.data(), static_cast<ULONG>(buf.size()), &got)) && got > 0) {
                        DWORD wr = 0;
                        WriteFile(hOut, buf.data(), got, &wr, nullptr);
                    }
                } else if (cstg.tymed == TYMED_HGLOBAL && cstg.hGlobal) {
                    const SIZE_T sz = GlobalSize(cstg.hGlobal);
                    if (const void* p = GlobalLock(cstg.hGlobal)) {
                        DWORD wr = 0;
                        WriteFile(hOut, p, static_cast<DWORD>(sz), &wr, nullptr);
                        GlobalUnlock(cstg.hGlobal);
                    }
                }
                CloseHandle(hOut);
            }
            ReleaseStgMedium(&cstg);
        };

        FORMATETC fe_w{cf_fdesc_w_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        if (SUCCEEDED(pDataObj->GetData(&fe_w, &stg))) {
            if (const auto* fgd = static_cast<const FILEGROUPDESCRIPTORW*>(GlobalLock(stg.hGlobal))) {
                std::vector<std::string> extracted_Dummy;
                for (UINT i = 0; i < fgd->cItems; ++i) {
                    const auto& fd = fgd->fgd[i];
                    const DWORD attrs = (fd.dwFlags & FD_ATTRIBUTES) ? fd.dwFileAttributes : 0;
                    write_virtual_item(static_cast<LONG>(i), win::wide_to_utf8(fd.cFileName), attrs);
                }
                GlobalUnlock(stg.hGlobal);
            }
            ReleaseStgMedium(&stg);
            if (on_drop_) on_drop_({}, dest_dir, true); // trigger folder refresh!
            *pdwEffect = DROPEFFECT_COPY;
            return S_OK;
        }

        FORMATETC fe_a{cf_fdesc_a_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        if (SUCCEEDED(pDataObj->GetData(&fe_a, &stg))) {
            if (const auto* fgd = static_cast<const FILEGROUPDESCRIPTORA*>(GlobalLock(stg.hGlobal))) {
                for (UINT i = 0; i < fgd->cItems; ++i) {
                    const auto& fd = fgd->fgd[i];
                    const DWORD attrs = (fd.dwFlags & FD_ATTRIBUTES) ? fd.dwFileAttributes : 0;
                    int wlen = MultiByteToWideChar(CP_ACP, 0, fd.cFileName, -1, nullptr, 0);
                    std::wstring wname(std::max(0, wlen - 1), L'\0');
                    if (wlen > 1) MultiByteToWideChar(CP_ACP, 0, fd.cFileName, -1, wname.data(), wlen);
                    write_virtual_item(static_cast<LONG>(i), win::wide_to_utf8(wname), attrs);
                }
                GlobalUnlock(stg.hGlobal);
            }
            ReleaseStgMedium(&stg);
            if (on_drop_) on_drop_({}, dest_dir, true);
            *pdwEffect = DROPEFFECT_COPY;
            return S_OK;
        }

        *pdwEffect = DROPEFFECT_NONE;
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
    HWND hwnd_ = nullptr;
    Win32ShellFileOperation::DropHoverCallback on_hover_;
    Win32ShellFileOperation::DropLeaveCallback on_leave_;
    Win32ShellFileOperation::DropFilesCallback on_drop_;
    CLIPFORMAT cf_fdesc_w_ = 0;
    CLIPFORMAT cf_fdesc_a_ = 0;
    CLIPFORMAT cf_fcont_   = 0;
    bool has_hdrop_   = false;
    bool has_virtual_ = false;
    size_t item_count_ = 0;
};

} // namespace
#endif

void* Win32ShellFileOperation::register_ole_drop_target(
    void* hwnd,
    DropHoverCallback on_hover,
    DropLeaveCallback on_leave,
    DropFilesCallback on_drop) {
#if defined(_WIN32)
    if (!hwnd) return nullptr;
    OleInitialize(nullptr);
    auto* target = new ExpstrapOleDropTarget(
        static_cast<HWND>(hwnd), std::move(on_hover), std::move(on_leave), std::move(on_drop));
    if (SUCCEEDED(RegisterDragDrop(static_cast<HWND>(hwnd), target))) {
        return target;
    }
    target->Release();
#else
    (void)hwnd; (void)on_hover; (void)on_leave; (void)on_drop;
#endif
    return nullptr;
}

void Win32ShellFileOperation::revoke_ole_drop_target(void* hwnd, void* drop_target_token) {
#if defined(_WIN32)
    if (hwnd) RevokeDragDrop(static_cast<HWND>(hwnd));
    if (drop_target_token) {
        static_cast<ExpstrapOleDropTarget*>(drop_target_token)->Release();
    }
#else
    (void)hwnd; (void)drop_target_token;
#endif
}

} // namespace expstrap::shell
