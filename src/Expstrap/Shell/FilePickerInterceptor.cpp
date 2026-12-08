/// @file FilePickerInterceptor.cpp
/// @brief EXPERIMENTAL (§5): system-wide Open/Save dialog interception — see FilePickerInterceptor.hpp for the contract.

#include "FilePickerInterceptor.hpp"

#include "../Shell/WinUtils.hpp"
#include "../Shell/WinChildSearch.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <cctype>
#include <cwchar>
#include <chrono>
#include <cstring>
#include <iterator>
#include <utility>

namespace expstrap::shell {

// ---------------------------------------------------------------------------
// Pure helpers (cross-platform, unit-tested)
// ---------------------------------------------------------------------------

FileDialogScope parse_file_dialog_scope(std::string_view scope_text) noexcept {
    const std::string f = core::UnicodeText::fold_case(scope_text);
    if (f == "open-only") return FileDialogScope::OpenOnly;
    if (f == "save-only") return FileDialogScope::SaveOnly;
    return FileDialogScope::OpenAndSave;
}

const char* file_dialog_scope_to_string(FileDialogScope scope) noexcept {
    switch (scope) {
        case FileDialogScope::OpenOnly: return "open-only";
        case FileDialogScope::SaveOnly: return "save-only";
        case FileDialogScope::OpenAndSave:
        default: return "open-and-save";
    }
}

bool file_dialog_kind_in_scope(FileDialogKind kind, FileDialogScope scope) noexcept {
    switch (scope) {
        case FileDialogScope::OpenOnly: return kind == FileDialogKind::Open;
        case FileDialogScope::SaveOnly: return kind == FileDialogKind::Save;
        case FileDialogScope::OpenAndSave:
        default: return kind == FileDialogKind::Open || kind == FileDialogKind::Save;
    }
}

std::vector<std::string> parse_filter_extensions(std::string_view filter_text) {
    std::vector<std::string> out;
    const std::string text(filter_text);
    size_t i = 0;
    while (i < text.size()) {
        const size_t star = text.find('*', i);
        if (star == std::string::npos) break;
        const size_t dot = text.find('.', star + 1);
        if (dot == std::string::npos) break;
        if (dot != star + 1) { i = star + 1; continue; }
        size_t end = dot + 1;
        while (end < text.size()) {
            const unsigned char ch = static_cast<unsigned char>(text[end]);
            if (std::isalnum(ch) || ch == '_' || ch == '-') ++end;
            else break;
        }
        std::string ext = text.substr(dot, end - dot);
        if (ext != ".*" && ext != ".") {
            ext = core::UnicodeText::fold_case(ext);
            if (std::find(out.begin(), out.end(), ext) == out.end()) {
                out.push_back(std::move(ext));
            }
        }
        i = end;
    }
    if (out.size() == 1 && out.front() == ".*") out.clear();
    return out;
}

bool glob_component_matches(std::string_view name, std::string_view glob) noexcept {
    const std::string n = core::UnicodeText::fold_case(name);
    const std::string g = core::UnicodeText::fold_case(glob);
    size_t ni = 0, gi = 0, star = std::string::npos, mark = 0;
    while (ni < n.size()) {
        if (gi < g.size() && (g[gi] == '?' || g[gi] == n[ni])) { ++gi; ++ni; continue; }
        if (gi < g.size() && g[gi] == '*') { star = gi++; mark = ni; continue; }
        if (star != std::string::npos) { gi = star + 1; ++mark; ni = mark; continue; }
        return false;
    }
    while (gi < g.size() && g[gi] == '*') ++gi;
    return gi == g.size();
}

bool matches_any_glob(std::string_view file_name, const std::vector<std::string>& globs) noexcept {
    if (globs.empty()) return true;
    for (const auto& glob : globs) {
        // A bare ".png" glob means "*.png".
        if (!glob.empty() && glob.front() != '*' && glob.front() != '?') {
            const std::string with_star = "*" + glob;
            if (glob_component_matches(file_name, with_star)) return true;
        } else if (glob_component_matches(file_name, glob)) {
            return true;
        }
    }
    return false;
}

FileDialogKind classify_dialog_button_caption(std::string_view caption) noexcept {
    // Strip & mnemonics ("&Save" -> "Save") and fold case for multilingual matching.
    std::string stripped;
    stripped.reserve(caption.size());
    for (size_t i = 0; i < caption.size(); ++i) {
        if (caption[i] == '&') {
            if (i + 1 < caption.size() && caption[i + 1] == '&') { stripped.push_back('&'); ++i; continue; }
            continue; // drop mnemonic ampersand
        }
        stripped.push_back(caption[i]);
    }
    const std::string f = core::UnicodeText::fold_case(stripped);
    if (f.empty()) return FileDialogKind::Open;

    static const char* kSaveHints[] = {
        "save", "збереж", "сохрани", "сохранить", "запиши", "export", "guardar", "speichern",
    };
    static const char* kOpenHints[] = {
        "open", "відкри", "открой", "открыть", "abrir", "öffnen", "upload", "завантаж", "выбер",
        "вибер", "вибрат", "choose", "select", "load", "import", "attach", "browse",
    };
    for (const char* hint : kSaveHints) {
        if (f.find(hint) != std::string::npos) return FileDialogKind::Save;
    }
    for (const char* hint : kOpenHints) {
        if (f.find(hint) != std::string::npos) return FileDialogKind::Open;
    }
    return FileDialogKind::Open; // safest neutral default; documented in docs/file-picker.md
}

FileDialogKind classify_dialog_filter_text(std::string_view filter_text) noexcept {
    const std::string f = core::UnicodeText::fold_case(filter_text);
    if (f.find("save") != std::string::npos || f.find("збер") != std::string::npos || f.find("сохр") != std::string::npos) {
        return FileDialogKind::Save;
    }
    if (f.find("open") != std::string::npos || f.find("відкри") != std::string::npos || f.find("откры") != std::string::npos) {
        return FileDialogKind::Open;
    }
    return FileDialogKind::None;
}

FileDialogKind classify_dialog_kind(std::string_view title, std::string_view ok_caption, std::string_view filter_text) noexcept {
    // 1) The OK button caption is the strongest signal when reachable (classic comdlg32 dialogs).
    const std::string ok_fold = core::UnicodeText::fold_case(ok_caption);
    if (!ok_fold.empty()) {
        const FileDialogKind by_btn = classify_dialog_button_caption(ok_caption);
        // classify_dialog_button_caption defaults to Open when nothing matches, so re-check for a real match.
        for (const char* hint : {"save", "збер", "сохр", "спомн", "запиши", "export", "guardar", "speichern", "open", "відкри", "откры", "abrir", "öffnen"}) {
            if (ok_fold.find(hint) != std::string::npos) return by_btn;
        }
    }
    // 2) Dialog title — always readable on both classic and DirectUI dialogs ("Save As", "Open", "Open File", "Save File").
    const std::string t = core::UnicodeText::fold_case(title);
    if (!t.empty()) {
        if (t.find("save") != std::string::npos || t.find("збереж") != std::string::npos ||
            t.find("сохр") != std::string::npos || t.find("speichern") != std::string::npos ||
            t.find("guardar") != std::string::npos || t.find("запис") != std::string::npos) {
            return FileDialogKind::Save;
        }
        if (t.find("open") != std::string::npos || t.find("відкри") != std::string::npos ||
            t.find("откры") != std::string::npos || t.find("öffnen") != std::string::npos ||
            t.find("abrir") != std::string::npos || t.find("upload") != std::string::npos ||
            t.find("import") != std::string::npos || t.find("вбір") != std::string::npos) {
            return FileDialogKind::Open;
        }
    }
    // 3) Filter line — last resort before the Open default.
    const FileDialogKind by_filter = classify_dialog_filter_text(filter_text);
    if (by_filter != FileDialogKind::None) return by_filter;
    return FileDialogKind::Open;
}

std::wstring FilePickerInterceptor::build_picker_command_line(const PickerLaunch& launch, const std::wstring& self_exe_wide) {
    auto shq = [](std::string_view utf8_value) {
        // Values may not contain raw quotes; degrade them to apostrophes instead of breaking the command line.
        std::string clean(utf8_value);
        for (auto& ch : clean) {
            if (ch == '"' || ch == '\r' || ch == '\n') ch = '\'';
        }
        std::wstring w = win::utf8_to_wide(clean);
        return L"\"" + w + L"\"";
    };

    std::wstring cmd = L"\"" + self_exe_wide + L"\" --picker-mode --mode=";
    cmd += (launch.kind == FileDialogKind::Save) ? L"save" : L"open";
    cmd += L" --parent-hwnd=" + win::utf8_to_wide(launch.parent_hwnd);
    if (launch.width > 0 && launch.height > 0) {
        cmd += L" --origin=" + win::utf8_to_wide(std::to_string(launch.origin_x) + "," +
                                                  std::to_string(launch.origin_y) + "," +
                                                  std::to_string(launch.width) + "," +
                                                  std::to_string(launch.height));
    }
    if (!launch.initial_dir.empty()) cmd += L" --initial-dir=" + shq(launch.initial_dir);
    if (!launch.filter_text.empty()) cmd += L" --filter=" + shq(launch.filter_text);
    if (!launch.default_name.empty()) cmd += L" --default-name=" + shq(launch.default_name);
    if (!launch.title.empty())       cmd += L" --title=" + shq(launch.title);
    return cmd;
}

// ---------------------------------------------------------------------------
// Win32 interception
// ---------------------------------------------------------------------------

#if defined(_WIN32)

#include <windows.h>
#include <shellapi.h>

namespace {

constexpr uint32_t kEventObjectCreate = 0x8000; // EVENT_OBJECT_CREATE
constexpr uint32_t kEventObjectShow   = 0x8002; // EVENT_OBJECT_SHOW
constexpr long     kObjIdWindow       = 0x00000000; // OBJID_WINDOW
constexpr long     kChildIdSelf       = 0x00000000; // CHILDID_SELF
constexpr uint64_t kHandledExpiryMs   = 10'000;
constexpr int      kIdOkButton         = 1; // IDOK

using win::find_descendant;
using win::find_descendant_by_id;
using win::window_text_w;

struct ComboTextCollector {
    std::wstring* out = nullptr;
    size_t wanted_index = 0;
    size_t seen = 0;
};

BOOL CALLBACK combo_enum_proc(HWND child, LPARAM lparam) {
    auto* ctx = reinterpret_cast<ComboTextCollector*>(lparam);
    wchar_t buf[96]{};
    if (GetClassNameW(child, buf, 96) > 0 && _wcsicmp(buf, L"ComboBox") == 0) {
        if (ctx->seen == ctx->wanted_index) {
            const int len = GetWindowTextLengthW(child);
            if (len > 0) {
                std::wstring t(static_cast<size_t>(len) + 1, L'\0');
                const int got = GetWindowTextW(child, t.data(), static_cast<int>(t.size()));
                t.resize(static_cast<size_t>(std::max(0, got)));
                *ctx->out = std::move(t);
            }
            return FALSE;
        }
        ++ctx->seen;
    }
    return TRUE;
}

/// Read the text of the Nth descendant ComboBox (modern dialogs expose the "Files of type" combo there).
std::wstring combo_text_at_index(HWND root, size_t index) {
    std::wstring text;
    ComboTextCollector ctx{&text, index, 0};
    EnumChildWindows(root, &combo_enum_proc, reinterpret_cast<LPARAM>(&ctx));
    return text;
}

std::string read_edit_text(HWND parent_combo_or_dialog) {
    HWND edit = nullptr;
    wchar_t cls[96]{};
    if (GetClassNameW(parent_combo_or_dialog, cls, 96) > 0 && _wcsicmp(cls, L"ComboBoxEx32") == 0) {
        edit = find_descendant(parent_combo_or_dialog, L"Edit");
    } else {
        edit = find_descendant(parent_combo_or_dialog, L"Edit");
    }
    if (!edit) return {};
    const int len = GetWindowTextLengthW(edit);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int got = GetWindowTextW(edit, buf.data(), static_cast<int>(buf.size()));
    buf.resize(static_cast<size_t>(std::max(0, got)));
    return win::wide_to_utf8(buf);
}

} // namespace

bool FilePickerInterceptor::probe_dialog(void* hwnd_v, PickerLaunch& out, FileDialogScope scope) {
    HWND hwnd = static_cast<HWND>(hwnd_v);
    if (!IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;

    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, 64) == 0) return false;
    if (_wcsicmp(cls, L"#32770") != 0) return false; // classic dialog class (common + modern shell pickers)

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return false;  // never intercept our own picker

