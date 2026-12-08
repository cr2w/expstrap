/// @file fdt_main.cpp
/// @brief EXPERIMENTAL (Method 2): expstrap-fdt.dll — system-wide Open/Save file dialog interception via
///        in-process detour installed by a global WH_GETMESSAGE hook (see FileDialogInjection and docs/file-picker.md).
///
///        Deliberate properties:
///        - No DLL injection of FOREIGN code into system processes: this DLL *is* the payload, injected by the
///          OS itself via SetWindowsHookEx(WH_GETMESSAGE, ..., global). Detours are done by INTERPOSING
///          IMPORT ADDRESS TABLE (IAT) entries only — no instruction relocation, no trampolines.
///        - Session 0, expstrap.exe itself, and a fixed name-based denylist of critical/shell/security
///          processes (dwm, winlogon, lsass, csrss, smss, services, sihost, msmpeng, Explorer, ...) are
///          never patched; elevated apps are unhookable by construction (UIPI blocks DLL mapping entirely).
///        - If ANY step fails, the process keeps the stock dialog (fail-safe); if expstrap.exe is missing,
///          COM activation falls back to the real dialog.
///        - COM dialogs: CoCreateInstance is detoured for CLSID_FileOpenDialog / CLSID_FileSaveDialog only.
///          The real dialog is created (but never shown) and every call is forwarded to it except
///          Show/GetResult/GetResults/GetCurrentSelection/GetFolder, which use the picker's result.
///        - comdlg32 dialogs: GetOpenFileNameW / GetSaveFileNameW are detoured wholesale.
///        - The user's `integration.file_dialogs_injection` master switch decides whether the hook exists at all;
///          with the hook installed, `fileDialogScope` is honored per-call (cached 2 s).
///        - Dependencies: OS components only (kernel32/user32/comdlg32/shell32/ole32/psapi + Universal CRT
///          helpers such as wcslen/memcpy, always present on Windows 10 & 11). No C++ exceptions; SEH-guarded internals.

#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <psapi.h>
#include <commdlg.h>

#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cstdlib>
#include <iterator>

HMODULE g_hModule = nullptr;

namespace {

// ---------------------------------------------------------------------------
// Small helpers (no CRT)
// ---------------------------------------------------------------------------

int utf8_to_wide(const char* s, wchar_t* out, int out_cap) {
    if (!s) { if (out_cap > 0) out[0] = L'\0'; return 0; }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, out_cap);
    if (n <= 0) { if (out_cap > 0) out[0] = L'\0'; return 0; }
    return n - 1;
}

// NB: CommDlgExtendedError() is deliberately not emulated; apps see 0 ("no additional info"),
// which is a safe default for the classic API contract.

// ---------------------------------------------------------------------------
// Scope gate: reads `fileDialogScope` from expstrap/data/settings.json (2 s cache).
// ---------------------------------------------------------------------------

enum class Scope : int { OpenAndSave = 0, OpenOnly = 1, SaveOnly = 2 };
struct ScopeCache { int64_t last_tick_ms = 0; Scope scope = Scope::OpenAndSave; bool valid = false; };
ScopeCache g_scope_cache{};

Scope read_scope_from_settings() {
    const uint64_t now = GetTickCount64();
    if (g_scope_cache.valid && (now - static_cast<uint64_t>(g_scope_cache.last_tick_ms)) < 2000) {
        return g_scope_cache.scope;
    }
    Scope scope = Scope::OpenAndSave;
    wchar_t exe_path[32768]{};
    const DWORD n = GetModuleFileNameW(g_hModule, exe_path, 32768);
    if (n > 0 && n < 32768) {
        // exe_path == <dir>\expstrap-fdt.dll ; settings live next to it in data\settings.json
        wchar_t* slash = wcsrchr(exe_path, L'\\');
        if (slash) {
            wcscpy_s(slash + 1, static_cast<size_t>(32768 - (slash + 1 - exe_path)), L"data\\settings.json");
            HANDLE hf = CreateFileW(exe_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hf != INVALID_HANDLE_VALUE) {
                char buf[16384]{};
                DWORD got = 0;
                if (ReadFile(hf, buf, sizeof(buf) - 1, &got, nullptr) && got > 0) {
                    buf[got] = '\0';
                    // crude but sufficient: locate "fileDialogScope" and then the quoted value that follows
                    const char* key = strstr(buf, "fileDialogScope");
                    if (key) {
                        const char* colon = strchr(key, ':');
                        if (colon) {
                            const char* q1 = strchr(colon, '"');
                            const char* q2 = q1 ? strchr(q1 + 1, '"') : nullptr;
                            if (q1 && q2 && (q2 - q1) < 32) {
                                char val[32]{};
                                memcpy(val, q1 + 1, static_cast<size_t>(q2 - q1 - 1));
                                if (strcmp(val, "open-only") == 0) scope = Scope::OpenOnly;
                                else if (strcmp(val, "save-only") == 0) scope = Scope::SaveOnly;
                            }
                        }
                    }
                }
                CloseHandle(hf);
            }
        }
    }
    g_scope_cache.last_tick_ms = static_cast<int64_t>(now);
    g_scope_cache.scope = scope;
    g_scope_cache.valid = true;
    return scope;
}

bool kind_allowed_by_scope(bool is_save) {
    const Scope s = read_scope_from_settings();
    switch (s) {
        case Scope::OpenOnly: return !is_save;
        case Scope::SaveOnly: return is_save;
        default:              return true;
    }
}

// ---------------------------------------------------------------------------
// Picker process handshake over an inherited pipe.
// Protocol (UTF-8 lines): "OK\n<current_dir>\n<path1>\n<path2>...\n" or "CANCEL\n".
// ---------------------------------------------------------------------------

struct PickerResult {
    bool ok = false;
    char current_dir[2048]{};
    char paths[16][2048]{};
    int  path_count = 0;
};

// Locate expstrap.exe next to this DLL.
bool self_dir_expstrap_exe(wchar_t* out, size_t out_cap) {
    wchar_t buf[32768]{};
    const DWORD n = GetModuleFileNameW(g_hModule, buf, 32768);
    if (n == 0 || n >= 32768) return false;
    wchar_t* slash = wcsrchr(buf, L'\\');
    if (!slash) return false;
    *slash = L'\0';
    const int need = _snwprintf(out, out_cap, L"%ls\\expstrap.exe", buf);
    return need > 0 && static_cast<size_t>(need) < out_cap;
}

