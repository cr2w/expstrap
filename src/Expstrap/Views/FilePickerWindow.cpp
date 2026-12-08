/// @file FilePickerWindow.cpp
/// @brief EXPERIMENTAL (§5): expstrap-native file picker — see FilePickerWindow.hpp.

#include "FilePickerWindow.hpp"

#if defined(_WIN32)

#include "../Shell/ShellEnumerator.hpp"
#include "../Shell/WinChildSearch.hpp"
#include "../Shell/WinUtils.hpp"
#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/UnicodeText.hpp"
#include "Expstrap/Core/ThemeSchema.hpp"
#include "Expstrap/Core/Json.hpp"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uiautomation.h>
#include <oleauto.h>   // SysAllocString / SysFreeString
#include <dwmapi.h>    // DWMWA_USE_IMMERSIVE_DARK_MODE
#include <uxtheme.h>   // DarkMode_Explorer control theme (best effort)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <numeric>
#include <sstream>
#include <unordered_map>
#include <utility>
#include <vector>

namespace expstrap::views {

namespace {

// ============================================================================
// Theming (v0.0.6): the picker is a separate process from the main window, so it
// re-derives the palette from the user's data/settings.json + active theme JSON
// (builtin palettes, expstrap/data/themes/*.json, or the Adaptive OKLCH engine).
// Anything unreadable falls back to the built-in Ember dark palette.
// ============================================================================

struct PickerPalette {
    core::RgbaColor background{28, 23, 20, 255};
    core::RgbaColor surface{36, 30, 27, 255};
    core::RgbaColor input_bg{22, 18, 16, 255};
    core::RgbaColor text{242, 235, 227, 255};
    core::RgbaColor text_secondary{184, 173, 162, 255};
    core::RgbaColor text_muted{128, 118, 108, 255};
    core::RgbaColor accent{217, 119, 6, 255};
    core::RgbaColor accent_hover{245, 158, 11, 255};
    core::RgbaColor border{56, 48, 43, 255};
    core::RgbaColor selection{217, 119, 6, 96};
    bool is_dark = true;
};

std::string picker_read_file(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

std::filesystem::path picker_data_dir() {
    std::error_code ec;
    const auto portable = win::executable_directory() / "expstrap" / "data";
    if (std::filesystem::exists(portable / "settings.json", ec)) return portable;
#if defined(_WIN32)
    if (const char* appdata = std::getenv("LOCALAPPDATA"); appdata && *appdata) {
        const auto d = std::filesystem::path(appdata) / "expstrap" / "data";
        if (std::filesystem::exists(d / "settings.json", ec)) return d;
    }
#else
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
        const auto d = std::filesystem::path(xdg) / "expstrap" / "data";
        if (std::filesystem::exists(d / "settings.json", ec)) return d;
    }
#endif
    return portable; // default location even if settings.json is missing (fresh portable install)
}

bool picker_system_prefers_light() noexcept {
#if defined(_WIN32)
    DWORD value = 0;
    DWORD size  = sizeof(value);
    const LSTATUS rc = RegGetValueW(HKEY_CURRENT_USER,
                                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                    L"AppsUseLightTheme",
                                    RRF_RT_REG_DWORD, nullptr, &value, &size);
    if (rc != ERROR_SUCCESS) return false;
    return value != 0;
#else
    return false;
#endif
}

PickerPalette pick_palette_from_theme(const core::ThemeDefinition& td) {
    PickerPalette p;
    p.background      = td.colors.background;
    p.surface         = td.colors.surface;
    p.input_bg        = td.colors.input_bg;
    p.text            = td.colors.text_primary;
    p.text_secondary  = td.colors.text_secondary;
    p.text_muted      = td.colors.text_muted;
    p.accent          = td.colors.accent;
    p.accent_hover    = td.colors.accent_hover;
    p.border          = td.colors.border;
    p.selection       = td.colors.selection_bg;
    p.selection.a     = 255;
    p.is_dark         = td.is_dark;
    return p;
}

PickerPalette load_picker_palette() {
    PickerPalette fallback;
    try {
        const auto data_dir = picker_data_dir();
        core::JsonValue root;
        if (!core::JsonValue::parse(picker_read_file(data_dir / "settings.json"), root) || !root.is_object()) {
            return fallback;
        }
        const std::string theme_id = root.get_string("themeId", "ember");
        if (theme_id == "adaptive") {
            std::string preset = root.get_string("adaptivePreset", "auto");
            if (preset == "auto") preset = picker_system_prefers_light() ? "light" : "dark";
            core::RgbaColor seed{217, 119, 6, 255};
            core::RgbaColor::parse_hex(root.get_string("adaptiveSeedHex", "#D97706"), seed);
            const auto td = core::ThemeDefinition::generate_adaptive_theme(seed, preset, "adaptive", "Adaptive");
            return pick_palette_from_theme(td);
        }
        core::ThemeDefinition td;
        bool have = core::ThemeDefinition::from_json_string(
                        picker_read_file(data_dir / "themes" / (theme_id + ".json")), td);
        if (!have) {
            for (const auto& t : core::ThemeDefinition::builtin_themes()) {
                if (t.id == theme_id) { td = t; have = true; break; }
            }
        }
        if (have) return pick_palette_from_theme(td);
    } catch (...) {
        // best effort — never let theming kill the picker
    }
    return fallback;
}

COLORREF to_color_ref(const core::RgbaColor& c) {
    return RGB(c.r, c.g, c.b);
}


constexpr wchar_t kClassName[] = L"expstrap-file-picker-wnd";

constexpr int kIdBackBtn    = 1002;
constexpr int kIdFwdBtn     = 1003;
constexpr int kIdUpBtn      = 1004;
constexpr int kIdNewFolder  = 1005;
constexpr int kIdPlaces     = 1006;
constexpr int kIdListView   = 1007;
constexpr int kIdNameEdit   = 1008;
constexpr int kIdFilterCombo = 1009;
constexpr int kIdPathCombo  = 1010;
constexpr int kIdOkBtn      = IDOK;
constexpr int kIdCancelBtn  = IDCANCEL;

struct PickerState {
    FilePickerOptions opts;
    std::wstring current_dir;                 // wide for Win32 APIs
    std::string  current_dir_utf8;
    std::vector<core::FileEntry> entries;     // enumeration order (raw, unfiltered); display order comes from sorted_order()
    std::vector<std::string> history;         // utf8 paths
    int history_index = -1;
    int sort_col = 0;                          // 0=name 1=size 2=type 3=modified
    bool sort_ascending = true;
    std::vector<std::pair<std::string, std::string>> places; // utf8 label, utf8 path
    std::vector<std::vector<std::string>> filter_choices;    // per filter-combo index
    int dpi_scale = 96;   // DPI of the picker window (set in WM_CREATE via GetDpiForWindow)