    // Modern (Vista+) IFileOpenDialog/IFileSaveDialog embed a DirectUIHWND view;
    // legacy (comdlg32) dialogs carry a ComboBoxEx32 directly. Require one or the other.
    const bool modern_shape = find_descendant(hwnd, L"DirectUIHWND") != nullptr;
    const HWND file_combo   = find_descendant(hwnd, L"ComboBoxEx32");
    if (!modern_shape && !file_combo) return false;

    out = PickerLaunch{};
    out.parent_hwnd = std::to_string(reinterpret_cast<uint64_t>(hwnd));
    RECT rc{};
    if (GetWindowRect(hwnd, &rc)) {
        out.origin_x = rc.left; out.origin_y = rc.top;
        out.width    = std::max(0, static_cast<int>(rc.right - rc.left));
        out.height   = std::max(0, static_cast<int>(rc.bottom - rc.top));
    }
    out.title = win::wide_to_utf8(window_text_w(hwnd));

    // Filename / default name: prefer the ComboBoxEx32's nested edit, fall back to the first edit child.
    if (file_combo) out.default_name = read_edit_text(file_combo);
    if (out.default_name.empty()) out.default_name = read_edit_text(hwnd);

    // "Files of type" filter: modern dialogs keep it in the last descendant ComboBox carrying '*'.
    for (size_t i = 0; i < 4; ++i) {
        const std::wstring c = combo_text_at_index(hwnd, i);
        if (c.empty()) break;
        const std::string c8 = win::wide_to_utf8(c);
        if (c8.find('*') != std::string::npos) { out.filter_text = c8; break; }
        if (out.filter_text.empty()) out.filter_text = c8;
    }