bool self_is_expstrap_process() {
    wchar_t buf[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    if (n == 0 || n >= 32768) return false;
    return wcsstr(buf, L"expstrap.exe") != nullptr;
}

// ---------------------------------------------------------------------------
// COM proxy for IFileOpenDialog / IFileSaveDialog
// Everything is forwarded to the real (never shown) object, EXCEPT Show()/GetResult-class methods,
// which answer from the picker handshake. Setters are captured so Show() can seed the picker.
// ---------------------------------------------------------------------------

enum class RunOutcome : int { LaunchFailed, Cancelled, Ok };
struct CapturedFilter { const wchar_t* name; const wchar_t* spec; };
RunOutcome run_picker_ex(bool is_save, HWND owner, const wchar_t* initial_dir, const wchar_t* filter_text,
                         const wchar_t* default_name, const wchar_t* title, const CapturedFilter* captured,
                         int captured_count, int selected_index, PickerResult& result) {
    wchar_t exe[32768]{};
    if (!self_dir_expstrap_exe(exe, 32768)) return RunOutcome::LaunchFailed;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 64 * 1024)) return RunOutcome::LaunchFailed;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    wchar_t cmd[32768]{};
    _snwprintf(cmd, 32768, L"\"%ls\" --fdt-pipe=%llu --mode=%ls --parent-hwnd=%llu",
               exe, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(hWrite)),
               is_save ? L"save" : L"open",
               static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(owner)));

    auto append_arg = [&](const wchar_t* name, const wchar_t* value) {
        if (!value || !*value) return;
        wchar_t quoted[2048];
        _snwprintf(quoted, 2048, L" --%ls=\"%ls\"", name, value);
        wcsncat_s(cmd, 32768, quoted, _TRUNCATE);
    };
    append_arg(L"initial-dir", initial_dir);
    append_arg(L"filter", filter_text);

    // Serialize the FULL filter list the host registered so the picker's chooser can offer every
    // entry (not just the selected one):  Name\x1FSpec\x1EName2\x1FSpec2 ...  (specs may be multi-glob).
    if (captured && captured_count > 0) {
        wchar_t list[6000]{};
        size_t off = 0;
        const int max_items = captured_count < 16 ? captured_count : 16;
        for (int i = 0; i < max_items && off < std::size(list) - 700; ++i) {
            const wchar_t* name = captured[i].name ? captured[i].name : L"";
            const wchar_t* spec = captured[i].spec ? captured[i].spec : L"*.*";
            // Degrade command-line quotes and our own separators (0x1E record / 0x1F unit).
            wchar_t entry[1024]{};
            size_t eo = 0;
            for (const wchar_t* q = name; *q && eo < std::size(entry) - 2; ++q) {
                wchar_t ch = *q;
                if (ch == L'"' || ch == 0x1E || ch == 0x1F || ch == L'\r' || ch == L'\n') ch = L'_';
                entry[eo++] = ch;
            }
            entry[eo++] = 0x1F;
            for (const wchar_t* q = spec; *q && eo < std::size(entry) - 1; ++q) {
                wchar_t ch = *q;
                if (ch == L'"' || ch == 0x1E || ch == 0x1F || ch == L'\r' || ch == L'\n') ch = L'_';
                entry[eo++] = ch;
            }
            entry[eo] = L'\0';
            const int written = _snwprintf(list + off, std::size(list) - off,
                                           (i == 0 ? L"%ls" : L"\x1E%ls"), entry);
            if (written < 0) break;
            off += static_cast<size_t>(written);
        }
        if (list[0] != L'\0') append_arg(L"filter-list", list);
        wchar_t idx[16]{};
        _snwprintf(idx, std::size(idx), L"%d", selected_index >= 0 ? selected_index : 0);
        append_arg(L"filter-index", idx);
    }
    append_arg(L"default-name", default_name);
    append_arg(L"title", title);

    // Inherit ONLY hWrite — never leak the host process's other inheritable handles into our child.
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = 0;
    SIZE_T attr_bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_bytes);
    auto* attr_list = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, attr_bytes ? attr_bytes : 1));
    if (!attr_list) { CloseHandle(hWrite); CloseHandle(hRead); return RunOutcome::LaunchFailed; }
    if (!InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_bytes)) {
        HeapFree(GetProcessHeap(), 0, attr_list);
        CloseHandle(hWrite);
        CloseHandle(hRead);
        return RunOutcome::LaunchFailed;
    }
    HANDLE inherit_only[1] = { hWrite };
    const BOOL attr_ok = UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                   inherit_only, sizeof(inherit_only), nullptr, nullptr);
    if (!attr_ok) {
        DeleteProcThreadAttributeList(attr_list);
        HeapFree(GetProcessHeap(), 0, attr_list);
        CloseHandle(hWrite);
        CloseHandle(hRead);
        return RunOutcome::LaunchFailed;
    }
    si.lpAttributeList = attr_list;

    PROCESS_INFORMATION pi{};
    const BOOL launched = CreateProcessW(exe, cmd, nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT,
                                         nullptr, nullptr, &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attr_list);
    HeapFree(GetProcessHeap(), 0, attr_list);
    CloseHandle(hWrite); // child holds its own reference to the pipe
    if (!launched) { CloseHandle(hRead); return RunOutcome::LaunchFailed; }

    char out[65536]{};
    size_t out_len = 0;
    char buf[4096];
    DWORD n = 0;
    while (out_len < sizeof(out) - 1 && ReadFile(hRead, buf, sizeof(buf), &n, nullptr) && n > 0) {
        memcpy(out + out_len, buf, n);
        out_len += n;
    }
    out[out_len] = '\0';
    CloseHandle(hRead);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    const char* line = out;
    char first[16]{};
    size_t li = 0;
    while (*line && *line != '\n' && *line != '\r' && li < sizeof(first) - 1) first[li++] = *line++;
    first[li] = '\0';
    if (strcmp(first, "OK") != 0) return RunOutcome::Cancelled;

    int line_no = 0;
    const char* p = out;
    while (*p) {
        const char* nl = strchr(p, '\n');
        const char* line_end = nl ? nl : p + strlen(p);
        const size_t line_len = static_cast<size_t>(line_end - p);
        line_no++;
        if (line_no == 2 && line_len < sizeof(result.current_dir)) {
            memcpy(result.current_dir, p, line_len);
            result.current_dir[line_len] = '\0';
        } else if (line_no >= 3 && result.path_count < 16) {
            if (line_len > 0 && line_len < sizeof(result.paths[0])) {
                memcpy(result.paths[result.path_count], p, line_len);
                result.paths[result.path_count][line_len] = '\0';
                result.path_count++;
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    result.ok = result.path_count > 0;
    return result.ok ? RunOutcome::Ok : RunOutcome::Cancelled;
}

constexpr int kMaxSpecs = 32;

constexpr uint32_t kProxyMagic = 0x314F4644; // 'DFO1'
constexpr HRESULT kHrFdtLaunchFailed = static_cast<HRESULT>(0x8F370001); // FDT, private facility

struct DialogProxy {
    uint32_t magic = kProxyMagic;
    /// Set by the classic-dialog (GetOpenFileNameW/GetSaveFileNameW) detours before Show(): when the picker
    /// cannot be launched, Show() reports `kHrFdtLaunchFailed` INSTEAD of falling back to the native modern
    /// dialog — the classic detour then answers with the process's own native GetOpenFileNameW. For direct
    /// COM callers (apps using IFileOpenDialog themselves) this flag stays false, so a picker failure
    /// silently degrades to the fully native experience.
    bool wants_no_native_fallback = false;
    IFileDialog* real = nullptr;     // owned
    IFileSaveDialog* real_save = nullptr; // owned (save dialogs only)
    volatile LONG refs = 1;
    bool is_save = false;

    // Captured configuration
    wchar_t initial_dir[2048]{};
    wchar_t file_name[1024]{};
    wchar_t title[512]{};
    wchar_t ok_label[256]{};
    wchar_t default_ext[64]{};
    UINT     file_type_index = 1;
    FILEOPENDIALOGOPTIONS options = 0;
    struct Spec { wchar_t name[256]; wchar_t spec[512]; } specs[kMaxSpecs]{};
    int      spec_count = 0;

    // Result state (after Show)
    bool     shown = false;
    char     chosen[16][2048]{}; // UTF-8
    int      chosen_count = 0;
    char     result_dir[2048]{};
};

DialogProxy* self_of(IFileDialog* This) { return reinterpret_cast<DialogProxy*>(This); }

// Checked downcast for the classic-dialog detours, where the IFileDialog* we hold
// may be a real COM object (scope gate declined the interception).
DialogProxy* checked_proxy_of(IFileDialog* This) {
    auto* s = reinterpret_cast<DialogProxy*>(This);
    return (s && s->magic == kProxyMagic) ? s : nullptr;
}

HRESULT shell_item_from_utf8(const char* utf8, IShellItem** out) {
    wchar_t w[4096]{};
    if (utf8_to_wide(utf8, w, 4096) <= 0 && !w[0]) return E_INVALIDARG;
    return SHCreateItemFromParsingName(w, nullptr, IID_PPV_ARGS(out));
}

HRESULT shell_item_array_from_utf8(char chosen[][2048], int count, IShellItemArray** out) {
    if (count <= 0) return E_FAIL;
    PCIDLIST_ABSOLUTE pidls[16]{};
    int got = 0;
    for (int i = 0; i < count && i < 16; ++i) {
        wchar_t w[4096]{};
        utf8_to_wide(chosen[i], w, 4096);
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHParseDisplayName(w, nullptr, &pidl, 0, nullptr)) && pidl) {
            pidls[got++] = pidl;
        }
    }
    if (got == 0) return E_FAIL;
    HRESULT hr = SHCreateShellItemArrayFromIDLists(static_cast<UINT>(got), pidls, out);
    for (int i = 0; i < got; ++i) CoTaskMemFree(const_cast<void*>(static_cast<const void*>(pidls[i])));
    return hr;
}