    HWND path_combo = nullptr;
    HWND back_btn = nullptr, fwd_btn = nullptr, up_btn = nullptr, new_folder_btn = nullptr;
    HWND places_list = nullptr, list_view = nullptr;
    HWND name_edit = nullptr, filter_combo = nullptr;
    PickerPalette pal;
    HBRUSH bg_brush = nullptr, input_brush = nullptr;
    HFONT ui_font = nullptr;

    HWND ok_btn = nullptr, cancel_btn = nullptr;
    HWND name_label = nullptr, filter_label = nullptr;
    HIMAGELIST image_list = nullptr;
    std::unordered_map<std::string, int> icon_index_by_ext;
    int placeholder_icon = -1;
    /// 42 = result delivered to a live intercepted dialog; 43 = cancel delivered to a live intercepted dialog.
    /// Any other code means "not delivered" and the interceptor restores the hidden native dialog.
    int exit_code = 0;
};

std::wstring expand_and_normalize(const std::wstring& input) {
    wchar_t buf[32768]{};
    const DWORD n = ExpandEnvironmentStringsW(input.c_str(), buf, static_cast<DWORD>(std::size(buf)));
    return (n > 0 && n <= std::size(buf)) ? std::wstring(buf, n - 1) : input;
}

bool is_absolute_path(const std::wstring& p) {
    if (p.size() >= 2 && p[1] == L':') return true;      // drive-absolute path
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\') return true; // UNC path
    if (!p.empty() && p[0] == L'/') return true;
    return false;
}

void set_control_font(HWND hwnd, HFONT font) {
    if (hwnd) SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

int icon_index_for(PickerState* state, const core::FileEntry& e) {
    const std::string key = e.is_directory ? "__dir__" : (e.extension.empty() ? "__file__" : e.extension);
    const auto it = state->icon_index_by_ext.find(key);
    if (it != state->icon_index_by_ext.end()) return it->second;

    SHFILEINFOW sfi{};
    const std::wstring probe = e.is_directory ? L"folder"
        : L"file" + win::utf8_to_wide(e.extension.empty() ? ".bin" : e.extension);
    const UINT flags = SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES;
    const DWORD attr = e.is_directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if (SHGetFileInfoW(probe.c_str(), attr, &sfi, sizeof(sfi), flags) != 0 && sfi.hIcon) {
        const int idx = ImageList_AddIcon(state->image_list, sfi.hIcon);
        DestroyIcon(sfi.hIcon);
        state->icon_index_by_ext[key] = idx;
        return idx;
    }
    return state->placeholder_icon;
}

void populate_places(PickerState* state) {
    state->places.clear();
    state->places.emplace_back("Home", shell::ShellEnumerator::user_profile_directory());
    for (const auto& q : shell::ShellEnumerator::list_quick_links()) {
        if (q.target_path.rfind("shell:", 0) == 0) continue; // skip synthetic shell targets (Recycle Bin etc.)
        state->places.emplace_back(q.label, q.target_path);
    }
    for (const auto& d : shell::ShellEnumerator::list_drives()) {
        state->places.emplace_back(d.label.empty() ? d.root_path : d.label, d.root_path);
    }
}

std::vector<std::string> active_filter(PickerState* state) {
    const int sel = static_cast<int>(SendMessageW(state->filter_combo, CB_GETCURSEL, 0, 0));
    if (sel >= 0 && sel < static_cast<int>(state->filter_choices.size())) return state->filter_choices[static_cast<size_t>(sel)];
    return {};
}

// Indices into `entries` in display order (folders first, then active sort). lParam in the ListView
// always stores the *entries* index, never the display row, so the mapping is sort-stable.
std::vector<size_t> sorted_order(const PickerState* state) {
    std::vector<size_t> order(state->entries.size());
    std::iota(order.begin(), order.end(), static_cast<size_t>(0));
    const bool asc = state->sort_ascending;
    const auto& v = state->entries;
    auto cmp = [&](size_t ai, size_t bi) {
        const auto& a = v[ai];
        const auto& b = v[bi];
        if (a.is_directory != b.is_directory) return a.is_directory > b.is_directory; // folders first
        int r = 0;
        switch (state->sort_col) {
            case 1: r = (a.size_bytes < b.size_bytes) ? -1 : (a.size_bytes > b.size_bytes ? 1 : 0); break;
            case 2: r = core::UnicodeText::natural_compare_ci(a.type_label, b.type_label); break;
            case 3: r = (a.modified_unix_sec < b.modified_unix_sec) ? -1 : (a.modified_unix_sec > b.modified_unix_sec ? 1 : 0); break;
            case 0:
            default: r = core::UnicodeText::natural_compare_ci(a.name, b.name); break;
        }
        if (r == 0) r = core::UnicodeText::natural_compare_ci(a.name, b.name);
        return asc ? (r < 0) : (r > 0);
    };
    std::stable_sort(order.begin(), order.end(), cmp);
    return order;
}

void refresh_listview(PickerState* state) {
    ListView_DeleteAllItems(state->list_view);
    const auto filter = active_filter(state);
    const auto order = sorted_order(state);
    int i = 0;
    for (const size_t entry_index : order) {
        const auto& e = state->entries[entry_index];
        if (!e.is_directory && !shell::matches_any_glob(e.name, filter)) continue;
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        item.iItem = i;
        item.iSubItem = 0;
        const std::wstring wdisp = win::utf8_to_wide(e.display_name(true));
        item.pszText = const_cast<wchar_t*>(wdisp.c_str());
        item.iImage = icon_index_for(state, e);
        item.lParam = static_cast<LPARAM>(entry_index);
        const int inserted = ListView_InsertItem(state->list_view, &item);
        if (inserted >= 0) {
            const std::wstring wsize = e.is_directory ? std::wstring(L"—") : win::utf8_to_wide(e.formatted_size());
            const std::wstring wtype = win::utf8_to_wide(e.type_label);
            const std::wstring wdate = win::utf8_to_wide(e.formatted_modified());
            ListView_SetItemText(state->list_view, inserted, 1, const_cast<wchar_t*>(wsize.c_str()));
            ListView_SetItemText(state->list_view, inserted, 2, const_cast<wchar_t*>(wtype.c_str()));
            ListView_SetItemText(state->list_view, inserted, 3, const_cast<wchar_t*>(wdate.c_str()));
        }
        ++i;
    }
}

void update_nav_buttons(PickerState* state) {
    EnableWindow(state->back_btn, state->history_index > 0);
    EnableWindow(state->fwd_btn, state->history_index >= 0 && state->history_index < static_cast<int>(state->history.size()) - 1);
}

void navigate_to(PickerState* state, const std::string& dir_utf8, bool push_history = true) {
    const std::wstring wdir = win::utf8_to_wide(dir_utf8);
    const std::wstring expanded = expand_and_normalize(wdir);
    const DWORD attrs = GetFileAttributesW(expanded.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        MessageBeep(MB_ICONWARNING); // typed path (or stale history entry) is not a directory: stay put
        return;
    }
    const std::string dir8 = win::wide_to_utf8(expanded);

    double elapsed = 0.0;
    auto entries = shell::ShellEnumerator::enumerate_directory(dir8, false, false, &elapsed);
    state->entries = std::move(entries);
    state->current_dir = expanded;
    state->current_dir_utf8 = dir8;

    if (push_history) {
        if (state->history_index + 1 < static_cast<int>(state->history.size())) {
            state->history.resize(static_cast<size_t>(state->history_index) + 1);
        }
        if (state->history.empty() || state->history.back() != dir8) {
            state->history.push_back(dir8);
            state->history_index = static_cast<int>(state->history.size()) - 1;
        }
    }
    SetWindowTextW(state->path_combo, expanded.c_str());
    update_nav_buttons(state);
    refresh_listview(state);
}

void go_back(PickerState* state) {
    if (state->history_index > 0) {
        --state->history_index;
        navigate_to(state, state->history[static_cast<size_t>(state->history_index)], false);
    }
}
void go_forward(PickerState* state) {
    if (state->history_index + 1 < static_cast<int>(state->history.size())) {
        ++state->history_index;
        navigate_to(state, state->history[static_cast<size_t>(state->history_index)], false);
    }
}
void go_up(PickerState* state) {
    const std::string parent = core::PathUtils::parent_path(state->current_dir_utf8);
    if (!parent.empty() && parent != state->current_dir_utf8) navigate_to(state, parent);
}

std::vector<std::string> selected_full_paths(PickerState* state) {
    std::vector<std::string> out;
    int item = -1;
    while ((item = ListView_GetNextItem(state->list_view, item, LVNI_SELECTED)) != -1) {
        LVITEMW lvi{};
        lvi.mask = LVIF_PARAM;
        lvi.iItem = item;
        if (ListView_GetItem(state->list_view, &lvi)) {
            const size_t idx = static_cast<size_t>(lvi.lParam);
            if (idx < state->entries.size()) out.push_back(state->entries[idx].full_path);
        }
    }
    return out;
}

std::string pipe_line_safe(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (const unsigned char ch : in) {
        if (ch == '\n' || ch == '\r') out += ' ';
        else out += static_cast<char>(ch);
    }
    return out;
}

void write_pipe_ok(PickerState* state, const std::vector<std::string>& utf8_paths) {
    const HANDLE hPipe = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(state->opts.pipe_handle));
    if (!hPipe || hPipe == INVALID_HANDLE_VALUE) return;
    std::string payload = "OK\n";
    payload += pipe_line_safe(state->current_dir_utf8);
    payload += '\n';
    for (const auto& p : utf8_paths) { payload += pipe_line_safe(p); payload += '\n'; }
    DWORD written = 0;
    WriteFile(hPipe, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
    CloseHandle(hPipe);
}

void write_pipe_cancel(PickerState* state) {
    const HANDLE hPipe = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(state->opts.pipe_handle));
    if (!hPipe || hPipe == INVALID_HANDLE_VALUE) return;
    const char payload[] = "CANCEL\n";
    DWORD written = 0;
    WriteFile(hPipe, payload, static_cast<DWORD>(sizeof(payload) - 1), &written, nullptr);
    CloseHandle(hPipe);
}

/// Modern (Vista+) common-item dialogs render the filename box as DirectUI controls — plain Win32
/// WM_SETTEXT never reaches them, which is why delivery "didn't work" for them. UI Automation's
/// ValuePattern reaches those controls from another process. Returns true when the value was set.
bool uia_set_dialog_text(HWND parent, const std::wstring& text) {
    IUIAutomation* uia = nullptr;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) {
        return false;
    }
    bool ok = false;
    IUIAutomationElement* root = nullptr;
    if (SUCCEEDED(uia->ElementFromHandle(parent, &root)) && root) {
        for (const CONTROLTYPEID ctype : {UIA_EditControlTypeId, UIA_ComboBoxControlTypeId}) {
            IUIAutomationCondition* cond = nullptr;
            VARIANT v{};
            v.vt = VT_I4;
            v.lVal = ctype;
            if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, v, &cond)) || !cond) {
                continue;
            }
            IUIAutomationElement* elem = nullptr;
            if (SUCCEEDED(root->FindFirst(TreeScope_Descendants, cond, &elem)) && elem) {
                IUIAutomationValuePattern* vp = nullptr;
                if (SUCCEEDED(elem->GetCurrentPattern(UIA_ValuePatternId, reinterpret_cast<IUnknown**>(&vp))) && vp) {
                    if (BSTR bstr = SysAllocString(text.c_str())) {
                        ok = SUCCEEDED(vp->SetValue(bstr));
                        SysFreeString(bstr);
                    }
                    vp->Release();
                }
                // Editable combo boxes on some Windows builds only expose ValuePattern on the child Edit.
                if (!ok && ctype == UIA_ComboBoxControlTypeId) {
                    IUIAutomationCondition* edit_cond = nullptr;
                    VARIANT ev{};
                    ev.vt = VT_I4;
                    ev.lVal = UIA_EditControlTypeId;
                    if (SUCCEEDED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, ev, &edit_cond)) && edit_cond) {
                        IUIAutomationElement* edit = nullptr;
                        if (SUCCEEDED(elem->FindFirst(TreeScope_Descendants, edit_cond, &edit)) && edit) {
                            IUIAutomationValuePattern* evp = nullptr;
                            if (SUCCEEDED(edit->GetCurrentPattern(UIA_ValuePatternId, reinterpret_cast<IUnknown**>(&evp))) && evp) {
                                if (BSTR bstr = SysAllocString(text.c_str())) {
                                    ok = SUCCEEDED(evp->SetValue(bstr));
                                    SysFreeString(bstr);
                                }
                                evp->Release();
                            }
                            edit->Release();
                        }
                        edit_cond->Release();
                    }
                }
                elem->Release();
            }
            cond->Release();
            if (ok) break;
        }
        root->Release();
    }
    uia->Release();
    return ok;
}