    // Classify Open vs Save: OK button (classic) → dialog TITLE (modern DirectUI) → filter line.
    // Modern common-item dialogs have no IDOK descendant, so title is the primary signal there.
    std::string ok_caption;
    if (const HWND ok_btn = find_descendant_by_id(hwnd, kIdOkButton)) {
        ok_caption = win::wide_to_utf8(window_text_w(ok_btn));
    }
    out.kind = classify_dialog_kind(out.title, ok_caption, out.filter_text);

    if (!file_dialog_kind_in_scope(out.kind, scope)) return false;
    return true;
}

FilePickerInterceptor& FilePickerInterceptor::instance() {
    static FilePickerInterceptor inst;
    return inst;
}

FilePickerInterceptor::~FilePickerInterceptor() {
    stop();
}

bool FilePickerInterceptor::already_handled(uint64_t hwnd_value) {
    std::lock_guard<std::mutex> lock(handled_mutex_);
    const uint64_t now = GetTickCount64();
    handled_hwnds_.erase(
        std::remove_if(handled_hwnds_.begin(), handled_hwnds_.end(),
                       [now](const std::pair<uint64_t, uint64_t>& e) { return now - e.second > kHandledExpiryMs; }),
        handled_hwnds_.end());
    for (const auto& e : handled_hwnds_) {
        if (e.first == hwnd_value) return true;
    }
    handled_hwnds_.emplace_back(hwnd_value, now);
    return false;
}