ULONG STDMETHODCALLTYPE Proxy_AddRef(IFileDialog* This) {
    return InterlockedIncrement(&self_of(This)->refs);
}

ULONG STDMETHODCALLTYPE Proxy_Release(IFileDialog* This) {
    DialogProxy* s = self_of(This);
    if (InterlockedDecrement(&s->refs) != 0) return static_cast<ULONG>(s->refs);
    if (s->real) s->real->Release();
    if (s->real_save) s->real_save->Release();
    HeapFree(GetProcessHeap(), 0, s);
    return 0;
}

HRESULT STDMETHODCALLTYPE Proxy_QueryInterface(IFileDialog* This, REFIID riid, void** ppvObject);

// Forwarders ------------------------------------------------------------
HRESULT STDMETHODCALLTYPE Proxy_SetFileTypeIndex(IFileDialog* This, UINT iFileType) {
    self_of(This)->file_type_index = iFileType;
    return self_of(This)->real->SetFileTypeIndex( iFileType);
}
HRESULT STDMETHODCALLTYPE Proxy_SetFileTypes(IFileDialog* This, UINT cFileTypes, const COMDLG_FILTERSPEC* rgFilterSpec) {
    DialogProxy* s = self_of(This);
    s->spec_count = 0;
    const UINT n = cFileTypes < kMaxSpecs ? cFileTypes : kMaxSpecs;
    for (UINT i = 0; i < n && rgFilterSpec; ++i) {
        wcsncpy_s(s->specs[i].name, 256, rgFilterSpec[i].pszName ? rgFilterSpec[i].pszName : L"", _TRUNCATE);
        wcsncpy_s(s->specs[i].spec, 512, rgFilterSpec[i].pszSpec ? rgFilterSpec[i].pszSpec : L"*.*", _TRUNCATE);
        s->spec_count++;
    }
    return self_of(This)->real->SetFileTypes( cFileTypes, rgFilterSpec);
}
HRESULT STDMETHODCALLTYPE Proxy_GetFileTypeIndex(IFileDialog* This, UINT* piFileType) {
    if (!piFileType) return E_POINTER;
    *piFileType = self_of(This)->file_type_index;
    return S_OK;
}
HRESULT STDMETHODCALLTYPE Proxy_Advise(IFileDialog* This, IFileDialogEvents* pfde, DWORD* pdwCookie) {
    return self_of(This)->real->Advise( pfde, pdwCookie);
}
HRESULT STDMETHODCALLTYPE Proxy_Unadvise(IFileDialog* This, DWORD dwCookie) {
    return self_of(This)->real->Unadvise( dwCookie);
}
HRESULT STDMETHODCALLTYPE Proxy_SetOptions(IFileDialog* This, FILEOPENDIALOGOPTIONS fos) {
    self_of(This)->options = fos;
    return self_of(This)->real->SetOptions( fos);
}
HRESULT STDMETHODCALLTYPE Proxy_GetOptions(IFileDialog* This, FILEOPENDIALOGOPTIONS* pfos) {
    return self_of(This)->real->GetOptions( pfos);
}
HRESULT STDMETHODCALLTYPE Proxy_SetDefaultFolder(IFileDialog* This, IShellItem* psi) {
    DialogProxy* s = self_of(This);
    if (psi) {
        PWSTR path = nullptr;
        if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
            wcsncpy_s(s->initial_dir, 2048, path, _TRUNCATE);
            CoTaskMemFree(path);
        }
    }
    return s->real->SetDefaultFolder( psi);
}
HRESULT STDMETHODCALLTYPE Proxy_SetFolder(IFileDialog* This, IShellItem* psi) {
    DialogProxy* s = self_of(This);
    if (psi) {
        PWSTR path = nullptr;
        if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
            wcsncpy_s(s->initial_dir, 2048, path, _TRUNCATE);
            CoTaskMemFree(path);
        }
    }
    return s->real->SetFolder( psi);
}
HRESULT STDMETHODCALLTYPE Proxy_GetFolder(IFileDialog* This, IShellItem** ppsi) {
    DialogProxy* s = self_of(This);
    if (s->shown && s->result_dir[0]) {
        return shell_item_from_utf8(s->result_dir, ppsi);
    }
    return s->real->GetFolder( ppsi);
}
HRESULT STDMETHODCALLTYPE Proxy_GetCurrentSelection(IFileDialog* This, IShellItem** ppsi) {
    DialogProxy* s = self_of(This);
    if (s->shown && s->chosen_count > 0) {
        return shell_item_from_utf8(s->chosen[0], ppsi);
    }
    return s->real->GetCurrentSelection( ppsi);
}
HRESULT STDMETHODCALLTYPE Proxy_SetFileName(IFileDialog* This, LPCWSTR pszName) {
    wcsncpy_s(self_of(This)->file_name, 1024, pszName ? pszName : L"", _TRUNCATE);
    return self_of(This)->real->SetFileName( pszName);
}
HRESULT STDMETHODCALLTYPE Proxy_GetFileName(IFileDialog* This, LPWSTR* pszName) {
    return self_of(This)->real->GetFileName( pszName);
}
HRESULT STDMETHODCALLTYPE Proxy_SetTitle(IFileDialog* This, LPCWSTR pszTitle) {
    wcsncpy_s(self_of(This)->title, 512, pszTitle ? pszTitle : L"", _TRUNCATE);
    return self_of(This)->real->SetTitle( pszTitle);
}
HRESULT STDMETHODCALLTYPE Proxy_SetOkButtonLabel(IFileDialog* This, LPCWSTR pszText) {
    wcsncpy_s(self_of(This)->ok_label, 256, pszText ? pszText : L"", _TRUNCATE);
    return self_of(This)->real->SetOkButtonLabel( pszText);
}
HRESULT STDMETHODCALLTYPE Proxy_SetFileNameLabel(IFileDialog* This, LPCWSTR pszLabel) {
    return self_of(This)->real->SetFileNameLabel( pszLabel);
}
HRESULT STDMETHODCALLTYPE Proxy_SetDefaultExtension(IFileDialog* This, LPCWSTR pszDefaultExtension) {
    wcsncpy_s(self_of(This)->default_ext, 64, pszDefaultExtension ? pszDefaultExtension : L"", _TRUNCATE);
    return self_of(This)->real->SetDefaultExtension( pszDefaultExtension);
}
HRESULT STDMETHODCALLTYPE Proxy_AddPlace(IFileDialog* This, IShellItem* psi, FDAP fdap) {
    return self_of(This)->real->AddPlace( psi, fdap);
}
HRESULT STDMETHODCALLTYPE Proxy_SetClientGuid(IFileDialog* This, REFGUID guid) {
    return self_of(This)->real->SetClientGuid( guid);
}
HRESULT STDMETHODCALLTYPE Proxy_ClearClientData(IFileDialog* This) {
    return self_of(This)->real->ClearClientData();
}
HRESULT STDMETHODCALLTYPE Proxy_SetFilter(IFileDialog* This, IShellItemFilter* pFilter) {
    return self_of(This)->real->SetFilter( pFilter);
}
HRESULT STDMETHODCALLTYPE Proxy_Close(IFileDialog* /*This*/, HRESULT /*hr*/) {
    return S_OK; // real dialog was never shown; nothing to close
}