/// Modern dialogs render Open/Save/Cancel as DirectUI elements with no HWND at all, so WM_COMMAND and
/// WM_CLOSE do nothing on them. The reliable press is UIA InvokePattern on the Button element whose name
/// matches the action (falling back, for confirm, to the single non-Cancel button if there is exactly one).
/// Returns true when a button was invoked.
bool uia_invoke_button(HWND parent, bool cancel, bool is_save) {
    static const char* kCancelHints[] = {"cancel", "abbrechen", "annuler", "annul", "cancelar",
                                         "отмен", "відмін", "скасув"};
    static const char* kSaveHints[]   = {"save", "speichern", "guardar", "enregistr", "export",
                                         "сохран", "запис", "збереж"};
    static const char* kOpenHints[]   = {"open", "öffnen", "oeffn", "abrir", "upload", "import",
                                         "choose", "select", "browse", "відкри", "откры", "вибер", "выбер"};
    IUIAutomation* uia = nullptr;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) return false;
    bool done = false;
    IUIAutomationElement* root = nullptr;
    if (SUCCEEDED(uia->ElementFromHandle(parent, &root)) && root) {
        IUIAutomationCondition* cond = nullptr;
        VARIANT v{};
        v.vt = VT_I4;
        v.lVal = UIA_ButtonControlTypeId;
        if (SUCCEEDED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, v, &cond)) && cond) {
            IUIAutomationElementArray* arr = nullptr;
            if (SUCCEEDED(root->FindAll(TreeScope_Descendants, cond, &arr)) && arr) {
                int count = 0;
                arr->get_Length(&count);
                auto has = [](const std::string& f, const char* const* hints, size_t hints_n) {
                    for (size_t i = 0; i < hints_n; ++i) {
                        if (f.find(hints[i]) != std::string::npos) return true;
                    }
                    return false;
                };
                const char* const* pick = cancel ? kCancelHints : (is_save ? kSaveHints : kOpenHints);
                const size_t pick_n = cancel ? std::size(kCancelHints) : (is_save ? std::size(kSaveHints) : std::size(kOpenHints));
                int pick_idx = -1, non_cancel = 0, non_cancel_idx = -1;
                for (int i = 0; i < count; ++i) {
                    IUIAutomationElement* el = nullptr;
                    if (FAILED(arr->GetElement(i, &el)) || !el) continue;
                    BSTR bstr = nullptr;
                    el->get_CurrentName(&bstr);
                    const std::wstring name(bstr ? bstr : L"", bstr ? SysStringLen(bstr) : 0);
                    if (bstr) SysFreeString(bstr);
                    const std::string f = core::UnicodeText::fold_case(win::wide_to_utf8(name));
                    const bool is_cancel_like = has(f, kCancelHints, std::size(kCancelHints));
                    if (!is_cancel_like) { ++non_cancel; non_cancel_idx = i; }
                    if (pick_idx < 0 && has(f, pick, pick_n)) pick_idx = i;
                    el->Release();
                }
                int target_idx = pick_idx;
                if (target_idx < 0 && !cancel && non_cancel == 1) target_idx = non_cancel_idx;
                if (target_idx >= 0) {
                    IUIAutomationElement* el = nullptr;
                    if (SUCCEEDED(arr->GetElement(target_idx, &el)) && el) {
                        IUIAutomationInvokePattern* inv = nullptr;
                        if (SUCCEEDED(el->GetCurrentPattern(UIA_InvokePatternId, reinterpret_cast<IUnknown**>(&inv))) && inv) {
                            done = SUCCEEDED(inv->Invoke());
                            inv->Release();
                        }
                        el->Release();
                    }
                }
                arr->Release();
            }
            cond->Release();
        }
        root->Release();
    }
    uia->Release();
    return done;
}

