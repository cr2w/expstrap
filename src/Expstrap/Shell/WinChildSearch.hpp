#pragma once
/// @file WinChildSearch.hpp
/// @brief Small shared helpers for recursive Win32 child-window lookup (used by the file-picker
///        interceptor and picker window when driving intercepted `#32770` dialogs). Windows only.

#if defined(_WIN32)

#include <windows.h>
#include <cwchar>
#include <string>
#include <vector>

namespace expstrap::win {

struct ChildSearchCtx {
    const wchar_t* class_name = nullptr; // match by class (when set)
    int dlg_ctrl_id = -1;                // match by control id (when >= 0)
    HWND found = nullptr;
};

inline BOOL CALLBACK child_search_enum_proc(HWND child, LPARAM lparam) {
    auto* ctx = reinterpret_cast<ChildSearchCtx*>(lparam);
    bool match = false;
    if (ctx->class_name && ctx->class_name[0]) {
        wchar_t buf[96]{};
        if (GetClassNameW(child, buf, 96) > 0 && _wcsicmp(buf, ctx->class_name) == 0) match = true;
    } else if (ctx->dlg_ctrl_id >= 0) {
        if (GetDlgCtrlID(child) == ctx->dlg_ctrl_id) match = true;
    }
    if (match) {
        ctx->found = child;
        return FALSE;
    }
    return TRUE;
}

inline HWND find_descendant(HWND root, const wchar_t* class_name) {
    if (!root) return nullptr;
    ChildSearchCtx ctx;
    ctx.class_name = class_name;
    EnumChildWindows(root, &child_search_enum_proc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

inline HWND find_descendant_by_id(HWND root, int dlg_ctrl_id) {
    if (!root) return nullptr;
    ChildSearchCtx ctx;
    ctx.dlg_ctrl_id = dlg_ctrl_id;
    EnumChildWindows(root, &child_search_enum_proc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

inline std::wstring window_text_w(HWND hwnd) {
    if (!hwnd) return {};
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int got = GetWindowTextW(hwnd, buf.data(), static_cast<int>(buf.size()));
    buf.resize(static_cast<size_t>(std::max(0, got)));
    return buf;
}

} // namespace expstrap::win

#endif // defined(_WIN32)