HRESULT STDMETHODCALLTYPE Proxy_Show(IFileDialog* This, HWND hwndOwner) {
    DialogProxy* s = self_of(This);
    if (!kind_allowed_by_scope(s->is_save)) {
        // Scope selector excludes this kind: native dialog path (ultimate fail-safe).
        return s->real->Show( hwndOwner);
    }
    if (s->options & FOS_PICKFOLDERS) {
        // Folder-picking dialogs (e.g. shell "Move To...") stay native until the picker supports them.
        return s->real->Show( hwndOwner);
    }
    // Build "Name (*.ext;*.ext2)" filter text for the picker from the captured specs
    wchar_t filter_w[1024]{};
    UINT idx = s->file_type_index > 0 ? s->file_type_index - 1 : 0;
    if (idx < static_cast<UINT>(s->spec_count)) {
        _snwprintf(filter_w, 1024, L"%ls (%ls)", s->specs[idx].name, s->specs[idx].spec);
    }
    PickerResult r{};
    CapturedFilter captured[kMaxSpecs]{};
    const int cap_count = s->spec_count > 0 ? (s->spec_count < kMaxSpecs ? s->spec_count : kMaxSpecs) : 0;
    for (int i = 0; i < cap_count; ++i) {
        captured[i].name = s->specs[i].name;
        captured[i].spec = s->specs[i].spec;
    }
    const int selected = (s->file_type_index > 0) ? static_cast<int>(s->file_type_index - 1) : 0;
    const RunOutcome oc = run_picker_ex(s->is_save, hwndOwner,
                                        s->initial_dir[0] ? s->initial_dir : nullptr,
                                        filter_w[0] ? filter_w : nullptr,
                                        s->file_name[0] ? s->file_name : nullptr,
                                        s->title[0] ? s->title : nullptr,
                                        captured, cap_count, selected,
                                        r);
    if (oc == RunOutcome::LaunchFailed) {
        if (s->wants_no_native_fallback) return kHrFdtLaunchFailed;
        return s->real->Show( hwndOwner); // expstrap missing: native UI
    }
    if (oc != RunOutcome::Ok) {
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    s->shown = true;
    s->chosen_count = r.path_count < 16 ? r.path_count : 16;
    memcpy(s->result_dir, r.current_dir, sizeof(s->result_dir));
    for (int i = 0; i < s->chosen_count; ++i) memcpy(s->chosen[i], r.paths[i], sizeof(s->chosen[i]));
    return S_OK;
}

HRESULT STDMETHODCALLTYPE Proxy_GetResult(IFileDialog* This, IShellItem** ppsi) {
    DialogProxy* s = self_of(This);
    if (s->shown && s->chosen_count > 0) {
        return shell_item_from_utf8(s->chosen[0], ppsi);
    }
    return s->real->GetResult( ppsi); // never produces S_OK (never shown) but keeps COM contract
}

// IFileOpenDialog extras
HRESULT STDMETHODCALLTYPE ProxyOpen_GetResults(IFileDialog* This, IShellItemArray** ppenum) {
    DialogProxy* s = self_of(This);
    if (s->shown && s->chosen_count > 0) {
        return shell_item_array_from_utf8(s->chosen, s->chosen_count, ppenum);
    }
    return E_FAIL;
}
HRESULT STDMETHODCALLTYPE ProxyOpen_GetSelectedItems(IFileDialog* This, IShellItemArray** ppsai) {
    DialogProxy* s = self_of(This);
    if (s->shown && s->chosen_count > 0) {
        return shell_item_array_from_utf8(s->chosen, s->chosen_count, ppsai);
    }
    return E_FAIL;
}

// IFileSaveDialog extras
HRESULT STDMETHODCALLTYPE ProxySave_SetSaveAsItem(IFileDialog* This, IShellItem* psi) {
    DialogProxy* s = self_of(This);
    if (!s->real_save) return E_NOTIMPL;
    return s->real_save->SetSaveAsItem( psi);
}
HRESULT STDMETHODCALLTYPE ProxySave_SetProperties(IFileDialog* This, IPropertyStore* pStore) {
    DialogProxy* s = self_of(This);
    if (!s->real_save) return E_NOTIMPL;
    return s->real_save->SetProperties( pStore);
}
HRESULT STDMETHODCALLTYPE ProxySave_SetCollectedProperties(IFileDialog* This, IPropertyDescriptionList* pList, BOOL fAppendDefault) {
    DialogProxy* s = self_of(This);
    if (!s->real_save) return E_NOTIMPL;
    return s->real_save->SetCollectedProperties( pList, fAppendDefault);
}
HRESULT STDMETHODCALLTYPE ProxySave_GetProperties(IFileDialog* This, IPropertyStore** ppStore) {
    DialogProxy* s = self_of(This);
    if (!s->real_save) return E_NOTIMPL;
    return s->real_save->GetProperties( ppStore);
}
HRESULT STDMETHODCALLTYPE ProxySave_ApplyProperties(IFileDialog* This, IShellItem* psi, IPropertyStore* pStore, HWND hwnd, IFileOperationProgressSink* pSink) {
    DialogProxy* s = self_of(This);
    if (!s->real_save) return E_NOTIMPL;
    return s->real_save->ApplyProperties( psi, pStore, hwnd, pSink);
}

// ---------------------------------------------------------------------------
// Vtables
// ---------------------------------------------------------------------------
struct FileOpenDialogVtbl {
    HRESULT (STDMETHODCALLTYPE* QueryInterface)(IFileDialog*, REFIID, void**);
    ULONG   (STDMETHODCALLTYPE* AddRef)(IFileDialog*);
    ULONG   (STDMETHODCALLTYPE* Release)(IFileDialog*);
    HRESULT (STDMETHODCALLTYPE* Show)(IFileDialog*, HWND);
    HRESULT (STDMETHODCALLTYPE* SetFileTypes)(IFileDialog*, UINT, const COMDLG_FILTERSPEC*);
    HRESULT (STDMETHODCALLTYPE* SetFileTypeIndex)(IFileDialog*, UINT);
    HRESULT (STDMETHODCALLTYPE* GetFileTypeIndex)(IFileDialog*, UINT*);
    HRESULT (STDMETHODCALLTYPE* Advise)(IFileDialog*, IFileDialogEvents*, DWORD*);
    HRESULT (STDMETHODCALLTYPE* Unadvise)(IFileDialog*, DWORD);
    HRESULT (STDMETHODCALLTYPE* SetOptions)(IFileDialog*, FILEOPENDIALOGOPTIONS);
    HRESULT (STDMETHODCALLTYPE* GetOptions)(IFileDialog*, FILEOPENDIALOGOPTIONS*);
    HRESULT (STDMETHODCALLTYPE* SetDefaultFolder)(IFileDialog*, IShellItem*);
    HRESULT (STDMETHODCALLTYPE* SetFolder)(IFileDialog*, IShellItem*);
    HRESULT (STDMETHODCALLTYPE* GetFolder)(IFileDialog*, IShellItem**);
    HRESULT (STDMETHODCALLTYPE* GetCurrentSelection)(IFileDialog*, IShellItem**);
    HRESULT (STDMETHODCALLTYPE* SetFileName)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* GetFileName)(IFileDialog*, LPWSTR*);
    HRESULT (STDMETHODCALLTYPE* SetTitle)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* SetOkButtonLabel)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* SetFileNameLabel)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* GetResult)(IFileDialog*, IShellItem**);
    HRESULT (STDMETHODCALLTYPE* AddPlace)(IFileDialog*, IShellItem*, FDAP);
    HRESULT (STDMETHODCALLTYPE* SetDefaultExtension)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* Close)(IFileDialog*, HRESULT);
    HRESULT (STDMETHODCALLTYPE* SetClientGuid)(IFileDialog*, REFGUID);
    HRESULT (STDMETHODCALLTYPE* ClearClientData)(IFileDialog*);
    HRESULT (STDMETHODCALLTYPE* SetFilter)(IFileDialog*, IShellItemFilter*);
    HRESULT (STDMETHODCALLTYPE* GetResults)(IFileDialog*, IShellItemArray**);
    HRESULT (STDMETHODCALLTYPE* GetSelectedItems)(IFileDialog*, IShellItemArray**);
};