void CALLBACK FilePickerInterceptor::winevent_proc(HWINEVENTHOOK /*hook_handle*/, DWORD event, HWND hwnd,
                                                   LONG id_object, LONG id_child,
                                                   DWORD /*event_thread*/, DWORD /*event_time*/) {
    if (!hwnd) return;
    if (event != kEventObjectShow && event != kEventObjectCreate) return;
    if (id_object != kObjIdWindow || id_child != kChildIdSelf) return;
    instance().on_dialog_shown(hwnd);
}

void FilePickerInterceptor::on_dialog_shown(void* hwnd) {
    if (!running_.load()) return;
    const auto scope = static_cast<FileDialogScope>(scope_.load());

    PickerLaunch launch;
    if (!probe_dialog(hwnd, launch, scope)) return;

    const uint64_t key = reinterpret_cast<uint64_t>(hwnd);
    if (already_handled(key)) return;

    // Hide the native dialog FIRST — if the picker fails to spawn we must restore it so the user never loses a dialog.
    ShowWindow(static_cast<HWND>(hwnd), SW_HIDE);

    wchar_t self_exe[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, self_exe, static_cast<DWORD>(std::size(self_exe)));
    if (len == 0) {
        ShowWindow(static_cast<HWND>(hwnd), SW_SHOW);
        return;
    }
    const std::wstring self_wide(self_exe, len);
    std::wstring cmd = build_picker_command_line(launch, self_wide);
    std::vector<wchar_t> mutable_cmd(cmd.begin(), cmd.end());
    mutable_cmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(self_wide.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE,
                                   0, nullptr, nullptr, &si, &pi);
    if (!ok) {
        ShowWindow(static_cast<HWND>(hwnd), SW_SHOW); // restore: never strand the user without a dialog
        OutputDebugStringW(L"[expstrap] file-picker interceptor: failed to launch --picker-mode, restored native dialog\n");
        return;
    }
    CloseHandle(pi.hThread);
    add_picker_watch(hwnd, pi.hProcess); // pi.hProcess stays open until the watcher observes the picker's exit code
}

