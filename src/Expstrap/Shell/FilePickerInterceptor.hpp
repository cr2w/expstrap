#pragma once
/// @file FilePickerInterceptor.hpp
/// @brief EXPERIMENTAL (§5): System-wide Open/Save file dialog interception, "Method 1" from docs/file-picker.md —
///        a `SetWinEventHook(EVENT_OBJECT_CREATE .. EVENT_OBJECT_SHOW)` listener running in a dedicated message
///        thread detects shell file dialogs (`#32770` with a `DirectUIHWND` view or a legacy `ComboBoxEx32`),
///        hides the native dialog, and re-opens it in expstrap via `expstrap.exe --picker-mode ...`.
///
///        Safety properties (all deliberate):
///        - ZERO DLL injection / vtable hooks into foreign processes (unlike Method 2).
///        - The interceptor runs on a dedicated thread that only exists while
///          `AppSettings.replace_file_dialogs` is `true`; `stop()` unhooks instantly.
///        - A per-machine named mutex (`Local\expstrap-file-dialog-hook-v1`) guarantees a single hook owner.
///        - If launching the picker fails, the original dialog is un-hidden (`SW_SHOW`) — the user never loses
///          a dialog to a failed hand-off.
///        - Duplicate hand-offs of the same HWND are debounced with a 10 s handled-set.
///        - Non-`#32770` windows, windows of our own process, and dialogs without a file-combo are ignored.
///
///        Windows 10 & 11. Linux builds compile the pure filter/scope/classification helpers only and
///        `start()` is a no-op returning `false`.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
  #include <windows.h>
  #include <atomic>
  #include <cstdint>
  #include <mutex>
  #include <thread>
  #include <utility>
  #include <vector>
#endif

namespace expstrap::shell {

enum class FileDialogKind : uint8_t {
    None = 0,
    Open = 1,
    Save = 2,
};

enum class FileDialogScope : uint8_t {
    OpenAndSave = 0,  // "open-and-save" (default)
    OpenOnly    = 1,  // "open-only"
    SaveOnly    = 2,  // "save-only"
};

FileDialogScope parse_file_dialog_scope(std::string_view scope_text) noexcept;
const char* file_dialog_scope_to_string(FileDialogScope scope) noexcept;
bool file_dialog_kind_in_scope(FileDialogKind kind, FileDialogScope scope) noexcept;

/// @summary Parse a classic filter expression like `"*.png;*.jpg;*.webp"` (as found in the picker's
///          "Files of type" combo) into lowercase extension globs (`.png`, `.jpg`).
///          Accepts `All Files (*.*)`, `*.*`, `*.` and strips friendly text. Returns empty = match-all.
std::vector<std::string> parse_filter_extensions(std::string_view filter_text);

/// @summary Case-insensitive glob match for a single path component (`*` and `?` only).
bool glob_component_matches(std::string_view name, std::string_view glob) noexcept;

/// @summary True when `file_name` matches any glob in `globs`; an empty list means "match all".
bool matches_any_glob(std::string_view file_name, const std::vector<std::string>& globs) noexcept;

/// @summary Classify a picker button caption ("&Open", "Open &Upload", "Save", "Сохранить", "Tie\x0301t...").
///          Non-English captions fall back to client-area inspection performed by the caller; unknown => Open.
FileDialogKind classify_dialog_button_caption(std::string_view caption) noexcept;

/// @summary True when `filter_text` smells like a "save as" filter line (used as a last-resort classifier).
FileDialogKind classify_dialog_filter_text(std::string_view filter_text) noexcept;

/// @summary Combined classifier for modern dialogs whose OK button is a DirectUI control with no
///          child control ID (so `find_descendant_by_id(hwnd, IDOK)` fails) — falls back to the
///          dialog TITLE ("Save As" / "Open") then the filter line. Unknown => Open.
FileDialogKind classify_dialog_kind(std::string_view title, std::string_view ok_caption, std::string_view filter_text) noexcept;

class FilePickerInterceptor {
public:
    static FilePickerInterceptor& instance();

    FilePickerInterceptor(const FilePickerInterceptor&) = delete;
    FilePickerInterceptor& operator=(const FilePickerInterceptor&) = delete;

    /// @summary Start the WinEventHook message thread (idempotent). Returns true when the hook is live.
    ///          Non-Windows: no-op, returns false.
    bool start();

    /// @summary Stop the hook thread and release the named mutex (idempotent).
    void stop() noexcept;

    bool is_running() const noexcept;

    /// @summary Apply the experimental settings: enabled + scope are cached for the hook thread.
    ///          Starts/stops the hook to match `AppSettings.replace_file_dialogs`.
    void sync_with_settings(bool enabled, std::string_view scope);

    /// @summary Named mutex that guarantees a single system-wide hook owner.
    static constexpr const wchar_t* kHookMutexName = L"Local\\expstrap-file-dialog-hook-v1";

    /// @summary exe-relative picker options handed to `expstrap --picker-mode`.
    struct PickerLaunch {
        FileDialogKind kind = FileDialogKind::Open;
        std::string parent_hwnd;        // decimal HWND value of the native dialog to rebind at the end
        int origin_x = 0, origin_y = 0, width = 0, height = 0; // native dialog rect (0 = unset)
        std::string initial_dir;        // best-effort
        std::string filter_text;        // raw text of the "Files of type" combo, e.g. "PNG (*.png)"
        std::string default_name;       // current content of the filename edit
        std::string title;              // native dialog title (window caption)
    };

    /// @summary Compose the command line used to launch the picker (unit-tested).
    static std::wstring build_picker_command_line(const PickerLaunch& launch, const std::wstring& self_exe_wide);

    /// @summary Fill `out` with the detection result for `hwnd`. Returns false when `hwnd` is not a
    ///          system file dialog (or cannot be inspected yet). Implemented under Windows only.
    static bool probe_dialog(void* hwnd, PickerLaunch& out, FileDialogScope scope);

private:
    FilePickerInterceptor() = default;
    ~FilePickerInterceptor();

#if defined(_WIN32)
    std::atomic<bool> running_{false};
    std::atomic<uint32_t> hook_thread_id_{0};
    std::atomic<int> scope_{0}; // FileDialogScope
    void* hook_handle_ = nullptr;   // HWINEVENTHOOK
    void* mutex_handle_ = nullptr;  // HANDLE
    std::thread hook_thread_;
    std::mutex start_mutex_;

    // Fail-safe: dialogs hidden by the interceptor whose picker process has not finished yet.
    // If the picker dies abnormally (crash / task kill), the hidden dialog is restored.
    std::mutex watch_mutex_;
    std::vector<std::pair<void*, void*>> hidden_watches_; // HWND, HANDLE(picker process)
    std::thread watch_thread_;
    std::atomic<bool> watch_finished_{true};
    void add_picker_watch(void* dialog_hwnd, void* process_handle);
    bool poll_hidden_watches();   // restore windows hidden by the interceptor whose picker exited abnormally
    void watch_thread_main();
    void restore_all_watched();   // restore everything (called from stop()); closes handles

    std::mutex handled_mutex_;
    std::vector<std::pair<uint64_t, uint64_t>> handled_hwnds_; // hwnd value, GetTickCount64()

    void hook_thread_main();
    static void CALLBACK winevent_proc(HWINEVENTHOOK hook_handle, DWORD event, HWND hwnd, LONG id_object, LONG id_child,
                                       DWORD event_thread, DWORD event_time);
    void on_dialog_shown(void* hwnd);
    bool already_handled(uint64_t hwnd_value);   // debounce with 10 s expiry, caller holds handled_mutex_
#endif
};

} // namespace expstrap::shell