void deliver_to_parent_and_close(HWND hwnd, PickerState* state, const std::vector<std::string>& utf8_paths) {
    if (state->opts.pipe_handle != 0) {
        write_pipe_ok(state, utf8_paths);
        state->exit_code = 42;
        DestroyWindow(hwnd);
        return;
    }
    const HWND parent = reinterpret_cast<HWND>(state->opts.parent_hwnd);
    if (parent && IsWindow(parent)) {
        state->exit_code = 42;
        std::wstring text;
        if (utf8_paths.size() == 1) {
            text = win::utf8_to_wide(utf8_paths.front());
        } else {
            for (const auto& p : utf8_paths) {
                if (!text.empty()) text += L" ";
                text += L"\"" + win::utf8_to_wide(p) + L"\"";
            }
        }
        bool text_set = false;
        // 1) Legacy dialogs: classic Win32 child controls — WM_SETTEXT works there.
        if (const HWND combo = win::find_descendant(parent, L"ComboBoxEx32")) {
            if (const HWND edit = win::find_descendant(combo, L"Edit")) {
                SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
                text_set = true;
            }
        } else if (const HWND edit = win::find_descendant(parent, L"Edit")) {
            SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text.c_str()));
            text_set = true;
        }
        const bool used_uia = !text_set && uia_set_dialog_text(parent, text);
        if (!text_set) text_set = used_uia;
        const bool is_save = state->opts.kind == expstrap::shell::FileDialogKind::Save;
        if (text_set) {
            bool pressed = false;
            if (used_uia) {
                // Modern DirectUI dialogs ignore WM_COMMAND — press OK via UIA InvokePattern.
                pressed = uia_invoke_button(parent, /*cancel=*/false, is_save);
            } else {
                const HWND ok_btn = win::find_descendant_by_id(parent, IDOK);
                SendMessageW(parent, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), reinterpret_cast<LPARAM>(ok_btn));
                pressed = true; // classic dialog proc always handles WM_COMMAND
            }
            if (!pressed) {
                // OK button unreachable (hostile chrome): unhide the native dialog instead of
                // confirming nothing. Exit 44 = not delivered; the interceptor watchdog restores too.
                ShowWindow(parent, SW_SHOW);
                SetForegroundWindow(parent);
                state->exit_code = 44;
                DestroyWindow(hwnd);
                return;
            }
        } else {
            // Delivery impossible (hostile/unknown dialog chrome): bring the native dialog back
            // instead of confirming an empty filename. Exit code 44 = "not delivered"; the
            // interceptor's watcher will unhide + foreground it as well.
            ShowWindow(parent, SW_SHOW);
            SetForegroundWindow(parent);
            state->exit_code = 44;
        }
    }
    DestroyWindow(hwnd);
}