struct FileSaveDialogVtbl {
    HRESULT (STDMETHODCALLTYPE* QueryInterface)(IFileDialog*, REFIID, void**);
    ULONG   (STDMETHODCALLTYPE* AddRef)(IFileDialog*);
    ULONG   (STDMETHODCALLTYPE* Release)(IFileDialog*);
    HRESULT (STDMETHODCALLTYPE* Show)(IFileDialog*, HWND);
    HRESULT (STDMETHODCALLTYPE* SetFileTypes)(IFileDialog*, UINT, const COMDLG_FILTERSPEC*);
    HRESULT (STDMETHODCALLTYPE* SetFileTypeIndex)(IFileDialog*, UINT);
    HRESULT (STDMETHODCALLTYPE* GetFileTypeIndex)(IFileDialog*, UINT*);
    HRESULT (STDMETHODCALLTYPE* Advise)(IFileDialog*, IFileDialogEvents*, DWORD*);
    HRESULT (STDMETHODCALLTYPE* Unadvise)(IFileDialog*, DWORD);
    HRESULT (STDMETHODCALLTYPE* SetOptions)(IFileDialog*, FILEOPENDIALOGOPTIONS);
    HRESULT (STDMETHODCALLTYPE* GetOptions)(IFileDialog*, FILEOPENDIALOGOPTIONS*);
    HRESULT (STDMETHODCALLTYPE* SetDefaultFolder)(IFileDialog*, IShellItem*);
    HRESULT (STDMETHODCALLTYPE* SetFolder)(IFileDialog*, IShellItem*);
    HRESULT (STDMETHODCALLTYPE* GetFolder)(IFileDialog*, IShellItem**);
    HRESULT (STDMETHODCALLTYPE* GetCurrentSelection)(IFileDialog*, IShellItem**);
    HRESULT (STDMETHODCALLTYPE* SetFileName)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* GetFileName)(IFileDialog*, LPWSTR*);
    HRESULT (STDMETHODCALLTYPE* SetTitle)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* SetOkButtonLabel)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* SetFileNameLabel)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* GetResult)(IFileDialog*, IShellItem**);
    HRESULT (STDMETHODCALLTYPE* AddPlace)(IFileDialog*, IShellItem*, FDAP);
    HRESULT (STDMETHODCALLTYPE* SetDefaultExtension)(IFileDialog*, LPCWSTR);
    HRESULT (STDMETHODCALLTYPE* Close)(IFileDialog*, HRESULT);
    HRESULT (STDMETHODCALLTYPE* SetClientGuid)(IFileDialog*, REFGUID);
    HRESULT (STDMETHODCALLTYPE* ClearClientData)(IFileDialog*);
    HRESULT (STDMETHODCALLTYPE* SetFilter)(IFileDialog*, IShellItemFilter*);
    HRESULT (STDMETHODCALLTYPE* SetSaveAsItem)(IFileDialog*, IShellItem*);
    HRESULT (STDMETHODCALLTYPE* SetProperties)(IFileDialog*, IPropertyStore*);
    HRESULT (STDMETHODCALLTYPE* SetCollectedProperties)(IFileDialog*, IPropertyDescriptionList*, BOOL);
    HRESULT (STDMETHODCALLTYPE* GetProperties)(IFileDialog*, IPropertyStore**);
    HRESULT (STDMETHODCALLTYPE* ApplyProperties)(IFileDialog*, IShellItem*, IPropertyStore*, HWND, IFileOperationProgressSink*);
};

HRESULT STDMETHODCALLTYPE Proxy_QueryInterface(IFileDialog* This, REFIID riid, void** ppvObject) {
    DialogProxy* s = self_of(This);
    if (!ppvObject) return E_POINTER;
    *ppvObject = nullptr;
    if (riid == IID_IUnknown || riid == IID_IModalWindow || riid == IID_IFileDialog ||
        (s->is_save ? (riid == IID_IFileSaveDialog) : (riid == IID_IFileOpenDialog))) {
        This->AddRef();
        *ppvObject = This;
        return S_OK;
    }
    // For everything else, hand out the real object (it was created up front precisely for this).
    return s->real->QueryInterface( riid, ppvObject);
}

FileOpenDialogVtbl g_open_vtbl = {
    Proxy_QueryInterface, Proxy_AddRef, Proxy_Release,
    Proxy_Show, Proxy_SetFileTypes, Proxy_SetFileTypeIndex, Proxy_GetFileTypeIndex,
    Proxy_Advise, Proxy_Unadvise, Proxy_SetOptions, Proxy_GetOptions,
    Proxy_SetDefaultFolder, Proxy_SetFolder, Proxy_GetFolder, Proxy_GetCurrentSelection,
    Proxy_SetFileName, Proxy_GetFileName, Proxy_SetTitle, Proxy_SetOkButtonLabel,
    Proxy_SetFileNameLabel, Proxy_GetResult, Proxy_AddPlace, Proxy_SetDefaultExtension,
    Proxy_Close, Proxy_SetClientGuid, Proxy_ClearClientData, Proxy_SetFilter,
    ProxyOpen_GetResults, ProxyOpen_GetSelectedItems,
};

