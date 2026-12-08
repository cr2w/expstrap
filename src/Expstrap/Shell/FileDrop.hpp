/// @file FileDrop.hpp
/// @brief Drag & drop plumbing for the expstrap window (§24/§25):
///        - `DropTarget`           : in-bound shell drops (Explorer, 7-Zip, browsers) -> the app
///                                   feeds the raw IDataObject to `IFileOperation::CopyItems`
///                                   (the same engine Explorer uses; it understands CIDA PIDL
///                                   arrays and virtual 7-Zip items that never materialize as
///                                   real files), with the CF_HDROP path list as fallback.
///        - `extract_dropped_paths`: CF_HDROP + CIDA parsing used as a fallback / for status text.
///        Drag-OUT reuses `Win32ShellFileOperation::begin_shell_drag_drop` (SHCreateShellItemArray
///        + SHDoDragDrop) — no hand-rolled OLE here.
///        Everything is defensive: failures produce clean no-ops, never crashes.

#pragma once

#if !defined(_WIN32)

namespace expstrap::shell {
class DropTarget;
} // namespace expstrap::shell

#else

#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <ole2.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "WinUtils.hpp"

namespace expstrap::shell {

/// Extract absolute file system paths from a dropped IDataObject.
/// Handles CF_HDROP (normal files) and CFSTR_SHELLIDLIST (shell/7-Zip PIDL arrays) by resolving
/// each PIDL through SHGetPathFromIDListW. Virtual items (inside .7z/.zip that are never extracted)
/// resolve to nothing — callers should prefer IFileOperation for the actual copy.
inline std::vector<std::string> extract_dropped_paths(IDataObject* data) {
    std::vector<std::string> out;
    if (!data) return out;

    // 1) CF_HDROP
    FORMATETC fe{};
    fe.cfFormat = CF_HDROP;
    fe.dwAspect = DVASPECT_CONTENT;
    fe.lindex   = -1;
    fe.tymed    = TYMED_HGLOBAL;
    STGMEDIUM med{};
    if (SUCCEEDED(data->GetData(&fe, &med)) && med.hGlobal) {
        if (HDROP drop = static_cast<HDROP>(med.hGlobal)) {
            const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < n; ++i) {
                wchar_t buf[MAX_PATH * 4]{};
                if (DragQueryFileW(drop, i, buf, static_cast<UINT>(std::size(buf))) > 0) {
                    out.push_back(win::wide_to_utf8(buf));
                }
            }
        }
        ReleaseStgMedium(&med);
        if (!out.empty()) return out;
    }

    // 2) CFSTR_SHELLIDLIST (shell-internal PIDL array, CIDA payload)
    const UINT cf_shellidlist = RegisterClipboardFormatW(L"Shell IDList Array");
    FORMATETC fe2{};
    fe2.cfFormat = static_cast<CLIPFORMAT>(cf_shellidlist);
    fe2.dwAspect = DVASPECT_CONTENT;
    fe2.lindex   = -1;
    fe2.tymed    = TYMED_HGLOBAL;
    STGMEDIUM med2{};
    if (SUCCEEDED(data->GetData(&fe2, &med2)) && med2.hGlobal) {
        CIDA* cida = static_cast<CIDA*>(GlobalLock(med2.hGlobal));
        if (cida) {
            const UINT count = cida->cidl;
            const auto* base = reinterpret_cast<const BYTE*>(cida);
            for (UINT i = 0; i < count; ++i) {
                const UINT32 off_rel  = cida->aoffset[i + 1];
                const UINT32 off_base = cida->aoffset[0];
                const PCITEMID_CHILD rel    = reinterpret_cast<PCITEMID_CHILD>(base + off_rel);
                const PCUIDLIST_ABSOLUTE parent = reinterpret_cast<PCUIDLIST_ABSOLUTE>(base + off_base);
                PIDLIST_ABSOLUTE combined = ILCombine(parent, rel);
                if (combined) {
                    wchar_t buf[MAX_PATH * 4]{};
                    if (SHGetPathFromIDListW(combined, buf)) {
                        out.push_back(win::wide_to_utf8(buf));
                    }
                    ILFree(combined);
                }
            }
            GlobalUnlock(med2.hGlobal);
        }
        ReleaseStgMedium(&med2);
    }
    return out;
}

/// OLE drop target handing the raw IDataObject to the app. The app should prefer the shell copy
/// engine (IFileOperation::CopyItems on SHCreateShellItemArrayFromDataObject) — it understands
/// CIDA PIDL arrays and virtual items (7-Zip) — with `extract_dropped_paths` as fallback for
/// non-IFileOperation destinations.
class DropTarget final : public IDropTarget {
public:
    explicit DropTarget(std::function<void(IDataObject*, const std::vector<std::string>&)> on_drop)
        : on_drop_(std::move(on_drop)), ref_(1) {}

    /// Optional: called with SCREEN coordinates during DragEnter/DragOver (paths may be empty until
    /// the data object is inspected), and `on_leave` on DragLeave/Drop. Used to paint a drop-target
    /// highlight + item-count badge and to route the drop onto a hovered folder row.
    void set_drag_hover_callbacks(
        std::function<void(LONG, LONG, const std::vector<std::string>&)> on_over,
        std::function<void()> on_leave) {
        over_cb_ = std::move(on_over);
        leave_cb_ = std::move(on_leave);
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropTarget)) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG now = InterlockedDecrement(&ref_);
        if (now == 0) delete this;
        return now;
    }

    // IDropTarget
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD key_state, POINTL ptl, DWORD* effect) override {
        (void)key_state;
        last_paths_ = extract_dropped_paths(data);
        const bool looks_filey = HasFiles(data);
        if (effect) *effect = looks_filey ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        if (over_cb_) over_cb_(ptl.x, ptl.y, last_paths_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD key_state, POINTL ptl, DWORD* effect) override {
        (void)key_state;
        if (effect) *effect = DROPEFFECT_COPY;
        if (over_cb_) over_cb_(ptl.x, ptl.y, last_paths_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (leave_cb_) leave_cb_();
        last_paths_.clear();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD key_state, POINTL ptl, DWORD* effect) override {
        (void)key_state; (void)ptl;
        std::vector<std::string> paths = extract_dropped_paths(data);
        if (paths.empty()) paths = std::move(last_paths_);
        if (effect) *effect = DROPEFFECT_COPY;
        if (leave_cb_) leave_cb_();
        if (on_drop_) on_drop_(data, paths);
        last_paths_.clear();
        return S_OK;
    }

private:
    static bool HasFiles(IDataObject* data) {
        if (!data) return false;
        for (CLIPFORMAT fmt : {static_cast<CLIPFORMAT>(CF_HDROP),
                               static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"Shell IDList Array")),
                               static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"Shell Object Offsets"))}) {
            FORMATETC fe{};
            fe.cfFormat = fmt;
            fe.dwAspect = DVASPECT_CONTENT;
            fe.lindex   = -1;
            fe.tymed    = TYMED_HGLOBAL;
            if (data->QueryGetData(&fe) == S_OK) return true;
        }
        return false;
    }

    std::function<void(IDataObject*, const std::vector<std::string>&)> on_drop_;
    std::function<void(LONG, LONG, const std::vector<std::string>&)> over_cb_;
    std::function<void()> leave_cb_;
    std::vector<std::string> last_paths_;
    ULONG ref_;
};

} // namespace expstrap::shell

#endif // _WIN32
