#pragma once
/// @file FilePickerWindow.hpp
/// @brief EXPERIMENTAL (§5): the expstrap-native Open/Save file picker shown when a system file dialog is
///        intercepted by `FilePickerInterceptor` (`--picker-mode`). A compact Win32 ListView-based picker:
///        quick places sidebar, path bar, details list (Name/Size/Type/Modified), filterable by the
///        intercepted dialog's "Files of type", multi-select in Open mode, Enter/Esc keyboard flow,
///        and a "New Folder" button. On confirm, the result is written back into the intercepted dialog's
///        filename edit and its default (Open/Save) button is pressed — the host app completes its native
///        call untouched. On cancel, `WM_CLOSE` is sent to the intercepted dialog.
///
///        Windows 10 & 11. Other platforms: `run_file_picker_window` is a stub returning 2.

#include "../Shell/FilePickerInterceptor.hpp"

#include <cstdint>
#include <string>

namespace expstrap::views {

struct FilePickerOptions {
    expstrap::shell::FileDialogKind kind = expstrap::shell::FileDialogKind::Open;
    uint64_t parent_hwnd = 0;        // HWND of the intercepted #32770 dialog (decimal)
    int origin_x = -1, origin_y = -1, width = 0, height = 0; // intercepted dialog rect (-1 = unset)
    std::string initial_dir;         // best-effort; empty = use profile/desktop fallback
    std::string filter_text;         // raw "Files of type" text, e.g. "PNG images (*.png)"
    /// EXPERIMENTAL (Method 2): the FULL filter list captured from the host dialog's SetFileTypes() call,
    /// serialized as `Name\x1FSpec\x1EName2\x1FSpec2` (UTF-8). Lets the picker offer every filter the
    /// app registered, not just the one that happens to be selected. Empty = fall back to filter_text only.
    std::string filter_list;
    int filter_index = -1;           // 0-based index of the spec the host dialog originally selected (-1 = unknown)
    std::string default_name;        // prefill for the filename edit (Save dialogs)
    std::string title;               // intercepted dialog caption (used for window title)
    /// EXPERIMENTAL (Method 2): when non-zero, this is the inherited write-end handle of a pipe created by the
    /// injecting `expstrap-fdt.dll`. On OK the picker writes "OK\n<current_dir>\n<path1>\n…\n" (UTF-8, paths
    /// separated by newlines, unsafe characters sanitized) and on cancel "CANCEL\n". Nothing is written back
    /// into any intercepted dialog in this mode.
    uint64_t pipe_handle = 0;
};

/// @summary Run the modal picker. Exit codes: 0 = window closed without a decision; 2 = non-Windows
///          platform (stub); 3 = window creation failed; 42 = result delivered to the intercepted dialog;
///          43 = cancel delivered (`WM_CLOSE`). The interceptor uses 42/43 to decide whether the hidden
///          native dialog must be restored. Selecting a path and pressing Open/Save writes back into the
///          intercepted dialog exactly as if the user had typed it.
int run_file_picker_window(const FilePickerOptions& opts);

} // namespace expstrap::views