void cancel_and_close(HWND hwnd, PickerState* state) {
    if (state->opts.pipe_handle != 0) {
        write_pipe_cancel(state);
        state->exit_code = 43;
        DestroyWindow(hwnd);
        return;
    }
    const HWND parent = reinterpret_cast<HWND>(state->opts.parent_hwnd);
    if (parent && IsWindow(parent)) {
        const bool classic = win::find_descendant_by_id(parent, IDCANCEL) != nullptr ||
                             win::find_descendant(parent, L"ComboBoxEx32") != nullptr;
        bool delivered = false;
        if (classic) {
            const HWND cancel_btn = win::find_descendant_by_id(parent, IDCANCEL);
            SendMessageW(parent, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), reinterpret_cast<LPARAM>(cancel_btn));
            delivered = true; // classic dialog proc always handles WM_COMMAND
        } else {
            // Modern DirectUI dialogs ignore WM_CLOSE/WM_COMMAND — press Cancel via UIA InvokePattern.
            const bool is_save = state->opts.kind == expstrap::shell::FileDialogKind::Save;
            delivered = uia_invoke_button(parent, /*cancel=*/true, is_save);
        }
        if (delivered) {
            state->exit_code = 43;
        } else {
            // Refuse to strand a hidden dialog on a host that never cancelled: unhide it and
            // report 44 (not delivered) so the interceptor watchdog leaves it visible.
            ShowWindow(parent, SW_SHOW);
            SetForegroundWindow(parent);
            state->exit_code = 44;
        }
    }
    DestroyWindow(hwnd);
}

void apply_filter_and_reload(PickerState* state) {
    // refresh_listview re-reads the active filter combo selection
    refresh_listview(state);
}

// Subclass procedure for the ListView (it owns its keystrokes): Backspace and Alt+arrow navigation.
// Enter / Escape / Tab are handled earlier at the message-loop level (see IsDialogMessageW below).
// Classic SetWindowLongPtrW subclassing (not SetWindowSubclass) because the app links the default
// v5.82 comctl32 — Windows only exposes SetWindowSubclass from comctl32 v6.
WNDPROC g_listview_orig_proc = nullptr;

LRESULT CALLBACK listview_subclass(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN) {
        if (auto* st = reinterpret_cast<PickerState*>(GetWindowLongPtrW(GetParent(h), GWLP_USERDATA))) {
            const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
            if (wp == VK_BACK)                  { go_up(st);      return 0; }
            if (wp == VK_UP    && alt)          { go_up(st);      return 0; }
            if (wp == VK_LEFT  && alt)          { go_back(st);    return 0; }
            if (wp == VK_RIGHT && alt)          { go_forward(st); return 0; }
        }
    } else if (msg == WM_NCDESTROY) {
        // Restore the original window proc before the control is destroyed.
        SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_listview_orig_proc));
    }
    return CallWindowProcW(g_listview_orig_proc, h, msg, wp, lp);
}

void confirm_ok(HWND hwnd, PickerState* state) {
    wchar_t name_buf[2048]{};
    GetWindowTextW(state->name_edit, name_buf, static_cast<int>(std::size(name_buf)));
    std::wstring name = expand_and_normalize(name_buf);
    while (!name.empty() && (name.front() == L' ' || name.front() == L'\t')) name.erase(name.begin());

    const auto selected = selected_full_paths(state);

    if (name.empty() && !selected.empty()) {
        name = win::utf8_to_wide(core::PathUtils::file_name(selected.front()));
    }
    if (name.empty()) { MessageBeep(MB_ICONWARNING); return; }

    std::wstring full;
    if (is_absolute_path(name)) {
        full = name;
    } else {
        full = state->current_dir;
        if (!full.empty() && full.back() != L'\\') full += L"\\";
        full += name;
    }

    const DWORD attrs = GetFileAttributesW(full.c_str());
    const bool exists = attrs != INVALID_FILE_ATTRIBUTES;
    const bool is_dir = exists && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;

    if (state->opts.kind == expstrap::shell::FileDialogKind::Open) {
        if (is_dir) {
            navigate_to(state, win::wide_to_utf8(full));
            SetWindowTextW(state->name_edit, L"");
            return;
        }
        if (!exists) { MessageBeep(MB_ICONWARNING); return; }
        if (!selected.empty() && selected.size() > 1) {
            // Multi-select Open: deliver the full selected file list (quoted by the caller).
            std::vector<std::string> paths;
            for (const auto& p : selected) {
                const DWORD a = GetFileAttributesW(win::utf8_to_wide(p).c_str());
                if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0) paths.push_back(p);
            }
            if (!paths.empty()) { deliver_to_parent_and_close(hwnd, state, paths); return; }
        }
        deliver_to_parent_and_close(hwnd, state, {win::wide_to_utf8(full)});
        return;
    }

    // Save mode
    if (is_dir) { MessageBeep(MB_ICONWARNING); return; }
    if (exists) {
        const std::wstring msg = L"A file named \"" + name + L"\" already exists.\n\nOverwrite it?";
        const int choice = MessageBoxW(hwnd, msg.c_str(), L"expstrap Picker — Overwrite?",
                                       MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (choice != IDYES) return;
    }
    deliver_to_parent_and_close(hwnd, state, {win::wide_to_utf8(full)});
}