FileSaveDialogVtbl g_save_vtbl = {
    Proxy_QueryInterface, Proxy_AddRef, Proxy_Release,
    Proxy_Show, Proxy_SetFileTypes, Proxy_SetFileTypeIndex, Proxy_GetFileTypeIndex,
    Proxy_Advise, Proxy_Unadvise, Proxy_SetOptions, Proxy_GetOptions,
    Proxy_SetDefaultFolder, Proxy_SetFolder, Proxy_GetFolder, Proxy_GetCurrentSelection,
    Proxy_SetFileName, Proxy_GetFileName, Proxy_SetTitle, Proxy_SetOkButtonLabel,
    Proxy_SetFileNameLabel, Proxy_GetResult, Proxy_AddPlace, Proxy_SetDefaultExtension,
    Proxy_Close, Proxy_SetClientGuid, Proxy_ClearClientData, Proxy_SetFilter,
    ProxySave_SetSaveAsItem, ProxySave_SetProperties, ProxySave_SetCollectedProperties,
    ProxySave_GetProperties, ProxySave_ApplyProperties,
};

IFileOpenDialog* make_open_proxy(IFileOpenDialog* real) {
    DialogProxy* s = static_cast<DialogProxy*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DialogProxy)));
    if (!s) return nullptr;
    s->real = real;
    s->is_save = false;
    // NB: lpVtbl type differs between open/save; store through the common base layout.
    auto* p = reinterpret_cast<IFileOpenDialog*>(s);
    *reinterpret_cast<FileOpenDialogVtbl**>(p) = &g_open_vtbl;
    return p;
}

IFileSaveDialog* make_save_proxy(IFileSaveDialog* real) {
    DialogProxy* s = static_cast<DialogProxy*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DialogProxy)));
    if (!s) return nullptr;
    s->real = real;
    s->real_save = real; // same object, second ref held via direct pointer (Released once in Release)
    real->AddRef();      // balance for real_save pointer
    s->is_save = true;
    auto* p = reinterpret_cast<IFileSaveDialog*>(s);
    *reinterpret_cast<FileSaveDialogVtbl**>(p) = &g_save_vtbl;
    return p;
}

// ---------------------------------------------------------------------------
// IAT interposition (never fixes up foreign code bytes; only module's own IAT entries)
// ---------------------------------------------------------------------------
typedef HRESULT (STDAPICALLTYPE* PFN_CoCreateInstance)(REFCLSID, IUnknown*, DWORD, REFIID, LPVOID*);
static PFN_CoCreateInstance g_orig_CoCreateInstance = nullptr;

typedef BOOL (WINAPI* PFN_GetOpenFileNameW)(LPOPENFILENAMEW);
static PFN_GetOpenFileNameW g_orig_GetOpenFileNameW = nullptr;
typedef BOOL (WINAPI* PFN_GetSaveFileNameW)(LPOPENFILENAMEW);
static PFN_GetSaveFileNameW g_orig_GetSaveFileNameW = nullptr;

HRESULT STDAPICALLTYPE Detour_CoCreateInstance(REFCLSID rclsid, IUnknown* pUnkOuter, DWORD dwClsContext,
                                               REFIID riid, LPVOID* ppv) {
    const bool is_target = IsEqualGUID(rclsid, CLSID_FileOpenDialog) || IsEqualGUID(rclsid, CLSID_FileSaveDialog);
    if (!is_target) {
        if (g_orig_CoCreateInstance) return g_orig_CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv);
        return REGDB_E_CLASSNOTREG;
    }
    // Only intercept when the caller wants the dialog interface itself (not e.g. IUnknown/customQI).
    const bool wants_file_dialog = IsEqualGUID(riid, IID_IFileOpenDialog) || IsEqualGUID(riid, IID_IFileSaveDialog) || IsEqualGUID(riid, IID_IFileDialog);
    const bool want_open = IsEqualGUID(rclsid, CLSID_FileOpenDialog);
    const bool want_save = !want_open;
    if (!kind_allowed_by_scope(want_save)) {
        if (g_orig_CoCreateInstance) return g_orig_CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv);
        return REGDB_E_CLASSNOTREG;
    }
    IUnknown* real = nullptr;
    HRESULT hr = g_orig_CoCreateInstance
        ? g_orig_CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, reinterpret_cast<LPVOID*>(&real))
        : REGDB_E_CLASSNOTREG;
    if (FAILED(hr) || !real) return hr;
    if (!wants_file_dialog) return hr; // hand out the real object untouched
    // Wrap
    if (want_open) {
        auto* ro = static_cast<IFileOpenDialog*>(static_cast<void*>(real));
        IFileOpenDialog* proxy = make_open_proxy(ro);
        if (!proxy) { *ppv = real; return hr; } // OOM: give them the real thing
        *ppv = proxy;
        return S_OK;
    }
    auto* rs = static_cast<IFileSaveDialog*>(static_cast<void*>(real));
    IFileSaveDialog* proxy = make_save_proxy(rs);
    if (!proxy) { *ppv = real; return hr; }
    *ppv = proxy;
    return S_OK;
}