void FilePickerInterceptor::add_picker_watch(void* dialog_hwnd, void* process_handle) {
    std::lock_guard<std::mutex> lock(watch_mutex_);
    hidden_watches_.emplace_back(dialog_hwnd, process_handle);
    if (!watch_thread_.joinable()) {
        watch_thread_ = std::thread([this]() { watch_thread_main(); });
    }
}

bool FilePickerInterceptor::poll_hidden_watches() {
    std::lock_guard<std::mutex> lock(watch_mutex_);
    for (auto it = hidden_watches_.begin(); it != hidden_watches_.end();) {
        const HANDLE proc = static_cast<HANDLE>(it->second);
        if (WaitForSingleObject(proc, 0) != WAIT_OBJECT_0) {
            // Picker still open: keep the native dialog hidden even if the host app re-shows it
            // (some hosts reposition/re-activate their dialog on timers). Otherwise the user sees
            // both pickers stacked, which is exactly the bug we're fixing.
            HWND dlg = static_cast<HWND>(it->first);
            if (IsWindow(dlg) && IsWindowVisible(dlg)) {
                ShowWindow(dlg, SW_HIDE);
            }
            ++it;
            continue;
        }
        DWORD code = 1;
        GetExitCodeProcess(proc, &code);
        HWND dlg = static_cast<HWND>(it->first);
        if (code != 42 && code != 43 && IsWindow(dlg) && !IsWindowVisible(dlg)) {
            // Picker crashed or was task-killed without delivering: restore the native dialog.
            ShowWindow(dlg, SW_SHOW);
            SetForegroundWindow(dlg);
        }
        CloseHandle(proc);
        it = hidden_watches_.erase(it);
    }
    return hidden_watches_.empty();
}

void FilePickerInterceptor::watch_thread_main() {
    // 200 ms granularity; exits as soon as no hidden dialogs remain (e.g. all pickers resolved).
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (poll_hidden_watches()) {
            watch_finished_.store(true);
            return;
        }
    }
}