void lvn_dblclk(HWND hwnd, PickerState* state) {
    int item = ListView_GetNextItem(state->list_view, -1, LVNI_SELECTED);
    if (item == -1) return;
    LVITEMW lvi{};
    lvi.mask = LVIF_PARAM;
    lvi.iItem = item;
    if (!ListView_GetItem(state->list_view, &lvi)) return;
    const size_t idx = static_cast<size_t>(lvi.lParam);
    if (idx >= state->entries.size()) return;
    const auto& e = state->entries[idx];
    if (e.is_directory) {
        navigate_to(state, e.full_path);
        return;
    }
    SetWindowTextW(state->name_edit, win::utf8_to_wide(e.name).c_str());
    confirm_ok(hwnd, state);
}

void layout_children(HWND hwnd, PickerState* state) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int cw = rc.right, ch = rc.bottom;
    const double sf = state->dpi_scale / 96.0;
    const auto px = [&](double v) { return static_cast<int>(v * sf + 0.5); };

    const int top_y = px(8), row_h = px(24);
    const int side_w = px(168), side_top = top_y + row_h + px(8);
    const int side_h = std::max(px(40), ch - side_top - px(96));
    const int lv_x = side_w + px(16), lv_w = std::max(px(80), cw - lv_x - px(8));

    MoveWindow(state->back_btn,      px(8), top_y, px(28), row_h, TRUE);
    MoveWindow(state->fwd_btn,      px(40), top_y, px(28), row_h, TRUE);
    MoveWindow(state->up_btn,       px(72), top_y, px(28), row_h, TRUE);
    MoveWindow(state->path_combo,  px(104), top_y, std::max(px(60), cw - px(104) - px(118)), row_h, TRUE);
    MoveWindow(state->new_folder_btn, cw - px(102), top_y, px(94), row_h, TRUE);

    MoveWindow(state->places_list, px(8), side_top, side_w, side_h, TRUE);
    MoveWindow(state->list_view,   lv_x, side_top, lv_w, side_h, TRUE);

    const int name_lbl_y = ch - px(78), edit_y = ch - px(76);
    const int filt_lbl_y = ch - px(44), filt_y  = ch - px(46);
    MoveWindow(state->name_label,   px(8), name_lbl_y, px(92), px(16), TRUE);
    MoveWindow(state->name_edit,  px(104), edit_y, std::max(px(60), cw - px(104) - px(216)), row_h, TRUE);
    MoveWindow(state->ok_btn,     cw - px(200), edit_y, px(88), row_h, TRUE);
    MoveWindow(state->cancel_btn, cw - px(104), edit_y, px(96), row_h, TRUE);

    MoveWindow(state->filter_label, px(8), filt_lbl_y, px(92), px(16), TRUE);
    MoveWindow(state->filter_combo, px(104), filt_y, std::max(px(60), cw - px(104) - px(216)), row_h, TRUE);
}

void apply_dark_control_theme(HWND ctrl) {
    if (ctrl) SetWindowTheme(ctrl, L"DarkMode_Explorer", nullptr);
}

HWND make_ctl(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int id, int x, int y, int cx, int cy, HFONT font) {
    HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, cx, cy, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    apply_dark_control_theme(h);
    set_control_font(h, font);
    return h;
}