// Classic-dialog path (OPENFILENAMEW): synthesize modern equivalents and answer via proxy Show().
BOOL WINAPI Detour_GetOpenFileNameW(LPOPENFILENAMEW lpofn) {
    if (!lpofn) return g_orig_GetOpenFileNameW ? g_orig_GetOpenFileNameW(lpofn) : FALSE;
    IFileOpenDialog* dlg = nullptr;
    const HRESULT hr = Detour_CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                               IID_IFileOpenDialog, reinterpret_cast<LPVOID*>(&dlg));
    if (FAILED(hr) || !dlg) {
        return g_orig_GetOpenFileNameW ? g_orig_GetOpenFileNameW(lpofn) : FALSE;
    }
    DialogProxy* ps = checked_proxy_of(reinterpret_cast<IFileDialog*>(dlg));
    if (!ps) { // scope gate declined inside CoCreateInstance -> real object -> native dialog
        dlg->Release();
        return g_orig_GetOpenFileNameW ? g_orig_GetOpenFileNameW(lpofn) : FALSE;
    }
    ps->wants_no_native_fallback = true;
    dlg->SetTitle( lpofn->lpstrTitle);
    dlg->SetFileName( lpofn->lpstrFile);
    if (lpofn->lpstrDefExt) dlg->SetDefaultExtension( lpofn->lpstrDefExt);
    dlg->SetOptions( (lpofn->Flags & OFN_ALLOWMULTISELECT) ? FOS_ALLOWMULTISELECT : FILEOPENDIALOGOPTIONS{0});
    if (lpofn->lpstrInitialDir && *lpofn->lpstrInitialDir) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(lpofn->lpstrInitialDir, nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dlg->SetFolder( folder);
            folder->Release();
        }
    }
    COMDLG_FILTERSPEC specs[kMaxSpecs]{};
    int spec_count = 0;
    if (lpofn->lpstrFilter) {
        const wchar_t* p = lpofn->lpstrFilter;
        while (*p && spec_count < kMaxSpecs) {
            specs[spec_count].pszName = p;
            p += wcslen(p) + 1;
            if (!*p) break;
            specs[spec_count].pszSpec = p;
            p += wcslen(p) + 1;
            spec_count++;
        }
    }
    if (spec_count > 0) dlg->SetFileTypes( static_cast<UINT>(spec_count), specs);
    dlg->SetFileTypeIndex( lpofn->nFilterIndex ? lpofn->nFilterIndex : 1);

    const HRESULT show_hr = dlg->Show(lpofn->hwndOwner);
    if (show_hr == kHrFdtLaunchFailed) {
        dlg->Release();
        return g_orig_GetOpenFileNameW ? g_orig_GetOpenFileNameW(lpofn) : FALSE;
    }
    if (show_hr != S_OK) {
        dlg->Release();
        SetLastError(ERROR_CANCELLED);
        return FALSE;
    }
    // Harvest: chosen paths live in ps->chosen (UTF-8), dir in ps->result_dir
    const bool multi = (lpofn->Flags & OFN_ALLOWMULTISELECT) != 0;
    auto utf8_to_wide_buf = [&](const char* utf8, wchar_t* dst, size_t cap) {
        return utf8_to_wide(utf8, dst, static_cast<int>(cap));
    };
    if (multi && ps->chosen_count > 1) {
        // Classic multiselect format: <dir>\0<name1>\0<name2>\0\0
        wchar_t* outp = lpofn->lpstrFile;
        size_t remaining = lpofn->nMaxFile;
        auto emit = [&](const wchar_t* s) {
            if (!s) return false;
            const size_t len = wcslen(s);
            if (len + 1 > remaining) return false;
            if (len) memcpy(outp, s, len * sizeof(wchar_t));
            outp += len;
            *outp++ = L'\0';
            remaining -= len + 1;
            return true;
        };
        wchar_t dir_w[2048]{};
        utf8_to_wide_buf(ps->result_dir, dir_w, 2048);
        bool ok_emit = emit(dir_w);
        for (int i = 0; i < ps->chosen_count && ok_emit; ++i) {
            const char* full = ps->chosen[i];
            const char* base = full;
            for (const char* q = full; *q; ++q) if (*q == '\\' || *q == '/') base = q + 1;
            wchar_t name_w[1024]{};
            utf8_to_wide_buf(base, name_w, 1024);
            ok_emit = emit(name_w);
        }
        if (ok_emit && remaining >= 1) *outp = L'\0';
    } else {
        wchar_t w[4096]{};
        utf8_to_wide_buf(ps->chosen[0], w, 4096);
        wcsncpy_s(lpofn->lpstrFile, lpofn->nMaxFile, w, _TRUNCATE);
    }
    if (lpofn->lpstrFileTitle && !(lpofn->Flags & OFN_ALLOWMULTISELECT)) {
        const wchar_t* full = lpofn->lpstrFile;
        const wchar_t* base = full;
        for (const wchar_t* q = full; *q; ++q) if (*q == L'\\' || *q == L'/') base = q + 1;
        wcsncpy_s(lpofn->lpstrFileTitle, lpofn->nMaxFileTitle, base, _TRUNCATE);
    }
    dlg->Release();
    return TRUE;
}

BOOL WINAPI Detour_GetSaveFileNameW(LPOPENFILENAMEW lpofn) {
    if (!lpofn) return g_orig_GetSaveFileNameW ? g_orig_GetSaveFileNameW(lpofn) : FALSE;
    IFileSaveDialog* dlg = nullptr;
    const HRESULT hr = Detour_CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                               IID_IFileSaveDialog, reinterpret_cast<LPVOID*>(&dlg));
    if (FAILED(hr) || !dlg) {
        return g_orig_GetSaveFileNameW ? g_orig_GetSaveFileNameW(lpofn) : FALSE;
    }
    DialogProxy* ps = checked_proxy_of(reinterpret_cast<IFileDialog*>(dlg));
    if (!ps) {
        dlg->Release();
        return g_orig_GetSaveFileNameW ? g_orig_GetSaveFileNameW(lpofn) : FALSE;
    }
    ps->wants_no_native_fallback = true;
    dlg->SetTitle( lpofn->lpstrTitle);
    dlg->SetFileName( lpofn->lpstrFile);
    if (lpofn->lpstrDefExt) dlg->SetDefaultExtension( lpofn->lpstrDefExt);
    dlg->SetOptions( FILEOPENDIALOGOPTIONS{0});
    if (lpofn->lpstrInitialDir && *lpofn->lpstrInitialDir) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(lpofn->lpstrInitialDir, nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dlg->SetFolder( folder);
            folder->Release();
        }
    }
    // Classic save dialogs never carry extension-in-filename restrictions; pass the filter through.
    COMDLG_FILTERSPEC specs[kMaxSpecs]{};
    int spec_count = 0;
    if (lpofn->lpstrFilter) {
        const wchar_t* p = lpofn->lpstrFilter;
        while (*p && spec_count < kMaxSpecs) {
            specs[spec_count].pszName = p;
            p += wcslen(p) + 1;
            if (!*p) break;
            specs[spec_count].pszSpec = p;
            p += wcslen(p) + 1;
            spec_count++;
        }
    }
    if (spec_count > 0) dlg->SetFileTypes( static_cast<UINT>(spec_count), specs);
    dlg->SetFileTypeIndex( lpofn->nFilterIndex ? lpofn->nFilterIndex : 1);

    const HRESULT show_hr = dlg->Show(lpofn->hwndOwner);
    if (show_hr == kHrFdtLaunchFailed) {
        dlg->Release();
        return g_orig_GetSaveFileNameW ? g_orig_GetSaveFileNameW(lpofn) : FALSE;
    }
    if (show_hr != S_OK) {
        dlg->Release();
        SetLastError(ERROR_CANCELLED);
        return FALSE;
    }
    wchar_t w[4096]{};
    utf8_to_wide(ps->chosen[0], w, 4096);
    wcsncpy_s(lpofn->lpstrFile, lpofn->nMaxFile, w, _TRUNCATE);
    if (lpofn->lpstrFileTitle) {
        const wchar_t* full = lpofn->lpstrFile;
        const wchar_t* base = full;
        for (const wchar_t* q = full; *q; ++q) if (*q == L'\\' || *q == L'/') base = q + 1;
        wcsncpy_s(lpofn->lpstrFileTitle, lpofn->nMaxFileTitle, base, _TRUNCATE);
    }
    dlg->Release();
    return TRUE;
}