void FilePickerInterceptor::restore_all_watched() {
    {
        std::lock_guard<std::mutex> lock(watch_mutex_);
        for (const auto& [dlg_raw, proc_raw] : hidden_watches_) {
            HWND dlg = static_cast<HWND>(dlg_raw);
            if (IsWindow(dlg) && !IsWindowVisible(dlg)) {
                ShowWindow(dlg, SW_SHOW); // unhooking: bring hidden native dialogs back
            }
            CloseHandle(static_cast<HANDLE>(proc_raw));
        }
        hidden_watches_.clear();
    }
    if (watch_thread_.joinable()) watch_thread_.join(); // wakes, sees empty list, exits
    watch_finished_.store(true);
}

void FilePickerInterceptor::hook_thread_main() {
    mutex_handle_ = CreateMutexW(nullptr, TRUE, kHookMutexName);
    if (mutex_handle_ && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(static_cast<HANDLE>(mutex_handle_));
        mutex_handle_ = nullptr;
        OutputDebugStringW(L"[expstrap] file-picker interceptor: another hook owner exists; this instance stands down\n");
        running_.store(false);
        return;
    }

    hook_handle_ = SetWinEventHook(kEventObjectCreate, kEventObjectShow, nullptr,
                                   &FilePickerInterceptor::winevent_proc,
                                   0, 0,
                                   WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!hook_handle_) {
        if (mutex_handle_) CloseHandle(static_cast<HANDLE>(mutex_handle_));
        mutex_handle_ = nullptr;
        OutputDebugStringW(L"[expstrap] file-picker interceptor: SetWinEventHook failed\n");
        running_.store(false);
        return;
    }

    hook_thread_id_.store(GetCurrentThreadId());
    running_.store(true);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    UnhookWinEvent(static_cast<HWINEVENTHOOK>(hook_handle_));
    hook_handle_ = nullptr;
    if (mutex_handle_) {
        ReleaseMutex(static_cast<HANDLE>(mutex_handle_));
        CloseHandle(static_cast<HANDLE>(mutex_handle_));
        mutex_handle_ = nullptr;
    }
    hook_thread_id_.store(0);
    running_.store(false);
}

bool FilePickerInterceptor::start() {
    std::lock_guard<std::mutex> lock(start_mutex_);
    if (running_.load()) return true;
    if (hook_thread_.joinable()) hook_thread_.join();

    running_.store(true); // optimistic; hook_thread_main clears it on failure
    hook_thread_ = std::thread([this]() { hook_thread_main(); });

    // Wait (max ~2 s) until the hook reports ready or the thread gives up.
    for (int i = 0; i < 200 && hook_thread_id_.load() == 0 && running_.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (hook_thread_id_.load() == 0 && hook_thread_.joinable()) {
        hook_thread_.join(); // failure path already cleaned up
        return false;
    }
    return true;
}

void FilePickerInterceptor::stop() noexcept {
    uint32_t tid = hook_thread_id_.load();
    if (tid != 0) {
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    }
    if (hook_thread_.joinable()) hook_thread_.join();
    restore_all_watched(); // fail-safe: never leave a hidden native dialog behind when unhooking
}

bool FilePickerInterceptor::is_running() const noexcept {
    return running_.load();
}

void FilePickerInterceptor::sync_with_settings(bool enabled, std::string_view scope) {
    scope_.store(static_cast<int>(parse_file_dialog_scope(scope)));
    if (enabled) {
        start();
    } else {
        stop();
    }
}

#else // !defined(_WIN32)

bool FilePickerInterceptor::probe_dialog(void*, PickerLaunch&, FileDialogScope) { return false; }

FilePickerInterceptor& FilePickerInterceptor::instance() {
    static FilePickerInterceptor inst;
    return inst;
}

FilePickerInterceptor::~FilePickerInterceptor() = default;
bool FilePickerInterceptor::start() { return false; }
void FilePickerInterceptor::stop() noexcept {}
bool FilePickerInterceptor::is_running() const noexcept { return false; }
void FilePickerInterceptor::sync_with_settings(bool, std::string_view) {}

#endif // defined(_WIN32)

} // namespace expstrap::shell
