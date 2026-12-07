/// @file FileDrop.hpp
/// @brief Drag & drop plumbing for the expstrap window (§24/§25):
///        - `DropTarget`  : in-bound files dropped onto the window -> copied into the folder on screen.
///        - drag-out      : out-bound `DoDragDrop` with `CFSTR_SHELLIDLIST` created via `SHCreateDataObject`
///                          (works with Explorer, 7-Zip, browsers & editors; list view drag-out).
///        Everything is defensive: failures produce clean fallbacks, never crashes.

#pragma once

#if !defined(_WIN32)

namespace expstrap::shell {
class DropTarget;
class FileDragSource;
} // namespace expstrap::shell

#else

#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <ole2.h>

#include <algorithm>
#include <string>
#include <vector>

#include "WinUtils.hpp"

namespace expstrap::shell {

/// Extract absolute file system paths from a dropped IDataObject.
/// Handles CF_HDROP (normal files) and CFSTR_SHELLIDLIST (7-Zip virtual temp files, shell drags,
/// network items) by resolving each PIDL through SHGetPathFromIDListW.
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
            auto base = reinterpret_cast<const BYTE*>(cida);
            for (UINT i = 0; i < count; ++i) {
                // Item i is relative to the folder PIDL stored at aoffset[0] (absolute for direct drags).
                const UINT32 off_rel  = cida->aoffset[i + 1];
                const UINT32 off_base = cida->aoffset[0];
                PCITEMID_CHILD rel  = reinterpret_cast<PCITEMID_CHILD>(base + off_rel);
                PCUIDLIST_ABSOLUTE parent = reinterpret_cast<PCUIDLIST_ABSOLUTE>(base + off_base);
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

/// OLE drop target: accepts anything that resolves to real file paths.
class DropTarget final : public IDropTarget {
public:
    explicit DropTarget(std::function<void(const std::vector<std::string>&)> on_drop)
        : on_drop_(std::move(on_drop)), ref_(1) {}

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
        last_paths_ = extract_dropped_paths(data);
        if (effect) *effect = last_paths_.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
        (void)key_state; (void)ptl;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD key_state, POINTL ptl, DWORD* effect) override {
        if (effect) *effect = last_paths_.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
        (void)key_state; (void)ptl;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        last_paths_.clear();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* data, DWORD key_state, POINTL ptl, DWORD* effect) override {
        std::vector<std::string> paths = extract_dropped_paths(data);
        if (paths.empty()) paths = std::move(last_paths_);
        if (effect) *effect = paths.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
        if (!paths.empty() && on_drop_) on_drop_(paths);
        last_paths_.clear();
        (void)key_state; (void)ptl;
        return S_OK;
    }

private:
    std::function<void(const std::vector<std::string>&)> on_drop_;
    std::vector<std::string> last_paths_;
    ULONG ref_;
};

/// Minimal IDropSource for drag-out: Esc cancels, drop on button release.
class FileDropSource final : public IDropSource {
public:
    FileDropSource() : ref_(1) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropSource)) {
            *ppv = static_cast<IDropSource*>(this);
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
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape_pressed, DWORD key_state) override {
        if (escape_pressed) return DRAGDROP_S_CANCEL;
        if ((key_state & MK_LBUTTON) == 0 && (key_state & MK_RBUTTON) == 0) return DRAGDROP_S_DROP;
        if (!(key_state & (MK_LBUTTON | MK_RBUTTON))) return DRAGDROP_S_CANCEL;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD effect) override {
        (void)effect;
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }
private:
    ULONG ref_;
};

/// Start an OLE drag of the given absolute file-system paths (drag-out from the file view).
/// Uses SHCreateDataObject so the payload is a CFSTR_SHELLIDLIST PIDL array understood natively
/// by Explorer, 7-Zip, and browsers. Returns the final effect (COPY/MOVE/NONE).
inline DWORD start_file_drag_out(const std::vector<std::string>& utf8_paths, void* owner_hwnd) {
    std::vector<PIDLIST_ABSOLUTE> pidls;
    pidls.reserve(utf8_paths.size());
    for (const auto& p : utf8_paths) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        const std::wstring wp = win::utf8_to_wide(p);
        if (SUCCEEDED(SHParseDisplayName(wp.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
            pidls.push_back(pidl);
        }
    }
    if (pidls.empty()) return DROPEFFECT_NONE;

    IDataObject* data = nullptr;
    HRESULT hr = SHCreateDataObject(nullptr, static_cast<UINT>(pidls.size()),
                                    reinterpret_cast<PCUITEMID_CHILD_ARRAY>(pidls.data()),
                                    nullptr, IID_PPV_ARGS(&data));
    DWORD effect = DROPEFFECT_NONE;
    if (SUCCEEDED(hr) && data) {
        FileDropSource* src = new FileDropSource(); // ref-counted, released by OLE
        hr = DoDragDrop(data, src, DROPEFFECT_COPY | DROPEFFECT_MOVE, &effect);
        src->Release();
        data->Release();
        (void)owner_hwnd;
        (void)hr;
    }
    for (auto pidl : pidls) ILFree(pidl);
    return effect;
}

} // namespace expstrap::shell

#endif // _WIN32