// Patch one module's import address table. Returns number of slots patched.
int patch_module_iat(HMODULE module, const wchar_t* import_module, const char* import_name, void* detour) {
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(module);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(reinterpret_cast<BYTE*>(module) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return 0;

    int patched = 0;
    auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(reinterpret_cast<BYTE*>(module) + dir.VirtualAddress);
    for (; desc->Name; ++desc) {
        const wchar_t* name = reinterpret_cast<const wchar_t*>(reinterpret_cast<BYTE*>(module) + desc->Name);
        // Case-insensitive compare against import_module
        auto wlower = [](wchar_t ch) { return ch >= L'A' && ch <= L'Z' ? static_cast<wchar_t>(ch - L'A' + L'a') : ch; };
        const wchar_t* a = name;
        const wchar_t* b = import_module;
        bool match = true;
        while (*a || *b) {
            if (wlower(*a) != wlower(*b)) { match = false; break; }
            ++a; ++b;
        }
        if (!match) continue;
        if (!desc->FirstThunk) break;
        auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(reinterpret_cast<BYTE*>(module) + desc->FirstThunk);
        const auto* orig_thunk = reinterpret_cast<const IMAGE_THUNK_DATA*>(
            reinterpret_cast<BYTE*>(module) + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
        for (; thunk->u1.Function; ++thunk, ++orig_thunk) {
            if (IMAGE_SNAP_BY_ORDINAL(orig_thunk->u1.Ordinal)) continue;
            const auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(
                reinterpret_cast<BYTE*>(module) + orig_thunk->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(ibn->Name), import_name) != 0) continue;
            DWORD old_protect = 0;
            void** slot = reinterpret_cast<void**>(&thunk->u1.Function);
            if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old_protect)) continue;
            *slot = detour;
            VirtualProtect(slot, sizeof(void*), old_protect, &old_protect);
            patched++;
        }
    }
    return patched;
}

bool target_process_excluded() {
    // Never touch ourselves
    if (self_is_expstrap_process()) return true;
    // Session 0 (services) — no UI there anyway, but stay conservative
    DWORD session = 0;
    if (ProcessIdToSessionId(GetCurrentProcessId(), &session) && session == 0) return true;
    // Critical / shell / security processes by file name (case-insensitive). Notepad, mspaint,
    // wordpad and other stock *apps* under System32 ARE intercepted — only the processes that must
    // never be touched are excluded. Elevated apps are additionally protected by UIPI (the OS will
    // not load this DLL into higher-integrity processes at all).
    wchar_t path[32768]{};
    if (GetModuleFileNameW(nullptr, path, 32768) > 0) {
        const wchar_t* name = wcsrchr(path, L'\\');
        name = name ? name + 1 : path;
        static const wchar_t* const kExcluded[] = {
            L"system", L"registry", L"memcompression",
            L"smss.exe", L"csrss.exe", L"wininit.exe", L"winlogon.exe", L"services.exe",
            L"lsass.exe", L"lsaiso.exe", L"fontdrvhost.exe", L"dwm.exe", L"sihost.exe",
            L"msmpeng.exe", L"nisrv.exe", L"sgrmbroker.exe", L"spoolsv.exe", L"wmiprvse.exe",
            L"searchindexer.exe", L"searchprotocolhost.exe", L"searchfilterhost.exe",
            L"runtimebroker.exe", L"conhost.exe", L"ctfmon.exe", L"securityhealthservice.exe",
            L"securityhealthsystray.exe", L"startmenuexperiencehost.exe", L"shellexperiencehost.exe",
            L"textinputhost.exe", L"applicationframehost.exe", L"searchapp.exe", L"searchhost.exe",
            L"explorer.exe", // keep shell/Explorer stock
        };
        for (const wchar_t* e : kExcluded) {
            if (_wcsicmp(name, e) == 0) return true;
        }
    }
    return false;
}

void install_iat_detours() {
    if (target_process_excluded()) return;
    // Resolve the REAL export addresses FIRST — the detours chain to these, so they must be
    // non-null before any IAT slot is repointed. GetProcAddress bypasses IAT patches (it returns
    // the export header address), so the originals stay valid no matter how many slots we patch.
    if (!g_orig_GetOpenFileNameW || !g_orig_GetSaveFileNameW || !g_orig_CoCreateInstance) {
        HMODULE comdlg = GetModuleHandleW(L"comdlg32.dll");
        if (comdlg) {
            if (!g_orig_GetOpenFileNameW)
                g_orig_GetOpenFileNameW = reinterpret_cast<PFN_GetOpenFileNameW>(GetProcAddress(comdlg, "GetOpenFileNameW"));
            if (!g_orig_GetSaveFileNameW)
                g_orig_GetSaveFileNameW = reinterpret_cast<PFN_GetSaveFileNameW>(GetProcAddress(comdlg, "GetSaveFileNameW"));
        }
        HMODULE combase = GetModuleHandleW(L"combase.dll");
        if (combase && !g_orig_CoCreateInstance)
            g_orig_CoCreateInstance = reinterpret_cast<PFN_CoCreateInstance>(GetProcAddress(combase, "CoCreateInstance"));
        if (!g_orig_CoCreateInstance) {
            HMODULE ole32 = GetModuleHandleW(L"ole32.dll");
            if (ole32) g_orig_CoCreateInstance = reinterpret_cast<PFN_CoCreateInstance>(GetProcAddress(ole32, "CoCreateInstance"));
        }
    }
    HMODULE modules[256]{};
    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed)) return;
    const UINT count = needed / sizeof(HMODULE);
    for (UINT i = 0; i < count; ++i) {
#if defined(_MSC_VER)
        __try {
#endif
            patch_module_iat(modules[i], L"comdlg32.dll", "GetOpenFileNameW", reinterpret_cast<void*>(&Detour_GetOpenFileNameW));
            patch_module_iat(modules[i], L"comdlg32.dll", "GetSaveFileNameW", reinterpret_cast<void*>(&Detour_GetSaveFileNameW));
            // Only patch modules that import CoCreateInstance (very common) — but never combase/ole32 themselves
            wchar_t modpath[MAX_PATH]{};
            if (GetModuleFileNameExW(GetCurrentProcess(), modules[i], modpath, MAX_PATH) > 0) {
                if (wcsstr(modpath, L"combase.dll") || wcsstr(modpath, L"ole32.dll") ||
                    wcsstr(modpath, L"kernel32.dll") || wcsstr(modpath, L"ntdll.dll")) continue;
            }
            patch_module_iat(modules[i], L"combase.dll", "CoCreateInstance", reinterpret_cast<void*>(&Detour_CoCreateInstance));
            patch_module_iat(modules[i], L"ole32.dll", "CoCreateInstance", reinterpret_cast<void*>(&Detour_CoCreateInstance));
#if defined(_MSC_VER)
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            // One bad module must not kill the host process; skip it.
        }
#endif
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Hook & module entry
// ---------------------------------------------------------------------------
static HHOOK g_msg_hook = nullptr;
static volatile LONG g_install_once = 0;

LRESULT CALLBACK FdtGetMsgProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION &&
        InterlockedCompareExchange(&g_install_once, 1, 0) == 0) {
#if defined(_MSC_VER)
        __try {
#endif
            install_iat_detours();
#if defined(_MSC_VER)
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
#endif
    }
    return CallNextHookEx(g_msg_hook, code, wParam, lParam);
}

extern "C" __declspec(dllexport) HHOOK Fdt_InstallGlobalHook() {
    g_msg_hook = SetWindowsHookExW(WH_GETMESSAGE, FdtGetMsgProc, g_hModule, 0);
    return g_msg_hook;
}

extern "C" __declspec(dllexport) BOOL Fdt_UninstallGlobalHook() {
    if (!g_msg_hook) return TRUE;
    const BOOL ok = UnhookWindowsHookEx(g_msg_hook);
    g_msg_hook = nullptr;
    return ok;
}

extern "C" __declspec(dllexport) int Fdt_Version() { return 1; }

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*reserved*/) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            g_hModule = hModule;
            DisableThreadLibraryCalls(hModule);
            // Cheap checks only; real patching happens on the first HC_ACTION (loader lock is not held there).
            break;
        case DLL_PROCESS_DETACH:
            break;
    }
    return TRUE;
}