void create_children(HWND hwnd, PickerState* state) {
    // App font: theme family when the OS has it, otherwise Segoe UI.
    HFONT font = state->ui_font;

    const wchar_t* fam = L"Segoe UI";
    // (Theme family choice is honored by the main window; the picker sticks to the system UI face.)
    font = CreateFontW(-MulDiv(9, state->dpi_scale, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, fam);
    if (font) state->ui_font = font;
    else font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

    state->back_btn = make_ctl(hwnd, L"BUTTON", L"‹", BS_PUSHBUTTON, kIdBackBtn, 0, 0, 28, 24, font);
    state->fwd_btn  = make_ctl(hwnd, L"BUTTON", L"›", BS_PUSHBUTTON, kIdFwdBtn, 0, 0, 28, 24, font);
    state->up_btn   = make_ctl(hwnd, L"BUTTON", L"↑", BS_PUSHBUTTON, kIdUpBtn, 0, 0, 28, 24, font);

    state->path_combo = make_ctl(hwnd, L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, kIdPathCombo, 0, 0, 200, 400, font);

    state->new_folder_btn = make_ctl(hwnd, L"BUTTON", L"New Folder", BS_PUSHBUTTON, kIdNewFolder, 0, 0, 94, 24, font);

    state->places_list = make_ctl(hwnd, L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | WS_BORDER | WS_TABSTOP, kIdPlaces, 0, 0, 160, 300, font);

    state->list_view = make_ctl(hwnd, WC_LISTVIEWW, L"",
                                LVS_REPORT | LVS_SHOWSELALWAYS | WS_BORDER | WS_CHILD | WS_TABSTOP,
                                kIdListView, 0, 0, 300, 300, font);
    ListView_SetExtendedListViewStyle(state->list_view, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);

    // Columns
    LVCOLUMNW col{};
    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    const std::wstring cols[4] = {L"Name", L"Size", L"Type", L"Date modified"};
    const int widths[4] = {340, 110, 170, 170};
    for (int c = 0; c < 4; ++c) {
        col.cx = widths[c];
        col.pszText = const_cast<wchar_t*>(cols[c].c_str());
        ListView_InsertColumn(state->list_view, c, &col);
    }

    // Small 16 px icon image list (system small icons)
    state->image_list = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 8, 8);
    ListView_SetImageList(state->list_view, state->image_list, LVSIL_SMALL);
    ListView_SetBkColor(state->list_view, to_color_ref(state->pal.input_bg));
    ListView_SetTextBkColor(state->list_view, to_color_ref(state->pal.input_bg));
    ListView_SetTextColor(state->list_view, to_color_ref(state->pal.text));
    if (HWND header = ListView_GetHeader(state->list_view)) apply_dark_control_theme(header);
    // Placeholder icon: blank document
    {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(L"file.bin", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                           SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES) != 0 && sfi.hIcon) {
            state->placeholder_icon = ImageList_AddIcon(state->image_list, sfi.hIcon);
            DestroyIcon(sfi.hIcon);
        }
    }

    state->name_label = make_ctl(hwnd, L"STATIC", L"File name:", 0, 0, 0, 0, 92, 16, font);
    state->name_edit  = make_ctl(hwnd, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdNameEdit, 0, 0, 300, 24, font);

    state->ok_btn     = make_ctl(hwnd, L"BUTTON",
                                 state->opts.kind == expstrap::shell::FileDialogKind::Save ? L"Save" : L"Open",
                                 BS_DEFPUSHBUTTON, kIdOkBtn, 0, 0, 88, 24, font);
    state->cancel_btn = make_ctl(hwnd, L"BUTTON", L"Cancel", BS_PUSHBUTTON, kIdCancelBtn, 0, 0, 96, 24, font);

    state->filter_label = make_ctl(hwnd, L"STATIC", L"Files of type:", 0, 0, 0, 0, 92, 16, font);
    state->filter_combo = make_ctl(hwnd, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, kIdFilterCombo, 0, 0, 300, 300, font);

    // Populate filter choices. Preference order:
    //   1. the FULL filter list captured from the host app's SetFileTypes() (Method 2 pipe) — every
    //      entry the app passed, not just the selected one;
    //   2. the single detected "Files of type" line (Method 1 HWND interception);
    //   3. All files (*.*).
    state->filter_choices.clear();
    std::vector<std::wstring> filter_labels;
    bool entries_from_list = false;
    if (!state->opts.filter_list.empty()) {
        const std::string& ser = state->opts.filter_list;
        size_t pos = 0;
        while (pos < ser.size() && state->filter_choices.size() < 16) {
            const size_t rec = ser.find('\x1E', pos);
            const std::string item = ser.substr(pos, rec == std::string::npos ? std::string::npos : rec - pos);
            if (!item.empty()) {
                const size_t sep = item.find('\x1F');
                std::string name = sep == std::string::npos ? item : item.substr(0, sep);
                std::string spec = sep == std::string::npos ? std::string("*.*") : item.substr(sep + 1);
                const std::string label = name.empty() ? (spec.empty() ? std::string("*.*") : spec)
                                                       : name + " (" + spec + ")";
                state->filter_choices.push_back(shell::parse_filter_extensions(spec));
                filter_labels.push_back(win::utf8_to_wide(label));
                entries_from_list = true;
            }
            if (rec == std::string::npos) break;
            pos = rec + 1;
        }
    }
    if (!entries_from_list) {
        const std::string detected = state->opts.filter_text;
        if (detected.find('*') != std::string::npos) {
            state->filter_choices.push_back(shell::parse_filter_extensions(detected));
            filter_labels.push_back(win::utf8_to_wide(detected));
        }
    }
    state->filter_choices.push_back({});
    filter_labels.push_back(L"All files (*.*)");
    for (const auto& fl : filter_labels) {
        SendMessageW(state->filter_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(fl.c_str()));
    }
    int preselect = 0;
    if (entries_from_list && state->opts.filter_index >= 0
        && state->opts.filter_index < static_cast<int>(state->filter_choices.size())) {
        preselect = state->opts.filter_index;
    }
    SendMessageW(state->filter_combo, CB_SETCURSEL, static_cast<WPARAM>(preselect), 0);

    for (size_t i = 0; i < state->places.size(); ++i) {
        const std::wstring w = win::utf8_to_wide(state->places[i].first);
        SendMessageW(state->places_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(w.c_str()));
    }

    if (!state->opts.default_name.empty()) {
        SetWindowTextW(state->name_edit, win::utf8_to_wide(state->opts.default_name).c_str());
    }

    g_listview_orig_proc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(state->list_view, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&listview_subclass)));
}

void new_folder_clicked(HWND hwnd, PickerState* state) {
    const std::wstring base = state->current_dir;
    for (int n = 1; n < 1000; ++n) {
        const std::wstring candidate = base + (base.back() == L'\\' ? L"" : L"\\") +
                                       (n == 1 ? L"New Folder" : L"New Folder (" + std::to_wstring(n) + L")");
        if (CreateDirectoryW(candidate.c_str(), nullptr)) {
            navigate_to(state, win::wide_to_utf8(state->current_dir));
            return;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    MessageBeep(MB_ICONWARNING);
}

LRESULT CALLBACK picker_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<PickerState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            state = static_cast<PickerState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            state->dpi_scale = GetDpiForWindow(hwnd);
            if (state->dpi_scale <= 0) state->dpi_scale = 96;
            create_children(hwnd, state);
            return 0;
        }
        case WM_SIZE: layout_children(hwnd, state); return 0;
        case WM_ERASEBKGND: {
            if (!state) return 0;
            HDC dc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(dc, &rc, state->bg_brush ? state->bg_brush : static_cast<HBRUSH>(GetStockObject(DKGRAY_BRUSH)));
            return 1;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORSCROLLBAR:
        case WM_CTLCOLORDLG: {
            if (!state) return DefWindowProcW(hwnd, msg, wp, lp);
            HDC dc = reinterpret_cast<HDC>(wp);
            const bool inputish = (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX);
            SetTextColor(dc, to_color_ref(state->pal.text));
            SetBkMode(dc, inputish ? OPAQUE : TRANSPARENT);
            SetBkColor(dc, to_color_ref(inputish ? state->pal.input_bg : state->pal.background));
            return reinterpret_cast<LRESULT>(inputish ? state->input_brush : state->bg_brush);
        }
        case WM_COMMAND: {
            const int id = LOWORD(wp);
            if (id == kIdOkBtn) { confirm_ok(hwnd, state); return 0; }
            if (id == kIdCancelBtn) { cancel_and_close(hwnd, state); return 0; }
            if (id == kIdBackBtn) { go_back(state); return 0; }
            if (id == kIdFwdBtn) { go_forward(state); return 0; }
            if (id == kIdUpBtn) { go_up(state); return 0; }
            if (id == kIdNewFolder) { new_folder_clicked(hwnd, state); return 0; }
            if (id == kIdFilterCombo && HIWORD(wp) == CBN_SELCHANGE) { apply_filter_and_reload(state); return 0; }
            if (id == kIdPathCombo && HIWORD(wp) == CBN_EDITUPDATE) return 0;
            if (id == kIdPlaces && HIWORD(wp) == LBN_SELCHANGE) {
                const int sel = static_cast<int>(SendMessageW(state->places_list, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < static_cast<int>(state->places.size())) {
                    navigate_to(state, state->places[static_cast<size_t>(sel)].second);
                }
                return 0;
            }
            return 0;
        }
        case WM_NOTIFY: {
            auto* nm = reinterpret_cast<NMHDR*>(lp);
            if (nm->code == LVN_COLUMNCLICK) {
                auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lp);
                if (state->sort_col == nmlv->iSubItem) state->sort_ascending = !state->sort_ascending;
                else { state->sort_col = nmlv->iSubItem; state->sort_ascending = true; }
                refresh_listview(state);
                return 0;
            }
            if (nm->code == NM_DBLCLK && static_cast<int>(nm->idFrom) == kIdListView) { lvn_dblclk(hwnd, state); return 0; }
            return 0;
        }
        case WM_CLOSE: {
            // X button / host-driven close: treat as picker cancel and unblock the native dialog.
            cancel_and_close(hwnd, state);
            return 0;
        }
        case WM_DESTROY: {
            if (state) {
                if (state->image_list) {
                    ImageList_Destroy(state->image_list);
                    state->image_list = nullptr;
                }
                if (state->bg_brush) { DeleteObject(state->bg_brush); state->bg_brush = nullptr; }
                if (state->input_brush) { DeleteObject(state->input_brush); state->input_brush = nullptr; }
                if (state->ui_font) { DeleteObject(state->ui_font); state->ui_font = nullptr; }
            }
            PostQuitMessage(0);
            return 0;
        }
        default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int run_file_picker_window(const FilePickerOptions& opts) {
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool com_ok = SUCCEEDED(com_hr) || com_hr == RPC_E_CHANGED_MODE;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    PickerState state{};
    state.opts = opts;
    populate_places(&state);

    // Initial folder: requested dir (if valid) else Desktop else profile
    std::string start = opts.initial_dir;
    if (start.empty()) {
        PWSTR desktop = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop)) && desktop) {
            start = win::wide_to_utf8(desktop);
            CoTaskMemFree(desktop);
        } else {
            start = shell::ShellEnumerator::user_profile_directory();
        }
    }
    state.current_dir_utf8 = start;
    state.current_dir = win::utf8_to_wide(start);

    state.pal = load_picker_palette();
    state.bg_brush = CreateSolidBrush(to_color_ref(state.pal.background));
    state.input_brush = CreateSolidBrush(to_color_ref(state.pal.input_bg));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &picker_wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(wc.hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    int origin_x = 120, origin_y = 80, width = 980, height = 600;
    if (opts.width > 0 && opts.height > 0) {
        width = std::clamp(opts.width, 560, 1800);
        height = std::clamp(opts.height, 360, 1200);
        if (opts.origin_x >= 0 && opts.origin_y >= 0) {
            origin_x = opts.origin_x + 24;
            origin_y = opts.origin_y + 24;
        }
    }

    const std::wstring wtitle = !opts.title.empty()
        ? win::utf8_to_wide(opts.title) + L" — expstrap Picker"
        : (opts.kind == expstrap::shell::FileDialogKind::Save ? L"Save As — expstrap Picker" : L"Open — expstrap Picker");

    const HWND owner = (opts.pipe_handle != 0 && opts.parent_hwnd != 0)
        ? reinterpret_cast<HWND>(static_cast<uintptr_t>(opts.parent_hwnd)) : nullptr;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, kClassName, wtitle.c_str(),
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                origin_x, origin_y, width, height,
                                owner, nullptr, GetModuleHandleW(nullptr), &state);
    if (!hwnd) {
        if (state.bg_brush) DeleteObject(state.bg_brush);
        if (state.input_brush) DeleteObject(state.input_brush);
        if (com_ok && com_hr != RPC_E_CHANGED_MODE) CoUninitialize();
        return 3;
    }
    {
        const BOOL use_dark = state.pal.is_dark ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &use_dark, sizeof(use_dark));
        DwmSetWindowAttribute(hwnd, 19 /* DWMWA_USE_IMMERSIVE_DARK_MODE (20H1 and earlier) */, &use_dark, sizeof(use_dark));
    }

    // Places list was populated by create_children(); now load the initial directory.
    navigate_to(&state, start, true);

    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    SetFocus(state.name_edit);
    if (!opts.default_name.empty()) {
        SendMessageW(state.name_edit, EM_SETSEL, 0, -1); // select all (wide-length agnostic)
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsWindow(hwnd)) break;
        // Enter in the path combo navigates (instead of the default button);
        // Enter in the filter combo applies the filter (instead of the default button).
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            const HWND focus = GetFocus();
            if (focus == state.path_combo) {
                wchar_t buf[32768]{};
                GetWindowTextW(state.path_combo, buf, static_cast<int>(std::size(buf)));
                navigate_to(&state, win::wide_to_utf8(expand_and_normalize(buf)));
                continue;
            }
            if (focus == state.filter_combo) {
                apply_filter_and_reload(&state);
                SetFocus(state.list_view);
                continue;
            }
        }
        // Everything else: VK_RETURN -> default button (BS_DEFPUSHBUTTON == Open/Save), VK_ESCAPE -> IDCANCEL, Tab cycles controls.
        if (IsDialogMessageW(hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (state.image_list) {
        ImageList_Destroy(state.image_list);
        state.image_list = nullptr;
    }
    if (com_ok && com_hr != RPC_E_CHANGED_MODE) CoUninitialize();
    // 0 = window just closed without a decision (should not happen); 42/43 = outcome delivered to parent.
    return state.exit_code;
}

} // namespace expstrap::views

#else // !defined(_WIN32)

namespace expstrap::views {

int run_file_picker_window(const FilePickerOptions&) {
    return 2; // Windows-only experimental feature
}

} // namespace expstrap::views

#endif // defined(_WIN32)
