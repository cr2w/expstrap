#include "ExplorerState.hpp"
#include "../Shell/UpdateChecker.hpp"
#include "../Shell/WinUtils.hpp"
#include "../Shell/FilePickerInterceptor.hpp"
#include "../Shell/FileDialogInjection.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <system_error>
#include <cstdio>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(_WIN32)
  #include <windows.h>
  #include <psapi.h>
  #include <shellapi.h>
#endif

namespace expstrap::vm {

MainViewModel::MainViewModel(services::PortableEnvironment& env, void* hwnd)
    : env_(env),
      hwnd_(hwnd),
      shell_ops_(hwnd),
      coordinator_(shell_ops_),
      thumbnails_(env.cache_dir()),
      plugin_host_(env) {
    thumbnails_.set_icons_override_dir(env.icons_dir());
    thumbnails_.set_out_of_proc_enabled(env.settings().run_shell_extensions_out_of_proc);
    // §3.2: expstrap's own themed progress/error dialogs unless the user opted into native Windows UI.
    shell_ops_.set_use_windows_dialogs(env.settings().use_windows_file_dialogs);
    shell_ops_.set_ops_logger(&env.ops_logger());
    // §1.2: coalesced thumbnail-ready repaint so the UI thread never blocks on decode.
    thumbnails_.set_ready_callback([this]() {
        if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
    });
    plugin_host_.set_callbacks(
        [this](std::string_view path) { navigate_to(path, true); },
        [this](std::string_view txt) { shell::Win32ShellFileOperation::clipboard_set_text(hwnd_, txt); }
    );
    // §2.1: pre-warm HKCR static verbs so the first right-click paints in < 5 ms.
    // §perf: gated by the `perf.startup_prewarm` setting — users who disable it pay for verbs on first right-click.
    if (env.settings().startup_prewarm) {
        menu_extractor_.prewarm_common_verbs_async();
    }
}

MainViewModel::~MainViewModel() {
    shutting_down_.store(true);
    folder_size_gen_.fetch_add(1);
    cancel_search();
    watcher_.stop();
}

void MainViewModel::set_window_handle(void* hwnd, std::function<void()> request_repaint) {
    hwnd_ = hwnd;
    shell_ops_.set_owner_hwnd(hwnd);
    repaint_cb_ = std::move(request_repaint);
}

void MainViewModel::initialize_startup(std::string_view cli_folder) {
    drives_      = shell::ShellEnumerator::list_drives();
    quick_links_ = shell::ShellEnumerator::list_quick_links();
    plugin_host_.load_all();

    dual_pane_ = env_.settings().dual_pane;
    secondary_pane_.current_path = "shell:Home";
    secondary_pane_.title        = "Home";

    // §4.1/§4.2 startup behavior: "open-home" | "restore-tabs" | "default-folder".
    const std::string& startup = env_.settings().startup_behavior;
    if (!cli_folder.empty()) {
        new_tab(cli_folder);
    } else if (startup == "restore-tabs" || env_.settings().restore_last_session) {
        const auto sess = env_.load_session();
        if (!sess.rich_tabs.empty()) {
            for (const auto& spec : sess.rich_tabs) {
                new_tab(spec.path);
                TabState& t = tabs_.back();
                t.custom_title    = spec.custom_title;
                t.group_name      = spec.group_name;
                t.group_color_hex = spec.group_color_hex;
                t.pinned          = spec.pinned;
                t.view_mode       = spec.view_mode;
                t.active_filter   = spec.active_filter.empty() ? "all" : spec.active_filter;
                reapply_filter_and_sort(t);
            }
            active_tab_ = std::min(sess.active_tab, tabs_.size() - 1);
            dual_pane_  = sess.dual_pane;
            if (!sess.secondary_pane_path.empty()) {
                secondary_pane_.current_path = sess.secondary_pane_path;
                load_pane_directory(secondary_pane_);
            }
        } else if (!sess.tab_paths.empty()) {
            for (const auto& tp : sess.tab_paths) {
                new_tab(tp);
            }
            active_tab_ = std::min(sess.active_tab, tabs_.size() - 1);
            dual_pane_  = sess.dual_pane;
            if (!sess.secondary_pane_path.empty()) {
                secondary_pane_.current_path = sess.secondary_pane_path;
                load_pane_directory(secondary_pane_);
            }
        }
    } else if (startup == "default-folder" && !env_.settings().default_start_folder.empty()) {
        new_tab(env_.settings().default_start_folder);
    } else {
        // "open-home" (and any unknown value): always land on the Home page, never on the
        // custom startup folder — that was the bug where Home couldn't be configured.
        new_tab("shell:Home");
    }

    if (tabs_.empty()) {
        new_tab("shell:Home");
    }

    // Merge any plugin-contributed custom columns into tabs
    const auto pcols = plugin_host_.query_custom_columns();
    if (!pcols.empty()) {
        for (auto& tab : tabs_) {
            for (const auto& pc : pcols) tab.columns.push_back(pc);
        }
        for (const auto& pc : pcols) secondary_pane_.columns.push_back(pc);
    }

    // §3.1: local search index is deliberately NOT built at startup anymore — indexing the whole
    // profile made the app "weigh a lot" for minutes after launch. Searches stay fully functional:
    // Tier 2 (Windows SystemIndex) or Tier 3 (build-on-demand for the searched folder) handle it,
    // and with no local index the LiveWalk tier is used. The persisted index is not loaded either;
    // it could be stale (nothing rewrites it anymore) and would surface deleted files.

    rebuild_sidebar();

    // §5: hooks are runtime-only, so persisted EXPERIMENTAL picker settings must be re-applied at launch.
    sync_file_picker_interceptor();
    sync_file_dialog_injection();

    // First-run non-modal setup overlay on the Home page
    if (!env_.settings().first_run_completed) {
        overlay_ = ActiveOverlay::FirstRunSetup;
    }

    // §3: one-time update check on open (Settings → About shows GitHub version + in-app updater).
    if (env_.settings().auto_check_updates) {
        start_update_check(false);
    }
}

TabState& MainViewModel::active_tab() {
    if (tabs_.empty()) tabs_.emplace_back();
    if (active_tab_ >= tabs_.size()) active_tab_ = tabs_.size() - 1;
    return tabs_[active_tab_];
}

const TabState& MainViewModel::active_tab() const {
    return tabs_[std::min(active_tab_, tabs_.size() - 1)];
}

TabState& MainViewModel::focused_pane() {
    return (dual_pane_ && right_pane_focused_) ? secondary_pane_ : active_tab();
}

const TabState& MainViewModel::focused_pane() const {
    return (dual_pane_ && right_pane_focused_) ? secondary_pane_ : active_tab();
}

// §16 (v0.0.7): Home page card pin/unpin/reorder helpers.
std::vector<shell::QuickLink> MainViewModel::full_home_cards() const {
    const auto& s = env_.settings();
    std::vector<const shell::QuickLink*> all;
    all.reserve(quick_links_.size());
    for (const auto& q : quick_links_) {
        if (q.target_path == "shell:Home") continue;
        all.push_back(&q);
    }
    // Effective full order: explicitly-ordered targets first (in saved sequence), then the rest.
    std::vector<const shell::QuickLink*> effective;
    effective.reserve(all.size());
    std::vector<const shell::QuickLink*> rest = all;
    for (const auto& wanted : s.home_card_order) {
        for (auto it = rest.begin(); it != rest.end(); ++it) {
            if ((*it)->target_path == wanted) {
                effective.push_back(*it);
                rest.erase(it);
                break;
            }
        }
    }
    effective.insert(effective.end(), rest.begin(), rest.end());
    std::vector<shell::QuickLink> out;
    out.reserve(effective.size());
    for (const auto* q : effective) out.push_back(*q);
    return out;
}

std::vector<shell::QuickLink> MainViewModel::ordered_home_cards() const {
    const auto& s = env_.settings();
    const auto is_hidden = [&s](const std::string& p) {
        return std::find(s.home_hidden_cards.begin(), s.home_hidden_cards.end(), p) != s.home_hidden_cards.end();
    };
    std::vector<shell::QuickLink> out;
    for (auto& q : full_home_cards()) {
        if (!is_hidden(q.target_path)) out.push_back(std::move(q));
    }
    return out;
}

void MainViewModel::toggle_home_card(std::string_view target_path) {
    auto& hidden = env_.settings().home_hidden_cards;
    const std::string key(target_path);
    const auto it = std::find(hidden.begin(), hidden.end(), key);
    if (it != hidden.end()) hidden.erase(it);
    else hidden.push_back(key);
    env_.save_settings();
    if (repaint_cb_) repaint_cb_();
}

void MainViewModel::move_home_card(std::string_view target_path, int delta) {
    // Build the effective full order (shown + hidden), swap the entry by delta, persist all keys.
    const auto& s = env_.settings();
    std::vector<std::string> order;
    order.reserve(quick_links_.size() + s.home_card_order.size());
    std::vector<std::string> rest;
    for (const auto& q : quick_links_) {
        if (q.target_path == "shell:Home") continue;
        if (std::find(s.home_card_order.begin(), s.home_card_order.end(), q.target_path) == s.home_card_order.end()) {
            rest.push_back(q.target_path);
        }
    }
    for (const auto& wanted : s.home_card_order) {
        for (const auto& q : quick_links_) {
            if (q.target_path == wanted && q.target_path != "shell:Home") { order.push_back(wanted); break; }
        }
    }
    order.insert(order.end(), rest.begin(), rest.end());
    const auto it = std::find(order.begin(), order.end(), std::string(target_path));
    if (it == order.end()) return;
    const int idx = static_cast<int>(it - order.begin());
    const int ni = std::clamp(idx + delta, 0, static_cast<int>(order.size()) - 1);
    if (ni == idx) return;
    // Swap step-by-step so multi-slot moves (delta magnitude > 1) work too.
    const int step = (ni > idx) ? 1 : -1;
    for (int i = idx; i != ni; i += step) std::swap(order[static_cast<size_t>(i)], order[static_cast<size_t>(i + step)]);
    env_.settings().home_card_order = order;
    env_.save_settings();
    if (repaint_cb_) repaint_cb_();
}

void MainViewModel::reset_home_cards() {
    env_.settings().home_card_order.clear();
    env_.settings().home_hidden_cards.clear();
    env_.save_settings();
    if (repaint_cb_) repaint_cb_();
}

// §3.8 (0.0.7): per-folder memory helpers (LRU-capped, persisted in settings.json as `folderMemory`).
std::string home_view_to_string(core::ViewMode m) noexcept {
    switch (m) {
        case core::ViewMode::List:  return "list";
        case core::ViewMode::Grid:  return "grid";
        case core::ViewMode::Tiles: return "tiles";
        case core::ViewMode::Details:
        default:                    return "details";
    }
}

void MainViewModel::touch_folder_memory_(const TabState& pane) {
    if (!env_.settings().remember_last_filter) return;
    if (pane.is_home()) return;
    const std::string key = pane.current_path;
    if (key.empty()) return;
    core::FolderMemoryEntry e;
    e.column     = pane.sort_spec.column_id;
    e.ascending  = pane.sort_spec.ascending;
    e.filter     = pane.active_filter;
    e.view       = home_view_to_string(pane.view_mode);
    e.touched_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch()).count();
    auto& m = env_.settings().folder_memory;
    m[key] = std::move(e);
    if (m.size() > core::kFolderMemoryCap) {
        std::vector<std::pair<int64_t, std::string>> by_touch;
        by_touch.reserve(m.size());
        for (const auto& [k2, v2] : m) by_touch.emplace_back(v2.touched_ms, k2);
        std::sort(by_touch.begin(), by_touch.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        const size_t drop = m.size() - core::kFolderMemoryCap;
        for (size_t i = 0; i < drop; ++i) m.erase(by_touch[i].second);
    }
    env_.save_settings();
}

void MainViewModel::apply_folder_memory_(TabState& pane) {
    // Resets filter first, then applies remembered sort/filter/view for pane.current_path.
    if (!env_.settings().remember_last_filter) {
        pane.active_filter = env_.settings().default_open_filter;
        return;
    }
    const auto& m = env_.settings().folder_memory;
    const auto it = m.find(pane.current_path);
    if (it == m.end()) {
        pane.active_filter = env_.settings().default_open_filter;
        return;
    }
    const auto& e = it->second;
    if (!e.column.empty()) {
        pane.sort_spec.column_id = e.column;
        pane.sort_spec.ascending = e.ascending;
    }
    pane.active_filter = e.filter.empty() ? env_.settings().default_open_filter : e.filter;
    if (e.view == "details")    pane.view_mode = core::ViewMode::Details;
    else if (e.view == "list")  pane.view_mode = core::ViewMode::List;
    else if (e.view == "grid")  pane.view_mode = core::ViewMode::Grid;
    else if (e.view == "tiles") pane.view_mode = core::ViewMode::Tiles;
}

void MainViewModel::new_tab(std::string_view path) {
    TabState tab;
    const std::string resolved = core::PathUtils::resolve_address_input(
        path, shell::ShellEnumerator::user_profile_directory());
    tab.current_path = resolved.empty() ? "shell:Home" : resolved;
    // §3.8: restore remembered per-folder sort/filter/view when enabled.
    apply_folder_memory_(tab);
    for (const auto& pc : plugin_host_.query_custom_columns()) {
        tab.columns.push_back(pc);
    }
    load_pane_directory(tab);
    tabs_.push_back(std::move(tab));
    active_tab_ = tabs_.size() - 1;
    right_pane_focused_ = false;
    refresh_preview();
}

void MainViewModel::open_home_tab_singleton() {
    // Win+E: never stack duplicate Home tabs — activate the existing one if present.
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i].current_path == "shell:Home") {
            select_tab(i);
            return;
        }
    }
    new_tab("shell:Home");
}

void MainViewModel::reopen_closed_tab() {
    if (closed_tabs_.empty()) {
        status_message_ = "No closed tab to reopen";
        return;
    }
    const core::SavedTabSpec spec = closed_tabs_.back();
    closed_tabs_.pop_back();
    new_tab(spec.path);
    TabState& t = tabs_.back();
    t.custom_title    = spec.custom_title;
    t.group_name      = spec.group_name;
    t.group_color_hex = spec.group_color_hex;
    t.pinned          = spec.pinned;
    t.view_mode       = spec.view_mode;
    t.active_filter   = spec.active_filter.empty() ? "all" : spec.active_filter;
    reapply_filter_and_sort(t);
    status_message_ = "Reopened closed tab";
}

void MainViewModel::duplicate_tab(size_t index) {
    if (index >= tabs_.size()) return;
    new_tab(tabs_[index].current_path);
}

void MainViewModel::close_tab(size_t index) {
    if (tabs_.size() <= 1) {
        navigate_to("shell:Home", true);
        return;
    }
    if (index >= tabs_.size()) return;
    // §4.1: remember closed tab so Ctrl+Shift+T can reopen it.
    core::SavedTabSpec spec;
    spec.path            = tabs_[index].current_path;
    spec.custom_title    = tabs_[index].custom_title;
    spec.group_name      = tabs_[index].group_name;
    spec.group_color_hex = tabs_[index].group_color_hex;
    spec.pinned          = tabs_[index].pinned;
    spec.view_mode       = tabs_[index].view_mode;
    spec.active_filter   = tabs_[index].active_filter;
    closed_tabs_.push_back(std::move(spec));
    tabs_.erase(tabs_.begin() + static_cast<ptrdiff_t>(index));
    if (active_tab_ >= tabs_.size()) {
        active_tab_ = tabs_.size() - 1;
    }
    load_pane_directory(active_tab());
    refresh_preview();
}

void MainViewModel::close_other_tabs(size_t keep_index) {
    if (keep_index >= tabs_.size()) return;
    for (size_t i = tabs_.size(); i-- > 0;) {
        if (i != keep_index) close_tab(i);
    }
    select_tab(keep_index);
}

void MainViewModel::close_tabs_to_right(size_t index) {
    if (index >= tabs_.size()) return;
    for (size_t i = tabs_.size(); i-- > index;) {
        close_tab(i);
    }
}

void MainViewModel::toggle_pin_tab(size_t index) {
    if (index >= tabs_.size()) return;
    tabs_[index].pinned = !tabs_[index].pinned;
    status_message_ = tabs_[index].pinned ? "Pinned tab" : "Unpinned tab";
}

void MainViewModel::rename_tab(size_t index, std::string_view custom_title) {
    if (index >= tabs_.size()) return;
    tabs_[index].custom_title = std::string(custom_title);
}

void MainViewModel::set_tab_group(size_t index, std::string_view group_name, std::string_view color_hex) {
    if (index >= tabs_.size()) return;
    tabs_[index].group_name      = std::string(group_name);
    tabs_[index].group_color_hex = std::string(color_hex);
}

void MainViewModel::select_tab(size_t index) {
    if (index >= tabs_.size()) return;
    active_tab_ = index;
    right_pane_focused_ = false;
    watcher_.watch(active_tab().current_path, [this]() {
        if (repaint_cb_) repaint_cb_();
    });
    refresh_preview();
}

void MainViewModel::reorder_tab(size_t from_idx, size_t to_idx) {
    if (from_idx >= tabs_.size() || to_idx >= tabs_.size() || from_idx == to_idx) return;
    TabState moved = std::move(tabs_[from_idx]);
    tabs_.erase(tabs_.begin() + static_cast<ptrdiff_t>(from_idx));
    tabs_.insert(tabs_.begin() + static_cast<ptrdiff_t>(to_idx), std::move(moved));
    active_tab_ = to_idx;
}

void MainViewModel::cycle_tab(bool forward) {
    if (tabs_.size() <= 1) return;
    if (forward) {
        select_tab((active_tab_ + 1) % tabs_.size());
    } else {
        select_tab((active_tab_ + tabs_.size() - 1) % tabs_.size());
    }
}

void MainViewModel::save_current_as_named_session(std::string_view session_name) {
    if (session_name.empty()) return;
    core::NamedSession sess;
    sess.name            = std::string(session_name);
    sess.dual_pane       = dual_pane_;
    sess.secondary_path  = secondary_pane_.current_path;
    sess.active_tab_index = static_cast<int>(active_tab_);
    for (const auto& t : tabs_) {
        core::SavedTabSpec spec;
        spec.path            = t.current_path;
        spec.custom_title    = t.custom_title;
        spec.group_name      = t.group_name;
        spec.group_color_hex = t.group_color_hex;
        spec.pinned          = t.pinned;
        spec.view_mode       = t.view_mode;
        spec.active_filter   = t.active_filter;
        sess.tabs.push_back(std::move(spec));
    }
    env_.named_sessions().save_or_update(std::move(sess));
    env_.save_named_sessions();
    status_message_ = "Saved session \"" + std::string(session_name) + "\"";
}

bool MainViewModel::load_named_session(std::string_view session_name) {
    const core::NamedSession* sess = env_.named_sessions().find(session_name);
    if (!sess) {
        status_message_ = "Session not found: " + std::string(session_name);
        return false;
    }
    tabs_.clear();
    closed_tabs_.clear();
    dual_pane_ = sess->dual_pane;
    for (const auto& spec : sess->tabs) {
        new_tab(spec.path);
        TabState& t = tabs_.back();
        t.custom_title    = spec.custom_title;
        t.group_name      = spec.group_name;
        t.group_color_hex = spec.group_color_hex;
        t.pinned          = spec.pinned;
        t.view_mode       = spec.view_mode;
        t.active_filter   = spec.active_filter.empty() ? "all" : spec.active_filter;
        reapply_filter_and_sort(t);
    }
    if (tabs_.empty()) new_tab("shell:Home");
    active_tab_ = std::clamp(sess->active_tab_index, 0, static_cast<int>(tabs_.size()) - 1);
    if (!sess->secondary_path.empty()) {
        secondary_pane_.current_path = sess->secondary_path;
        load_pane_directory(secondary_pane_);
    }
    status_message_ = "Loaded session \"" + std::string(session_name) + "\"";
    return true;
}

void MainViewModel::toggle_dual_pane() {
    dual_pane_ = !dual_pane_;
    env_.settings().dual_pane = dual_pane_;
    env_.save_settings();
    if (dual_pane_ && secondary_pane_.is_home() && !active_tab().is_home()) {
        secondary_pane_.current_path = active_tab().current_path;
        load_pane_directory(secondary_pane_);
    }
    if (!dual_pane_) right_pane_focused_ = false;
}

void MainViewModel::copy_or_move_across_panes(bool move_items) {
    if (!dual_pane_) return;
    const TabState& src = right_pane_focused_ ? active_tab() : secondary_pane_;
    TabState& dst = right_pane_focused_ ? secondary_pane_ : active_tab();
    if (dst.is_home()) return;
    // Collect source selection paths from the non-focused pane.
    std::vector<std::string> paths;
    std::vector<size_t> idxs(src.selected_indices.begin(), src.selected_indices.end());
    std::sort(idxs.begin(), idxs.end());
    for (size_t i : idxs) {
        if (i < src.items.size()) paths.push_back(src.items[i].full_path);
    }
    if (paths.empty()) return;
    const auto res = move_items
        ? coordinator_.move_items(paths, dst.current_path, active_conflict_policy())
        : coordinator_.copy_items(paths, dst.current_path, active_conflict_policy());
    status_message_ = res.success ? "Transferred across panes" : ("Transfer failed: " + res.error_message);
    refresh_current();
}

void MainViewModel::load_pane_directory(TabState& pane) {
    pane.selected_indices.clear();
    pane.focused_index = 0;
    pane.anchor_index  = 0;
    pane.scroll_y      = 0.0f;
    pane.is_renaming   = false;
    pane.in_search_mode = false;
    pane.type_to_search_active = false;

    if (pane.is_home()) {
        pane.title = "Home";
        pane.items.clear();
        pane.all_items.clear();
        pane.last_enum_ms = 0.0;
        watcher_.stop();
        return;
    }

    // Virtual Archive FS (`zip://`, `7z://`, `tar://`, `rar://`) per §3.2!
    if (core::archive::ArchiveVirtualFs::is_archive_uri(pane.current_path)) {
        const auto t0 = std::chrono::steady_clock::now();
        const auto parts = core::archive::ArchiveVirtualFs::parse_archive_uri(pane.current_path);
        std::string banner;
        watcher_.stop();
        if (parts.valid) {
            pane.title = parts.inner_dir.empty()
                ? core::PathUtils::file_name(parts.archive_path)
                : core::PathUtils::file_name(parts.inner_dir);
            pane.all_items = core::archive::ArchiveVirtualFs::list_virtual_directory(pane.current_path, &banner);
            pane.last_enum_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            reapply_filter_and_sort(pane);
            status_message_ = banner.empty()
                ? ("Archive: " + std::to_string(pane.items.size()) + " items (read-only virtual folder)")
                : banner;
        }
        return;
    }

    // Virtual Remote/Device FS (`sftp://` & `mtp://`) per §3.3!
    if (core::remote::RemoteVirtualFs::is_remote_uri(pane.current_path)) {
        const auto t0 = std::chrono::steady_clock::now();
        std::string err;
        watcher_.stop();
        pane.title = pane.current_path;
        pane.all_items = remote_vfs_.list_directory(pane.current_path, env_.sftp_profiles(), &err);
        pane.last_enum_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        reapply_filter_and_sort(pane);
        status_message_ = err.empty()
            ? ("Remote: " + std::to_string(pane.items.size()) + " items")
            : ("Remote error: " + err);
        return;
    }

    if (pane.current_path == "shell:RecycleBinFolder") pane.title = "Recycle Bin";
    else if (pane.current_path == "shell:MyComputerFolder") pane.title = "This PC";
    else if (pane.current_path == "shell:NetworkPlacesFolder") pane.title = "Network";
    else pane.title = core::PathUtils::file_name(pane.current_path);
    if (pane.title.empty()) pane.title = pane.current_path;

    pane.all_items = shell::ShellEnumerator::enumerate_directory(
        pane.current_path,
        env_.settings().show_hidden_files,
        env_.settings().show_system_files,
        &pane.last_enum_ms);

    // Apply per-folder view template or auto-detect (Pictures -> Grid, Code/General -> Details) per §3.5!
    if (env_.settings().auto_apply_folder_templates) {
        const auto& tpl = env_.folder_templates().resolve_for_folder(pane.current_path, pane.all_items);
        pane.view_mode = tpl.view_mode;
    }

    // §4.10: decorate entries with persisted color tags (`tags.json`).
    env_.tags().decorate_entries(pane.all_items);

    // Stamp folder sizes already known (in-memory cache) — breaks the refresh -> request ->
    // repaint -> refresh cycle and gives instant repeat-navigation sizes.
    for (auto& e : pane.all_items) {
        if (!e.is_directory || e.folder_size_known) continue;
        core::FolderSizeSnapshot snap;
        if (env_.folder_sizes().try_get(e.full_path, 0, snap)) {
            e.size_bytes         = snap.logical_bytes;
            e.size_on_disk_bytes = snap.size_on_disk_bytes;
            e.items_count        = snap.file_count + snap.dir_count;
            e.folder_size_known  = true;
        }
    }
    apply_pending_folder_sizes();
    reapply_filter_and_sort(pane);
    env_.record_recent_folder(pane.current_path);

    char msg[128];
    std::snprintf(msg, sizeof(msg), "%zu items loaded in %.1f ms", pane.items.size(), pane.last_enum_ms);
    status_message_ = msg;

    watcher_.watch(pane.current_path, [this]() {
        if (repaint_cb_) repaint_cb_();
    });

    // §3.9: lazily compute folder sizes in the background when enabled.
    if (env_.settings().lazy_folder_sizes) {
        request_lazy_folder_sizes(pane);
    }

    // Drop thumbnail jobs queued for the previous folder — they are useless now.
    thumbnails_.advance_viewport_epoch();
}

void MainViewModel::reapply_filter_and_sort(TabState& pane) {
    pane.items.clear();
    pane.items.reserve(pane.all_items.size());
    for (const auto& e : pane.all_items) {
        if (core::SearchQuery::matches_quick_filter(e, pane.active_filter)) {
            pane.items.push_back(e);
        }
    }
    core::FileListEngine::sort_entries(pane.items, pane.sort_spec);
    // Clamp selection/focus to the new visible list.
    std::unordered_set<size_t> kept;
    for (size_t i = 0; i < pane.items.size(); ++i) {
        // Selection indices refer to the visible list; drop out-of-range entries.
        if (pane.selected_indices.count(i)) kept.insert(i);
    }
    pane.selected_indices = std::move(kept);
    if (pane.focused_index >= pane.items.size()) {
        pane.focused_index = pane.items.empty() ? 0 : pane.items.size() - 1;
    }
    if (pane.anchor_index >= pane.items.size()) {
        pane.anchor_index = pane.focused_index;
    }
}

void MainViewModel::set_active_filter(std::string_view filter_mode) {
    TabState& pane = focused_pane();
    pane.active_filter = std::string(filter_mode);
    // §3.8: remember last filter per folder (write-through to the folder memory).
    touch_folder_memory_(pane);
    reapply_filter_and_sort(pane);
    status_message_ = "Filter: " + pane.active_filter;
}

void MainViewModel::toggle_folder_sizes_view() {
    TabState& pane = focused_pane();
    pane.folder_sizes_view = !pane.folder_sizes_view;
    if (pane.folder_sizes_view) {
        pane.sort_spec.column_id = "size";
        pane.sort_spec.ascending = false;
        request_lazy_folder_sizes(pane);
    }
    reapply_filter_and_sort(pane);
    touch_folder_memory_(pane);
}

void MainViewModel::request_lazy_folder_sizes(TabState& pane) {
    // Snapshot the folder paths that still need sizes.
    std::vector<std::string> targets;
    for (const auto& e : pane.all_items) {
        if (e.is_directory && !e.folder_size_known) targets.push_back(e.full_path);
    }
    if (targets.empty()) return;
    const uint64_t gen = folder_size_gen_.fetch_add(1) + 1;
    std::thread([this, targets, gen]() {
        // IMPORTANT: never touch TabState (items/panes/tabs_) from this thread — it races with the
        // UI thread and used to crash on folder navigation. Results are queued into
        // pending_folder_sizes_ and stamped onto entries on the UI thread in
        // apply_pending_folder_sizes().
        bool any = false;
        for (const auto& dir : targets) {
            if (shutting_down_.load() || folder_size_gen_.load() != gen) return;
            core::FolderSizeSnapshot snap;
            if (env_.folder_sizes().try_get(dir, 0, snap)) {
                any = true; // cache hit: still publish so freshly enumerated entries get stamped
            } else {
                snap = core::FolderSizeCache::compute_recursive(
                    core::PathUtils::from_utf8(dir),
                    [this, gen]() { return shutting_down_.load() || folder_size_gen_.load() != gen; });
                env_.folder_sizes().put(dir, snap);
                any = true;
            }
            {
                std::lock_guard<std::mutex> lock(pending_sizes_mutex_);
                pending_folder_sizes_[dir] = snap;
            }
        }
        if (any && light_repaint_cb_) light_repaint_cb_(); else if (any && repaint_cb_) repaint_cb_();
    }).detach();
}

void MainViewModel::apply_pending_folder_sizes() {
    std::unordered_map<std::string, core::FolderSizeSnapshot> drained;
    {
        std::lock_guard<std::mutex> lock(pending_sizes_mutex_);
        if (pending_folder_sizes_.empty()) return;
        drained.swap(pending_folder_sizes_);
    }
    auto stamp = [&drained](TabState& p) {
        for (auto& e : p.all_items) {
            if (!e.is_directory || e.folder_size_known) continue;
            const auto it = drained.find(e.full_path);
            if (it == drained.end()) continue;
            e.size_bytes         = it->second.logical_bytes;
            e.size_on_disk_bytes = it->second.size_on_disk_bytes;
            e.items_count        = it->second.file_count + it->second.dir_count;
            e.folder_size_known  = true;
        }
        for (auto& e : p.items) {
            if (!e.is_directory || e.folder_size_known) continue;
            const auto it = drained.find(e.full_path);
            if (it == drained.end()) continue;
            e.size_bytes         = it->second.logical_bytes;
            e.size_on_disk_bytes = it->second.size_on_disk_bytes;
            e.items_count        = it->second.file_count + it->second.dir_count;
            e.folder_size_known  = true;
        }
    };
    stamp(focused_pane());
    stamp(secondary_pane_);
}

void MainViewModel::navigate_to(std::string_view raw_input, bool push_history) {
    cancel_search();
    TabState& pane = focused_pane();
    touch_folder_memory_(pane);   // §3.8: snapshot the outbound folder's sort/filter/view
    std::string resolved;
    if (core::archive::ArchiveVirtualFs::is_archive_uri(raw_input) ||
        core::remote::RemoteVirtualFs::is_remote_uri(raw_input)) {
        resolved = std::string(raw_input);
    } else {
        resolved = core::PathUtils::resolve_address_input(
            raw_input, shell::ShellEnumerator::user_profile_directory());
    }
    if (resolved.empty()) return;

    if (push_history && resolved != pane.current_path) {
        pane.back_stack.push_back(pane.current_path);
        pane.forward_stack.clear();
    }
    pane.current_path = resolved;
    address_edit_mode_ = false;
    // §3.8: restore remembered sort/filter/view for the destination folder.
    apply_folder_memory_(pane);
    load_pane_directory(pane);
    rebuild_sidebar();
    refresh_preview();
}

void MainViewModel::go_back() {
    TabState& pane = focused_pane();
    if (pane.back_stack.empty()) return;
    touch_folder_memory_(pane);   // §3.8: snapshot outbound folder
    pane.forward_stack.push_back(pane.current_path);
    pane.current_path = std::move(pane.back_stack.back());
    pane.back_stack.pop_back();
    apply_folder_memory_(pane);
    load_pane_directory(pane);
    refresh_preview();
}

void MainViewModel::go_forward() {
    TabState& pane = focused_pane();
    if (pane.forward_stack.empty()) return;
    touch_folder_memory_(pane);   // §3.8: snapshot outbound folder
    pane.back_stack.push_back(pane.current_path);
    pane.current_path = std::move(pane.forward_stack.back());
    pane.forward_stack.pop_back();
    apply_folder_memory_(pane);
    load_pane_directory(pane);
    refresh_preview();
}

void MainViewModel::go_up() {
    const std::string& cur = focused_pane().current_path;
    if (core::archive::ArchiveVirtualFs::is_archive_uri(cur)) {
        const auto parts = core::archive::ArchiveVirtualFs::parse_archive_uri(cur);
        if (parts.valid) {
            if (parts.inner_dir.empty()) {
                navigate_to(core::PathUtils::parent_path(parts.archive_path), true);
            } else {
                const size_t sl = parts.inner_dir.rfind('/');
                const std::string par_inner = (sl == std::string::npos) ? "" : parts.inner_dir.substr(0, sl);
                navigate_to(core::archive::ArchiveVirtualFs::make_archive_uri(parts.archive_path, par_inner), true);
            }
        }
        return;
    }
    if (core::remote::RemoteVirtualFs::is_remote_uri(cur)) {
        const std::string parent = core::remote::RemoteVirtualFs::parent_remote_uri(cur);
        if (!parent.empty()) navigate_to(parent, true);
        return;
    }
    const std::string parent = core::PathUtils::parent_path(cur);
    if (!parent.empty()) {
        navigate_to(parent, true);
    }
}

void MainViewModel::go_home() {
    navigate_to("shell:Home", true);
}

void MainViewModel::refresh_current() {
    drives_ = shell::ShellEnumerator::list_drives();
    load_pane_directory(focused_pane());
    rebuild_sidebar();
    refresh_preview();
}

void MainViewModel::select_single(size_t index, bool extend_shift, bool toggle_ctrl, bool defer_preview) {
    TabState& pane = focused_pane();
    if (index >= pane.items.size()) return;
    pane.focused_index = index;

    if (extend_shift) {
        pane.selected_indices.clear();
        const size_t lo = std::min(pane.anchor_index, index);
        const size_t hi = std::max(pane.anchor_index, index);
        for (size_t i = lo; i <= hi; ++i) pane.selected_indices.insert(i);
    } else if (toggle_ctrl) {
        if (pane.selected_indices.count(index)) pane.selected_indices.erase(index);
        else pane.selected_indices.insert(index);
        pane.anchor_index = index;
    } else {
        pane.selected_indices.clear();
        pane.selected_indices.insert(index);
        pane.anchor_index = index;
    }
    if (!defer_preview) {
        refresh_preview();
    }
}

void MainViewModel::select_all() {
    TabState& pane = focused_pane();
    pane.selected_indices.clear();
    for (size_t i = 0; i < pane.items.size(); ++i) {
        pane.selected_indices.insert(i);
    }
    refresh_preview();
}

void MainViewModel::clear_selection() {
    focused_pane().selected_indices.clear();
    refresh_preview();
}

void MainViewModel::activate_item(size_t index, bool in_new_tab) {
    TabState& pane = focused_pane();
    if (index >= pane.items.size()) return;
    const auto item = pane.items[index];
    if (item.is_directory) {
        if (in_new_tab) new_tab(item.full_path);
        else navigate_to(item.full_path, true);
        return;
    }

    // §3.2: Open archives as virtual folders on double-click/Enter when enabled!
    if (env_.settings().preview_archives &&
        core::archive::ArchiveVirtualFs::is_archive_file_path(item.full_path)) {
        const std::string vuri = core::archive::ArchiveVirtualFs::make_archive_uri(item.full_path);
        if (!vuri.empty()) {
            if (in_new_tab) new_tab(vuri);
            else navigate_to(vuri, true);
            return;
        }
    }

    // If inside a virtual archive folder, extract single file to cache and open/QuickView safely!
    if (core::archive::ArchiveVirtualFs::is_archive_uri(item.full_path)) {
        const auto parts = core::archive::ArchiveVirtualFs::parse_archive_uri(item.full_path);
        std::filesystem::path extracted;
        std::string err;
        if (parts.valid && core::archive::ArchiveVirtualFs::extract_single_entry_to_cache(
                core::PathUtils::from_utf8(parts.archive_path), parts.inner_dir, env_.cache_dir() / "archive", extracted, &err)) {
            show_preview_for_path(core::PathUtils::to_utf8(extracted));
        } else {
            status_message_ = "Archive extract: " + err;
        }
        return;
    }

    // §0.3 SAFETY RULE: Open `.lrc` in Quick View if no external player registered, and never invoke broken shell IDList handlers!
    if (item.extension == ".lrc") {
        show_preview_for_path(item.full_path);
        return;
    }

    if (!shell::ShellContextMenuExtractor::execute_shell_command(
            hwnd_, item.full_path, "", pane.current_path, false)) {
        // Fallback smoothly to the Info panel if Windows has no file association for this extension
        show_preview_for_path(item.full_path);
    }
}

std::vector<std::string> MainViewModel::selected_paths() const {
    const TabState& pane = focused_pane();
    std::vector<size_t> sorted(pane.selected_indices.begin(), pane.selected_indices.end());
    std::sort(sorted.begin(), sorted.end());
    std::vector<std::string> out;
    out.reserve(sorted.size());
    for (size_t idx : sorted) {
        if (idx < pane.items.size()) out.push_back(pane.items[idx].full_path);
    }
    return out;
}

uint64_t MainViewModel::selected_total_bytes() const {
    const TabState& pane = focused_pane();
    uint64_t sum = 0;
    for (size_t idx : pane.selected_indices) {
        if (idx < pane.items.size() && !pane.items[idx].is_directory) {
            sum += pane.items[idx].size_bytes;
        }
    }
    return sum;
}

void MainViewModel::apply_tag_to_selection(std::string_view label, std::string_view color_hex) {
    const auto paths = selected_paths();
    if (paths.empty()) return;
    for (const auto& p : paths) {
        env_.tags().set_tag(p, label, color_hex);
    }
    env_.save_tags();
    // Refresh visible entries with the new tags.
    TabState& pane = focused_pane();
    for (auto& e : pane.all_items) {
        core::FileTagEntry tag;
        if (env_.tags().try_get_tag(e.full_path, tag)) {
            e.tag_label = tag.label;
            e.tag_color = tag.color_hex;
        }
    }
    reapply_filter_and_sort(pane);
    status_message_ = "Tagged " + std::to_string(paths.size()) + " item(s) \"" + std::string(label) + "\"";
}

void MainViewModel::clear_tag_on_selection() {
    const auto paths = selected_paths();
    if (paths.empty()) return;
    for (const auto& p : paths) {
        env_.tags().clear_tag(p);
    }
    env_.save_tags();
    TabState& pane = focused_pane();
    for (auto& e : pane.all_items) {
        e.tag_label.clear();
        e.tag_color.clear();
    }
    reapply_filter_and_sort(pane);
    status_message_ = "Cleared tags on " + std::to_string(paths.size()) + " item(s)";
}

namespace {
// UTF-8 aware single-line editing helpers (Russian-safe: never split a multi-byte sequence).
size_t rename_cp_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}
size_t rename_prev_boundary(const std::string& s, size_t pos) {
    if (pos == 0) return 0;
    size_t i = pos - 1;
    while (i > 0 && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) --i;
    return i;
}
size_t rename_next_boundary(const std::string& s, size_t pos) {
    if (pos >= s.size()) return s.size();
    return std::min(s.size(), pos + rename_cp_len(static_cast<unsigned char>(s[pos])));
}
bool rename_sel_active(const vm::TabState& p) {
    return p.rename_sel_anchor != SIZE_MAX && p.rename_sel_anchor != p.rename_cursor;
}
void rename_delete_range(vm::TabState& p, size_t a, size_t b) {
    if (a > b) std::swap(a, b);
    a = std::min(a, p.rename_buffer.size());
    b = std::min(b, p.rename_buffer.size());
    p.rename_buffer.erase(a, b - a);
    p.rename_cursor = a;
    p.rename_sel_anchor = SIZE_MAX;
}
void rename_delete_selection_impl(vm::TabState& p) {
    if (!rename_sel_active(p)) return;
    rename_delete_range(p, p.rename_sel_anchor, p.rename_cursor);
}
void rename_collapse_selection(vm::TabState& p, size_t edge) {
    p.rename_cursor = edge;
    p.rename_sel_anchor = SIZE_MAX;
}
} // namespace

void MainViewModel::begin_inline_rename() {
    TabState& pane = focused_pane();
    if (pane.selected_indices.empty()) return;
    const size_t idx = *pane.selected_indices.begin();
    if (idx >= pane.items.size()) return;
    pane.is_renaming   = true;
    pane.rename_index  = idx;
    pane.rename_buffer = pane.items[idx].name;
    // Explorer-style: select the stem (name without the trailing extension), skipping dotfiles.
    size_t stem_end = pane.rename_buffer.size();
    const size_t dot = pane.rename_buffer.find_last_of('.');
    if (dot != std::string::npos && dot > 0) stem_end = dot;
    pane.rename_sel_anchor = 0;
    pane.rename_cursor     = stem_end;
}

void MainViewModel::commit_inline_rename() {
    TabState& pane = focused_pane();
    if (!pane.is_renaming || pane.rename_index >= pane.items.size()) { pane.is_renaming = false; return; }
    const std::string target = pane.items[pane.rename_index].full_path;
    const std::string new_name = pane.rename_buffer;
    pane.is_renaming = false;
    pane.rename_sel_anchor = SIZE_MAX;
    pane.rename_cursor = 0;
    // Reject names the shell can't use (defense in depth; live filtering already strips them).
    static const char* kIllegal = "\\/:*?\"<>|";
    if (!new_name.empty() && new_name.find_first_of(kIllegal) == std::string::npos
        && new_name != core::PathUtils::file_name(target)) {
        const auto res = coordinator_.rename_item(target, new_name);
        status_message_ = res.success ? ("Renamed to " + new_name) : ("Rename failed: " + res.error_message);
        refresh_current();
    } else if (new_name.empty()) {
        status_message_ = "Rename cancelled (empty name)";
    }
}

void MainViewModel::cancel_inline_rename() {
    TabState& pane = focused_pane();
    pane.is_renaming = false;
    pane.rename_sel_anchor = SIZE_MAX;
    pane.rename_cursor = 0;
}

void MainViewModel::rename_text_input(std::string_view utf8) {
    TabState& pane = focused_pane();
    if (!pane.is_renaming) return;
    rename_delete_selection_impl(pane);
    // Strip characters the Windows file system forbids.
    static const std::string kIllegal = "\\/:*?\"<>|";
    std::string filtered;
    filtered.reserve(utf8.size());
    for (char ch : utf8) {
        if (kIllegal.find(ch) == std::string::npos && static_cast<unsigned char>(ch) >= 0x20) filtered.push_back(ch);
    }
    if (filtered.empty()) return;
    size_t at = std::min(pane.rename_cursor, pane.rename_buffer.size());
    pane.rename_buffer.insert(at, filtered);
    pane.rename_cursor = at + filtered.size();
    pane.rename_sel_anchor = SIZE_MAX;
}

void MainViewModel::rename_backspace() {
    TabState& pane = focused_pane();
    if (!pane.is_renaming) return;
    if (rename_sel_active(pane)) { rename_delete_selection_impl(pane); return; }
    if (pane.rename_cursor == 0) return;
    const size_t prev = rename_prev_boundary(pane.rename_buffer, pane.rename_cursor);
    rename_delete_range(pane, prev, pane.rename_cursor);
}

void MainViewModel::rename_delete_forward() {
    TabState& pane = focused_pane();
    if (!pane.is_renaming) return;
    if (rename_sel_active(pane)) { rename_delete_selection_impl(pane); return; }
    if (pane.rename_cursor >= pane.rename_buffer.size()) return;
    const size_t next = rename_next_boundary(pane.rename_buffer, pane.rename_cursor);
    rename_delete_range(pane, pane.rename_cursor, next);
}

void MainViewModel::rename_move_cursor(bool move_left, bool extend_selection) {
    TabState& pane = focused_pane();
    if (!pane.is_renaming) return;
    size_t cur = pane.rename_cursor;
    if (!extend_selection && rename_sel_active(pane)) {
        // Collapse to the edge in the direction of the arrow, like every text box.
        const size_t lo = std::min(pane.rename_sel_anchor, pane.rename_cursor);
        const size_t hi = std::max(pane.rename_sel_anchor, pane.rename_cursor);
        rename_collapse_selection(pane, move_left ? lo : hi);
        return;
    }
    cur = move_left ? rename_prev_boundary(pane.rename_buffer, cur)
                    : rename_next_boundary(pane.rename_buffer, cur);
    if (extend_selection) {
        if (pane.rename_sel_anchor == SIZE_MAX) pane.rename_sel_anchor = pane.rename_cursor;
        pane.rename_cursor = cur;
    } else {
        rename_collapse_selection(pane, cur);
    }
}

void MainViewModel::rename_home_end(bool to_start, bool extend_selection) {
    TabState& pane = focused_pane();
    if (!pane.is_renaming) return;
    const size_t target = to_start ? 0 : pane.rename_buffer.size();
    if (extend_selection) {
        if (pane.rename_sel_anchor == SIZE_MAX) pane.rename_sel_anchor = pane.rename_cursor;
        pane.rename_cursor = target;
    } else {
        rename_collapse_selection(pane, target);
    }
}

void MainViewModel::rename_select_all() {
    TabState& pane = focused_pane();
    if (!pane.is_renaming) return;
    pane.rename_sel_anchor = 0;
    pane.rename_cursor = pane.rename_buffer.size();
}

void MainViewModel::rename_set_cursor(size_t byte_offset, bool extend_selection) {
    TabState& pane = focused_pane();
    if (!pane.is_renaming) return;
    const size_t target = std::min(byte_offset, pane.rename_buffer.size());
    if (extend_selection) {
        if (pane.rename_sel_anchor == SIZE_MAX) pane.rename_sel_anchor = pane.rename_cursor;
        pane.rename_cursor = target;
    } else {
        rename_collapse_selection(pane, target);
    }
}

std::string MainViewModel::rename_selected_text() const {
    const TabState& pane = focused_pane();
    if (!rename_sel_active(pane)) return {};
    const size_t a = std::min(pane.rename_sel_anchor, pane.rename_cursor);
    const size_t b = std::max(pane.rename_sel_anchor, pane.rename_cursor);
    return pane.rename_buffer.substr(a, b - a);
}

void MainViewModel::rename_delete_selection() {
    TabState& pane = focused_pane();
    if (!pane.is_renaming) return;
    rename_delete_selection_impl(pane);
}

void MainViewModel::toggle_sort_column(std::string_view col_id) {
    TabState& pane = focused_pane();
    if (pane.sort_spec.column_id == col_id) {
        pane.sort_spec.ascending = !pane.sort_spec.ascending;
    } else {
        pane.sort_spec.column_id = std::string(col_id);
        pane.sort_spec.ascending = true;
    }
    core::FileListEngine::sort_entries(pane.items, pane.sort_spec);
    touch_folder_memory_(pane);   // §3.8: sort choice is part of the folder memory
}

void MainViewModel::toggle_column_visibility(std::string_view col_id) {
    if (col_id == "name") return; // Name column always visible
    TabState& pane = focused_pane();
    for (auto& c : pane.columns) {
        if (c.id == col_id) {
            c.visible = !c.visible;
            break;
        }
    }
}

void MainViewModel::reorder_column(size_t from_idx, size_t to_idx) {
    TabState& pane = focused_pane();
    if (from_idx >= pane.columns.size() || to_idx >= pane.columns.size() || from_idx == to_idx) return;
    auto moved = std::move(pane.columns[from_idx]);
    pane.columns.erase(pane.columns.begin() + static_cast<ptrdiff_t>(from_idx));
    pane.columns.insert(pane.columns.begin() + static_cast<ptrdiff_t>(to_idx), std::move(moved));
}

core::ConflictResolution MainViewModel::active_conflict_policy() const noexcept {
    const std::string& p = env_.settings().default_conflict_policy;
    if (p == "replace") return core::ConflictResolution::Overwrite;
    if (p == "skip") return core::ConflictResolution::Skip;
    return core::ConflictResolution::RenameWithSuffix; // "keep-both"
}

void MainViewModel::cmd_new_folder() {
    TabState& pane = focused_pane();
    if (pane.is_home()) return;
    const std::string candidate = core::PathUtils::normalize_windows_path(pane.current_path + "\\New Folder");
    const auto res = coordinator_.create_folder(candidate);
    if (res.success) {
        refresh_current();
        status_message_ = "Created folder";
    }
}

void MainViewModel::cmd_new_file() {
    TabState& pane = focused_pane();
    if (pane.is_home()) return;
    const std::string candidate = core::PathUtils::normalize_windows_path(pane.current_path + "\\New Document.txt");
    const auto res = coordinator_.create_empty_file(candidate);
    if (res.success) {
        refresh_current();
        status_message_ = "Created file";
    }
}

void MainViewModel::cmd_copy_selection(bool is_cut) {
    const auto sel = selected_paths();
    if (sel.empty()) return;
    if (shell::Win32ShellFileOperation::clipboard_set_files(hwnd_, sel, is_cut)) {
        status_message_ = (is_cut ? "Cut " : "Copied ") + std::to_string(sel.size()) + " item(s) to clipboard";
    }
}

void MainViewModel::cmd_paste() {
    TabState& pane = focused_pane();
    if (pane.is_home()) return;
    bool is_cut = false;
    const auto files = shell::Win32ShellFileOperation::clipboard_get_files(hwnd_, &is_cut);
    if (files.empty()) return;

    file_op_dialog_.active = true;
    file_op_dialog_.title = is_cut ? "Moving items..." : "Copying items...";
    file_op_dialog_.total_items = files.size();
    file_op_dialog_.completed_items = 0;
    file_op_dialog_.cancel_requested.store(false);
    const auto res = is_cut
        ? coordinator_.move_items(files, pane.current_path, active_conflict_policy(),
              [this](const core::FileOpProgress& p) {
                  file_op_dialog_.current_item = p.current_item;
                  file_op_dialog_.completed_items = static_cast<size_t>(p.completed_items);
                  file_op_dialog_.total_items = static_cast<size_t>(p.total_items);
                  return !file_op_dialog_.cancel_requested.load();
              })
        : coordinator_.copy_items(files, pane.current_path, active_conflict_policy(),
              [this](const core::FileOpProgress& p) {
                  file_op_dialog_.current_item = p.current_item;
                  file_op_dialog_.completed_items = static_cast<size_t>(p.completed_items);
                  file_op_dialog_.total_items = static_cast<size_t>(p.total_items);
                  return !file_op_dialog_.cancel_requested.load();
              });
    file_op_dialog_.active = false;
    if (!res.success && !res.aborted) {
        file_op_dialog_.error_title = "Paste failed";
        file_op_dialog_.error_detail = res.error_message;
        file_op_dialog_.retry_sources = files;
        file_op_dialog_.retry_dest = pane.current_path;
        file_op_dialog_.retry_is_move = is_cut;
        file_op_dialog_.retry_op = is_cut ? "move" : "copy";
        if (!res.produced_paths.empty()) {
            file_op_dialog_.error_detail += "\n\n" + std::to_string(res.produced_paths.size()) +
                " item(s) were already completed before the failure; expstrap did not retry them automatically to avoid duplicates.";
        } else if (res.error_reason_unknown) {
            // §9 (v0.0.6): unexplained failure — be explicit, then hand off to the Windows GUI.
            const std::string outcome = handoff_unknown_file_op_to_windows_gui();
            file_op_dialog_.error_title = "expstrap could not explain this failure";
            file_op_dialog_.error_detail = res.error_message +
                "\n\nexpstrap treats this operation as unstable here. " + outcome;
        }
        overlay_ = ActiveOverlay::FileOpErrorDialog;
    } else {
        status_message_ = "Paste complete";
    }
    refresh_current();
}

void MainViewModel::cmd_delete_selection(bool permanent) {
    const auto sel = selected_paths();
    if (sel.empty()) return;
    // §4: `delete_to_recycle_bin=false` makes even plain Delete permanent;
    //     `ask_before_permanent_delete` and `multi_delete_confirm_threshold` guard the blast radius.
    const bool force_perm = permanent || !env_.settings().delete_to_recycle_bin;
    const bool count_guard = static_cast<int>(sel.size()) >= std::max(2, env_.settings().multi_delete_confirm_threshold);
    if (force_perm && (env_.settings().ask_before_permanent_delete || count_guard)) {
        pending_permanent_delete_ = sel;
        overlay_ = ActiveOverlay::ConfirmPermanentDelete;
        return;
    }
    const auto res = coordinator_.delete_items(sel, !force_perm);
    if (!res.success && !res.aborted) {
        file_op_dialog_.error_title = "Delete failed";
        file_op_dialog_.error_detail = res.error_message;
        file_op_dialog_.retry_sources = sel;
        file_op_dialog_.retry_dest = focused_pane().current_path;
        file_op_dialog_.retry_is_move = false;
        file_op_dialog_.retry_op = force_perm ? "delete_permanent" : "delete";
        if (!res.produced_paths.empty()) {
            file_op_dialog_.error_detail += "\n\n" + std::to_string(res.produced_paths.size()) +
                " item(s) were already removed before the failure.";
        } else if (res.error_reason_unknown) {
            const std::string outcome = handoff_unknown_file_op_to_windows_gui();
            file_op_dialog_.error_title = "expstrap could not explain this failure";
            file_op_dialog_.error_detail = res.error_message +
                "\n\nexpstrap treats this operation as unstable here. " + outcome;
        }
        overlay_ = ActiveOverlay::FileOpErrorDialog;
    } else {
        status_message_ = permanent ? "Deleted permanently" : "Moved to Recycle Bin";
    }
    refresh_current();
}

void MainViewModel::confirm_pending_permanent_delete(bool accept) {
    const auto pending = pending_permanent_delete_;
    pending_permanent_delete_.clear();
    overlay_ = ActiveOverlay::None;
    if (!accept || pending.empty()) return;
    const auto res = coordinator_.delete_items(pending, false);
    if (!res.success && !res.aborted) {
        file_op_dialog_.error_title = "Delete failed";
        file_op_dialog_.error_detail = res.error_message;
        file_op_dialog_.retry_sources = pending;
        file_op_dialog_.retry_dest = focused_pane().current_path;
        file_op_dialog_.retry_is_move = false;
        file_op_dialog_.retry_op = "delete_permanent";
        if (!res.produced_paths.empty()) {
            file_op_dialog_.error_detail += "\n\n" + std::to_string(res.produced_paths.size()) +
                " item(s) were already removed before the failure.";
        } else if (res.error_reason_unknown) {
            const std::string outcome = handoff_unknown_file_op_to_windows_gui();
            file_op_dialog_.error_title = "expstrap could not explain this failure";
            file_op_dialog_.error_detail = res.error_message +
                "\n\nexpstrap treats this operation as unstable here. " + outcome;
        }
        overlay_ = ActiveOverlay::FileOpErrorDialog;
    } else {
        status_message_ = "Deleted permanently";
    }
    refresh_current();
}

std::string MainViewModel::handoff_unknown_file_op_to_windows_gui() {
#if defined(_WIN32)
    const auto& fo = file_op_dialog_;
    if (fo.retry_sources.empty()) return {};
    // Safety: if some items already completed, re-running would duplicate them (FOF_RENAMEONCOLLISION
    // would create "file - Copy" twins). Hand off only when nothing was produced.
    // NOTE: with FOF_EARLYFAILURE (our default) the shell fails fast before touching anything,
    // so an empty produced-paths + generic hr almost always means "nothing was done".
    shell::Win32ShellFileOperation gui_ops(hwnd_);
    gui_ops.set_use_windows_dialogs(true);
    gui_ops.set_ops_logger(&env_.ops_logger());
    core::FileOpResult r2;
    if (fo.retry_op == "delete") {
        r2 = gui_ops.delete_items(fo.retry_sources, /*recycle_bin=*/true, nullptr);
    } else if (fo.retry_op == "delete_permanent") {
        r2 = gui_ops.delete_items(fo.retry_sources, /*recycle_bin=*/false, nullptr);
    } else if (fo.retry_op == "move") {
        r2 = gui_ops.move_items(fo.retry_sources, fo.retry_dest, active_conflict_policy(), nullptr);
    } else { // copy (and unknown kinds default to copy, which is the least surprising gesture)
        r2 = gui_ops.copy_items(fo.retry_sources, fo.retry_dest, active_conflict_policy(), nullptr);
    }
    return r2.success
        ? std::string("The default Windows UI completed the operation.")
        : std::string("The default Windows UI was used, but the operation still failed: ") +
            (r2.error_message.empty() ? std::string("no details reported by Windows.") : r2.error_message);
#else
    return "Windows GUI handoff is not available on this platform.";
#endif
}

void MainViewModel::retry_failed_file_op_elevated() {
#if defined(_WIN32)
    const auto& fo = file_op_dialog_;
    if (fo.retry_sources.empty()) { overlay_ = ActiveOverlay::None; return; }
    // §9 (v0.0.6): serialize the failed operation to a one-shot temp spec and rerun it through an
    // ELEVATED helper (`expstrap.exe --file-op-elevated --spec=...`). The helper deletes the spec on
    // exit and applies the operation with plain filesystem calls (no shell COM in a headless admin
    // process). Elevated retries are NOT undoable — the undo stack cannot record another process.
    const std::wstring tmp_dir = [] {
        wchar_t buf[MAX_PATH + 1]{};
        const DWORD n = GetTempPathW(MAX_PATH, buf);
        return std::wstring(buf, n);
    }();
    wchar_t spec_name[64]{};
    _snwprintf(spec_name, 64, L"expstrap-elev-%lu-%llu.json",
               static_cast<unsigned long>(GetCurrentProcessId()),
               static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::wstring spec_path = tmp_dir + spec_name;

    core::JsonValue spec = core::JsonValue::Object{};
    spec["operation"] = fo.retry_op == "delete_permanent" ? "delete_permanent" : fo.retry_op;
    spec["destination"] = fo.retry_dest;
    core::JsonValue::Array sources;
    sources.reserve(fo.retry_sources.size());
    for (const auto& src : fo.retry_sources) sources.emplace_back(src);
    spec["sources"] = std::move(sources);

    const std::string to_write = spec.dump(0);
    {
        std::ofstream ofs(std::filesystem::path(spec_path), std::ios::binary | std::ios::trunc);
        if (!ofs) {
            settings_ui_.banner_note = "Could not write the elevation spec — retry cancelled.";
            return;
        }
        ofs << to_write;
    }

    const std::string exe_p = core::PathUtils::to_utf8(win::executable_directory() / "expstrap.exe");
    const std::wstring wexe = win::utf8_to_wide(exe_p);
    std::wstring params = L"--file-op-elevated --spec=\"";
    params += spec_path;
    params += L"\"";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask  = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd   = static_cast<HWND>(hwnd_);
    sei.lpVerb = L"runas";
    sei.lpFile = wexe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow  = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        std::error_code ec;
        std::filesystem::remove(spec_path, ec);
        file_op_dialog_.error_detail = "Elevation was declined — the operation was NOT retried. (UAC prompt cancelled or denied.)";
        settings_ui_.banner_note = file_op_dialog_.error_detail;
        return; // keep the dialog open so the user can try again
    }
    constexpr DWORD kElevTimeoutMs = 120000; // copying into admin-only locations can take a while
    const DWORD wrc = WaitForSingleObject(sei.hProcess, kElevTimeoutMs);
    if (wrc == WAIT_TIMEOUT) {
        // Helper still running: do NOT touch the destination from here (it owns the operation).
        CloseHandle(sei.hProcess);
        file_op_dialog_.error_detail = "The elevated operation is still running — it will finish on its own. Close this dialog and refresh when done.";
        return;
    }
    DWORD rc = 1;
    if (!GetExitCodeProcess(sei.hProcess, &rc)) rc = 1;
    CloseHandle(sei.hProcess);
    // Helper deletes the spec itself; remove here too in case it died before cleanup.
    {
        std::error_code ec;
        std::filesystem::remove(spec_path, ec);
    }
    if (rc == 0) {
        status_message_ = "Retried with administrator rights — completed.";
        overlay_ = ActiveOverlay::None;
    } else {
        file_op_dialog_.error_detail = "Elevated helper failed (code " + std::to_string(rc) +
                                       "). The operation may be partially applied — check the destination folder.";
        status_message_ = "Elevated retry failed";
    }
    refresh_current();
#endif
}

void MainViewModel::retry_failed_file_op() {
    if (file_op_dialog_.retry_sources.empty()) {
        overlay_ = ActiveOverlay::None;
        return;
    }
    core::FileOpResult res;
    if (file_op_dialog_.retry_op == "delete") {
        res = coordinator_.delete_items(file_op_dialog_.retry_sources, /*recycle_bin=*/true);
    } else if (file_op_dialog_.retry_op == "delete_permanent") {
        res = coordinator_.delete_items(file_op_dialog_.retry_sources, /*recycle_bin=*/false);
    } else if (file_op_dialog_.retry_op == "move" || file_op_dialog_.retry_is_move) {
        res = coordinator_.move_items(file_op_dialog_.retry_sources, file_op_dialog_.retry_dest, active_conflict_policy());
    } else {
        res = coordinator_.copy_items(file_op_dialog_.retry_sources, file_op_dialog_.retry_dest, active_conflict_policy());
    }
    if (res.success) {
        status_message_ = "Retry succeeded";
        overlay_ = ActiveOverlay::None;
    } else {
        file_op_dialog_.error_detail = res.error_message;
        status_message_ = "Retry failed: " + res.error_message;
    }
    refresh_current();
}

void MainViewModel::cmd_undo() {
    if (!coordinator_.can_undo()) {
        status_message_ = "Nothing to undo";
        return;
    }
    const auto res = coordinator_.undo();
    status_message_ = res.success ? "Undid last operation" : ("Undo failed: " + res.error_message);
    refresh_current();
}

void MainViewModel::cmd_redo() {
    if (!coordinator_.can_redo()) {
        status_message_ = "Nothing to redo";
        return;
    }
    const auto res = coordinator_.redo();
    status_message_ = res.success ? "Redid operation" : ("Redo failed: " + res.error_message);
    refresh_current();
}

void MainViewModel::cmd_compress_zip() {
    const auto sel = selected_paths();
    if (sel.empty()) return;
    std::vector<std::filesystem::path> inputs;
    for (const auto& s : sel) inputs.push_back(core::PathUtils::from_utf8(s));

    const std::string stem = core::PathUtils::to_utf8(core::PathUtils::from_utf8(sel.front()).stem());
    const std::filesystem::path out_zip = core::PathUtils::from_utf8(focused_pane().current_path) / core::PathUtils::from_utf8(stem + ".zip");
    std::string err;
    if (core::ZipArchive::compress_to_zip(inputs, out_zip, &err)) {
        status_message_ = "Created " + core::PathUtils::to_utf8(out_zip.filename());
        refresh_current();
    } else {
        status_message_ = "ZIP failed: " + err;
    }
}

void MainViewModel::cmd_extract_zip() {
    const auto sel = selected_paths();
    if (sel.empty()) return;
    const std::filesystem::path zip_p = core::PathUtils::from_utf8(sel.front());
    const std::filesystem::path dst_dir = core::PathUtils::from_utf8(focused_pane().current_path) / zip_p.stem();
    std::string err;
    if (core::ZipArchive::extract_zip(zip_p, dst_dir, &err)) {
        status_message_ = "Extracted to " + core::PathUtils::to_utf8(dst_dir.filename());
        refresh_current();
    } else {
        status_message_ = "Extract failed: " + err;
    }
}

void MainViewModel::cmd_copy_sha256() {
    const auto sel = selected_paths();
    if (sel.empty()) return;
    std::string hex, err;
    if (shell::Win32ShellFileOperation::compute_file_sha256(sel.front(), hex, &err)) {
        shell::Win32ShellFileOperation::clipboard_set_text(hwnd_, hex);
        status_message_ = "SHA-256 copied: " + hex.substr(0, 16) + "...";
    } else {
        status_message_ = "SHA-256 error: " + err;
    }
}

void MainViewModel::cmd_compute_all_checksums() {
    const auto sel = selected_paths();
    if (sel.empty()) return;
    const std::string target = sel.front();
    checksum_ui_.target_path = target;
    checksum_ui_.ready = false;
    std::thread([this, target]() {
        core::ChecksumSet hashes;
        const bool ok = core::DuplicateAndHashTools::compute_all_hashes(
            core::PathUtils::from_utf8(target), hashes,
            [this]() { return shutting_down_.load(); });
        if (ok) {
            checksum_ui_.hashes = hashes;
            checksum_ui_.ready = true;
            status_message_ = "Checksums computed for " + core::PathUtils::file_name(target);
        } else {
            status_message_ = "Checksum computation failed for " + core::PathUtils::file_name(target);
        }
        if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
    }).detach();
}

void MainViewModel::cmd_copy_path(bool with_quotes, bool name_only) {
    auto sel = selected_paths();
    if (sel.empty() && !focused_pane().is_home()) {
        sel.push_back(focused_pane().current_path);
    }
    if (sel.empty()) return;
    std::string joined;
    for (size_t i = 0; i < sel.size(); ++i) {
        if (i > 0) joined += "\r\n";
        const std::string token = name_only ? core::PathUtils::file_name(sel[i]) : sel[i];
        joined += with_quotes ? ("\"" + token + "\"") : token;
    }
    shell::Win32ShellFileOperation::clipboard_set_text(hwnd_, joined);
    status_message_ = "Copied path to clipboard";
}

void MainViewModel::cmd_open_properties() {
    overlay_ = ActiveOverlay::PropertiesDialog;
}

void MainViewModel::handle_dropped_files(const std::vector<std::string>& paths, std::string_view dest_folder, bool force_copy) {
    if (paths.empty() || dest_folder.empty()) return;
    drop_indicator_.active = false;
    const auto res = force_copy
        ? coordinator_.copy_items(paths, dest_folder, active_conflict_policy())
        : coordinator_.move_items(paths, dest_folder, active_conflict_policy());
    if (!res.success && !res.aborted) {
        file_op_dialog_.error_title = "Drop failed";
        file_op_dialog_.error_detail = res.error_message;
        file_op_dialog_.retry_sources = paths;
        file_op_dialog_.retry_dest = std::string(dest_folder);
        file_op_dialog_.retry_is_move = !force_copy;
        file_op_dialog_.retry_op = force_copy ? "copy" : "move";
        if (!res.produced_paths.empty()) {
            file_op_dialog_.error_detail += "\n\n" + std::to_string(res.produced_paths.size()) +
                " item(s) were already transferred before the failure; expstrap did not retry them automatically.";
        } else if (res.error_reason_unknown) {
            const std::string outcome = handoff_unknown_file_op_to_windows_gui();
            file_op_dialog_.error_title = "expstrap could not explain this failure";
            file_op_dialog_.error_detail = res.error_message +
                "\n\nexpstrap treats this operation as unstable here. " + outcome;
        }
        overlay_ = ActiveOverlay::FileOpErrorDialog;
    } else {
        status_message_ = "Dropped " + std::to_string(paths.size()) + " item(s) into " + core::PathUtils::file_name(dest_folder);
    }
    refresh_current();
}

void MainViewModel::run_search(std::string_view query_text) {
    cancel_search();
    TabState& pane = focused_pane();
    if (query_text.empty()) {
        pane.in_search_mode = false;
        pane.type_to_search_active = false;
        load_pane_directory(pane);
        return;
    }
    pane.in_search_mode    = true;
    pane.search_query_text = std::string(query_text);
    const std::string root_dir = pane.is_home()
        ? shell::ShellEnumerator::user_profile_directory()
        : pane.current_path;
    const core::SearchQuery parsed = core::SearchQuery::parse(query_text);
    const bool recursive = env_.settings().default_search_scope != "current";
    const bool allow_everything = env_.settings().use_everything_search;
    const bool allow_windows_idx = env_.settings().use_windows_search_index;
    const size_t max_results = static_cast<size_t>(std::max(50, env_.settings().search_max_results));

    search_cancel_.store(false);
    status_message_ = "Searching \"" + std::string(query_text) + "\"...";

    search_thread_ = std::thread([this, root_dir, parsed, recursive, allow_everything, allow_windows_idx, max_results]() {
        core::SearchTier tier = core::SearchTier::LiveWalk;
        double elapsed_ms = 0.0;
        auto found = shell::ShellEnumerator::search_three_tier(
            root_dir, recursive, parsed, search_cancel_,
            allow_everything, allow_windows_idx, &env_.search_index(),
            max_results, &tier, &elapsed_ms);
        if (search_cancel_.load()) return;

        {
            std::lock_guard<std::mutex> lk(search_mutex_);
            TabState& target = focused_pane();
            target.all_items = std::move(found);
            target.items = target.all_items;
            target.selected_indices.clear();
            target.last_search_tier = tier;
            target.last_search_ms = elapsed_ms;
            perf_metrics_.last_search_ms = elapsed_ms;
            status_message_ = std::to_string(target.items.size()) + " result(s) via " +
                              core::LocalSearchIndex::tier_badge_label(tier) +
                              " in " + std::to_string(static_cast<int>(elapsed_ms)) + " ms";
        }
        if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
    });
}

// §1 (v0.0.6): type-to-search now routes through the exact same three-tier recursive search as the
// Search box (same tiers, same settings (default_search_scope / Everything / Windows index), same
// result cap), so typing in a folder always matches what the search box would show — including
// subfolders. Cancelling the previous search per keystroke is built into run_search().
void MainViewModel::append_type_to_search_utf8(std::string_view utf8_chars) {
    if (!env_.settings().type_to_search) return;
    TabState& pane = focused_pane();
    if (pane.is_home()) return;
    // Space is Quick View / Info-pane (keybindings) territory — it never *starts* a search.
    // (Mid-query spaces are fine: "my docs" still works.)
    if (pane.search_query_text.empty() && utf8_chars == " ") return;
    const std::string query = pane.search_query_text + std::string(utf8_chars);
    if (query.empty()) return;
    pane.type_to_search_active = true;
    run_search(query);
    pane.type_to_search_active = true; // run_search() flips in_search_mode but not our flag
}

void MainViewModel::backspace_type_to_search() {
    TabState& pane = focused_pane();
    if (!pane.type_to_search_active) return;
    std::string q = pane.search_query_text;
    core::UnicodeText::pop_last_codepoint(q);
    if (q.empty()) {
        pane.type_to_search_active = false;
        run_search(""); // reloads the directory listing
        status_message_ = "Filter cleared";
        return;
    }
    run_search(q);
    pane.type_to_search_active = true;
}

void MainViewModel::clear_search_bar() {
    TabState& pane = focused_pane();
    pane.search_query_text.clear();
    pane.type_to_search_active = false;
    if (pane.in_search_mode) {
        run_search(""); // reloads the directory listing (items == all_items again)
        status_message_    = "Filter cleared";
    }
}

void MainViewModel::cancel_search() {
    search_cancel_.store(true);
    if (search_thread_.joinable()) {
        search_thread_.join();
    }
}

void MainViewModel::set_address_edit_mode(bool edit) {
    address_edit_mode_ = edit;
    if (edit) {
        const auto& cp = focused_pane().current_path;
        address_buffer_ = (cp == "shell:Home") ? "" : cp;
        update_autocomplete();
    }
}

void MainViewModel::update_autocomplete() {
    std::vector<std::string> fs_cands;
    const std::string expanded = core::PathUtils::expand_env_vars(address_buffer_);
    const std::string dir_part = (!expanded.empty() && expanded.back() == '\\')
        ? expanded
        : core::PathUtils::parent_path(expanded);
    if (!dir_part.empty() && dir_part.rfind("shell:", 0) != 0) {
        auto children = shell::ShellEnumerator::enumerate_directory(dir_part, false, false, nullptr);
        for (const auto& ch : children) {
            if (ch.is_directory) fs_cands.push_back(ch.full_path);
        }
    }
    autocomplete_items_ = core::PathUtils::suggest_completions(
        expanded.empty() ? address_buffer_ : expanded,
        fs_cands,
        env_.settings().recent_folders,
        10);
}

// §10 (v0.0.7): custom sidebar groups.
void MainViewModel::custom_group_add() {
    auto& groups = env_.settings().custom_sidebar_groups;
    core::CustomSidebarGroup g;
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch()).count();
    g.id = "cg-" + std::to_string(now) + "-" + std::to_string(groups.size() + 1);
    size_t n = 1;
    std::string base = "New Group";
    bool taken = true;
    while (taken) {
        taken = false;
        const std::string cand = base + " " + std::to_string(n);
        for (const auto& o : groups) if (o.title == cand) { taken = true; ++n; break; }
    }
    g.title = base + " " + std::to_string(n);
    g.icon = "folder";
    groups.push_back(std::move(g));
    env_.save_settings();
    rebuild_sidebar();
}

void MainViewModel::custom_group_rename(std::string_view id, std::string_view title) {
    const std::string t(title);
    if (t.empty()) return;
    for (auto& g : env_.settings().custom_sidebar_groups) {
        if (g.id == id) { g.title = t; env_.save_settings(); rebuild_sidebar(); return; }
    }
}

void MainViewModel::custom_group_cycle_icon(std::string_view id) {
    static const char* kIcons[] = {"folder", "drive", "home", "desktop", "download", "image", "music",
                                   "video",  "network", "gear", "pin", ""};
    for (auto& g : env_.settings().custom_sidebar_groups) {
        if (g.id != id) continue;
        const std::string cur = g.icon;
        size_t i = 0;
        for (; i < std::size(kIcons); ++i) if (cur == kIcons[i]) break;
        g.icon = kIcons[(i + 1) % std::size(kIcons)];
        env_.save_settings();
        rebuild_sidebar();
        return;
    }
}

void MainViewModel::custom_group_remove(std::string_view id) {
    auto& groups = env_.settings().custom_sidebar_groups;
    const auto it = std::remove_if(groups.begin(), groups.end(), [&](const core::CustomSidebarGroup& g) { return g.id == id; });
    if (it == groups.end()) return;
    groups.erase(it, groups.end());
    env_.save_settings();
    rebuild_sidebar();
}

void MainViewModel::custom_group_toggle_visible(std::string_view id) {
    for (auto& g : env_.settings().custom_sidebar_groups) {
        if (g.id == id) { g.visible = !g.visible; env_.save_settings(); rebuild_sidebar(); return; }
    }
}

void MainViewModel::custom_group_toggle_collapsed(std::string_view id) {
    for (auto& g : env_.settings().custom_sidebar_groups) {
        if (g.id == id) { g.collapsed = !g.collapsed; env_.save_settings(); rebuild_sidebar(); return; }
    }
}

void MainViewModel::custom_group_move(std::string_view id, int delta) {
    auto& groups = env_.settings().custom_sidebar_groups;
    const auto it = std::find_if(groups.begin(), groups.end(), [&](const core::CustomSidebarGroup& g) { return g.id == id; });
    if (it == groups.end()) return;
    const size_t idx = static_cast<size_t>(it - groups.begin());
    const int ni = std::clamp(static_cast<int>(idx) + delta, 0, static_cast<int>(groups.size()) - 1);
    if (static_cast<size_t>(ni) == idx) return;
    std::swap(groups[idx], groups[static_cast<size_t>(ni)]);
    env_.save_settings();
    rebuild_sidebar();
}

void MainViewModel::custom_group_add_path(std::string_view id, std::string_view path) {
    if (path.empty()) return;
    for (auto& g : env_.settings().custom_sidebar_groups) {
        if (g.id != id) continue;
        if (std::find(g.paths.begin(), g.paths.end(), std::string(path)) == g.paths.end()) {
            g.paths.emplace_back(path);
            env_.save_settings();
            rebuild_sidebar();
        }
        return;
    }
}

void MainViewModel::custom_group_remove_path(std::string_view id, size_t path_index) {
    for (auto& g : env_.settings().custom_sidebar_groups) {
        if (g.id != id) continue;
        if (path_index < g.paths.size()) {
            g.paths.erase(g.paths.begin() + static_cast<std::ptrdiff_t>(path_index));
            env_.save_settings();
            rebuild_sidebar();
        }
        return;
    }
}

void MainViewModel::custom_group_begin_edit(std::string_view id) {
    for (const auto& g : env_.settings().custom_sidebar_groups) {
        if (g.id == id) {
            custom_group_edit_id_ = g.id;
            custom_group_edit_buffer_ = g.title;
            return;
        }
    }
}

void MainViewModel::custom_group_end_edit(bool commit) {
    if (commit && !custom_group_edit_id_.empty()) {
        custom_group_rename(custom_group_edit_id_, custom_group_edit_buffer_);
    }
    custom_group_edit_id_.clear();
    custom_group_edit_buffer_.clear();
}

void MainViewModel::rebuild_sidebar() {
    sidebar_groups_.clear();
    const core::SidebarConfig& cfg = env_.sidebar();

    // §3.7: sidebar is driven by `sidebar.json` (user-customizable groups, collapse, pins).
    for (const auto& gspec : cfg.groups) {
        if (!gspec.visible) continue;
        // §3.7: the Appearance toggles are a hard override, even when sidebar.json enables a group
        if (gspec.id == "system"  && !env_.settings().show_sidebar_system) continue;
        if (gspec.id == "network" && !env_.settings().show_sidebar_network) continue;
        SidebarGroup grp{gspec.id, gspec.title, gspec.collapsed, "", {}};
        for (const auto& item : gspec.items) {
            if (!item.visible) continue;
            grp.nodes.push_back({item.label, item.icon, item.path, -1.0, "", item.color_hex});
        }
        // Dynamic drives group: populate with live mounted drives.
        if (gspec.is_dynamic_drives) {
            for (const auto& d : drives_) {
                const std::string sub = core::FileEntry::format_bytes(d.free_bytes) + " free of " +
                                        core::FileEntry::format_bytes(d.total_bytes);
                grp.nodes.push_back({d.label, d.is_network ? "network" : "drive", d.root_path, d.used_ratio(), sub, ""});
            }
        }
        // Dynamic network group: MTP devices + saved SFTP profiles.
        if (gspec.is_dynamic_network) {
            const auto mtp_devs = remote_vfs_.list_mtp_devices();
            for (const auto& md : mtp_devs) {
                grp.nodes.push_back({md.friendly_name, "drive", "mtp://" + md.device_id + "/", -1.0, md.manufacturer, ""});
            }
            for (const auto& sp : env_.sftp_profiles()) {
                grp.nodes.push_back({sp.label.empty() ? sp.host : sp.label, "network", sp.to_uri(), -1.0, sp.username + "@" + sp.host, ""});
            }
        }
        sidebar_groups_.push_back(std::move(grp));
    }

    // §10 (v0.0.7): user-created custom sidebar groups (settings.json) — appended after configured groups.
    for (const auto& cg : env_.settings().custom_sidebar_groups) {
        if (!cg.visible) continue;
        SidebarGroup grp{cg.id, cg.title, cg.collapsed, cg.icon, {}};
        for (const auto& p2 : cg.paths) {
            grp.nodes.push_back({core::PathUtils::file_name(p2).empty() ? p2 : core::PathUtils::file_name(p2),
                                 "folder", p2, -1.0, p2, ""});
        }
        sidebar_groups_.push_back(std::move(grp));
    }

    // Fallback: if sidebar.json has no groups (fresh install), build the classic layout.
    if (sidebar_groups_.empty()) {
        if (!env_.settings().pinned_folders.empty()) {
            SidebarGroup pin{"pinned", "Pinned", false, "", {}};
            for (const auto& pf : env_.settings().pinned_folders) {
                pin.nodes.push_back({core::PathUtils::file_name(pf), "pin", pf, -1.0, pf, ""});
            }
            sidebar_groups_.push_back(std::move(pin));
        }
        SidebarGroup qa{"quick_access", "Quick Access", false, "", {}};
        for (const auto& q : quick_links_) {
            if (q.target_path == "shell:NetworkPlacesFolder" || q.target_path == "shell:RecycleBinFolder") continue;
            qa.nodes.push_back({q.label, q.icon, q.target_path, -1.0, "", ""});
        }
        sidebar_groups_.push_back(std::move(qa));
        if (env_.settings().show_sidebar_system) {
            SidebarGroup drv{"drives", "Drives", false, "", {}};
            for (const auto& d : drives_) {
                const std::string sub = core::FileEntry::format_bytes(d.free_bytes) + " free of " +
                                        core::FileEntry::format_bytes(d.total_bytes);
                drv.nodes.push_back({d.label, d.is_network ? "network" : "drive", d.root_path, d.used_ratio(), sub, ""});
            }
            sidebar_groups_.push_back(std::move(drv));
        }
        if (env_.settings().show_sidebar_network) {
            SidebarGroup sys{"system", "System & Network", false, "", {
                {"Network",     "network", "shell:NetworkPlacesFolder", -1.0, "", ""},
                {"Recycle Bin", "trash",   "shell:RecycleBinFolder",    -1.0, "", ""}
            }};
            sidebar_groups_.push_back(std::move(sys));
        }
    }

    // §11: merge persisted collapse state onto whatever layout was built (fallback or configured),
    // so the chevron survives rebuilds triggered by any other button/refresh.
    for (auto& g : sidebar_groups_) {
        for (const auto& sg : env_.sidebar().groups) {
            if (sg.id == g.id) { g.collapsed = sg.collapsed; break; }
        }
    }
}

void MainViewModel::toggle_sidebar_group(size_t index) {
    if (index >= sidebar_groups_.size()) return;
    const std::string id = sidebar_groups_[index].id;
    if (id.rfind("cg-", 0) == 0) { custom_group_toggle_collapsed(id); return; }   // §10: collapse state lives in settings.json for custom groups
    sidebar_groups_[index].collapsed = !sidebar_groups_[index].collapsed;
    env_.sidebar().toggle_group_collapsed(id);
    env_.save_sidebar();
}

void MainViewModel::toggle_sidebar_visibility() {
    env_.settings().show_sidebar = !env_.settings().show_sidebar;
    env_.save_settings();
}

void MainViewModel::set_right_panel_visible(bool visible) {
    env_.settings().show_preview_pane = visible;
    env_.save_settings();
    refresh_preview();
}

void MainViewModel::open_archive_path(std::string_view archive_path) {
    const std::string vuri = core::archive::ArchiveVirtualFs::make_archive_uri(archive_path);
    if (vuri.empty()) {
        status_message_ = "Not a supported archive: " + std::string(archive_path);
        return;
    }
    new_tab(vuri);
}

void MainViewModel::toggle_right_panel() {
    set_right_panel_visible(!env_.settings().show_preview_pane);
}

#if !defined(EXPSTRAP_VERSION)
#define EXPSTRAP_VERSION "0.0.0"
#endif

void MainViewModel::start_update_check(bool user_initiated) {
    if (update_ui_.phase == UpdateUiState::Phase::Checking) return;
    if (update_ui_.phase == UpdateUiState::Phase::Downloading) return;
    update_ui_.check_started = true;
    update_ui_.phase = UpdateUiState::Phase::Checking;
    if (user_initiated) status_message_ = "Checking for updates...";
    if (light_repaint_cb_) light_repaint_cb_();

    const std::string channel = env_.settings().update_channel;   // "stable" | "prerelease"
    std::thread([this, user_initiated, channel]() {
        const shell::ReleaseInfo rel = shell::fetch_latest_release(EXPSTRAP_VERSION, channel);
        if (rel.fetched) {
            const int cmp = shell::compare_versions(rel.version, EXPSTRAP_VERSION);
            if (cmp > 0) {
                std::lock_guard<std::mutex> lk(search_mutex_);
                update_ui_.phase         = UpdateUiState::Phase::Available;
                update_ui_.latest_tag    = rel.tag;
                update_ui_.latest_version = rel.version;
                update_ui_.notes         = rel.notes;
                update_ui_.release_url   = rel.html_url.empty() ? std::string(shell::kReleasesPage) : rel.html_url;
                const char* arch =
#if defined(_M_ARM64) || defined(__aarch64__)
                    "win-arm64";
#else
                    "win-x64";
#endif
                if (const shell::ReleaseAsset* asset = shell::choose_portable_asset(rel, arch)) {
                    update_ui_.asset_url  = asset->url;
                    update_ui_.asset_name = asset->name;
                    update_ui_.asset_size = asset->size;
                }
                update_ui_.available_is_prerelease = rel.is_prerelease;
                status_message_ = "Update available: " + rel.tag;
                // One-time notification (skip when the user already dismissed this tag)
                if (env_.settings().update_snoozed_version != rel.tag) {
                    update_ui_.toast_text    = rel.is_prerelease ? ("Pre-release available: " + rel.tag) : ("Update available: " + rel.tag);
                    update_ui_.toast_visible = true;
                    update_ui_.toast_tag     = rel.tag;
                }
            } else {
                std::lock_guard<std::mutex> lk(search_mutex_);
                update_ui_.phase = UpdateUiState::Phase::UpToDate;
                update_ui_.available_is_prerelease = false;
                if (user_initiated) status_message_ = "expstrap is up to date (" EXPSTRAP_VERSION ").";
            }
        } else {
            std::lock_guard<std::mutex> lk(search_mutex_);
            update_ui_.phase = UpdateUiState::Phase::Failed;
            update_ui_.error = rel.error;
            if (user_initiated) status_message_ = "Update check failed: " + rel.error;
        }
        if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
    }).detach();
}

std::string MainViewModel::preview_text_selected_text() const {
    const auto& qv = preview_interaction_;
    const auto& lines = preview_.text_lines;
    if (qv.text_sel_anchor == SIZE_MAX || qv.text_sel_cursor == SIZE_MAX) return {};
    const size_t a = std::min(qv.text_sel_anchor, qv.text_sel_cursor);
    const size_t b = std::max(qv.text_sel_anchor, qv.text_sel_cursor);
    if (b <= a) return {};
    // Offsets match the renderer exactly: line i occupies [off, off + len), joined with single '\n'.
    std::string joined;
    joined.reserve(preview_.text_body.size() + lines.size());
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) joined += '\n';
        joined += lines[i];
    }
    if (a >= joined.size()) return {};
    return joined.substr(a, std::min(b, joined.size()) - a);
}

void MainViewModel::show_update_toast_for(const std::string& tag) {
    update_ui_.toast_visible = true;
    update_ui_.toast_text    = "Update available: " + tag;
    update_ui_.toast_tag     = tag;
    if (light_repaint_cb_) light_repaint_cb_();
}

void MainViewModel::dismiss_update_toast() {
    if (!update_ui_.toast_tag.empty()) {
        env_.settings().update_snoozed_version = update_ui_.toast_tag; // don't nag about the same version again
        env_.save_settings();
    }
    update_ui_.toast_visible = false;
    if (light_repaint_cb_) light_repaint_cb_();
}

void MainViewModel::start_update_download() {
    if (update_ui_.phase != UpdateUiState::Phase::Available || update_ui_.asset_url.empty()) return;
    update_ui_.phase    = UpdateUiState::Phase::Downloading;
    update_ui_.progress = 0.0f;
    if (light_repaint_cb_) light_repaint_cb_();

    const std::string url  = update_ui_.asset_url;
    const std::string name = update_ui_.asset_name;
    const int64_t size     = update_ui_.asset_size;
    std::thread([this, url, name, size]() {
        const auto dest = std::filesystem::temp_directory_path() / "expstrap-update" / name;
        std::string err;
        const bool ok = shell::download_file(url, dest, [this](float p) {
            update_ui_.progress = p;
            if (light_repaint_cb_) light_repaint_cb_();
        }, err, size);
        if (ok) {
            std::string updater_err;
            if (shell::launch_self_updater(dest, updater_err)) {
                update_ui_.phase = UpdateUiState::Phase::ReadyToRestart;
                status_message_  = "Update downloaded — restart to finish.";
            } else {
                update_ui_.phase = UpdateUiState::Phase::Failed;
                update_ui_.error = updater_err;
                status_message_  = "Could not launch updater: " + updater_err;
            }
        } else {
            update_ui_.phase = UpdateUiState::Phase::Failed;
            update_ui_.error = err;
            status_message_  = "Update download failed: " + err;
        }
        if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
    }).detach();
}

void MainViewModel::restart_to_apply_update() {
#if defined(_WIN32)
    if (hwnd_) PostMessageW(static_cast<HWND>(hwnd_), WM_CLOSE, 0, 0);
#endif
}

void MainViewModel::handle_spacebar_shortcut() {
    const std::string& action = env_.settings().spacebar_action;
    if (action == "off") return;
    // §17 (v0.0.7): the floating Quick View window is gone — the right-hand Info/Preview
    // panel IS the preview. Space toggles it (any legacy "quick-view" setting was folded in on load).
    toggle_right_panel();
}

void MainViewModel::clear_preview_override() {
    // No persistent override exists in 0.0.7 (windowed Quick View removed); kept as a no-op for API stability.
}

void MainViewModel::refresh_preview() {
    preview_target_path_.clear();
    if (!env_.settings().show_preview_pane) {
        preview_ = {};
        return;
    }
    try {
        const auto sel = selected_paths();
        if (sel.empty()) {
            const auto& pane = focused_pane();
            if (pane.is_home() || pane.current_path.rfind("shell:", 0) == 0 ||
                pane.current_path.find("://") != std::string::npos) {
                preview_ = {};
                return;
            }
            preview_ = core::PreviewInspector::inspect_path(core::PathUtils::from_utf8(pane.current_path));
            preview_target_path_ = pane.current_path;
            return;
        }

        const std::string& target = sel.front();
        preview_target_path_ = target;
        if (target.find("://") != std::string::npos) {
            preview_ = {};
            preview_.title = core::PathUtils::file_name(target);
            preview_.type  = core::PreviewType::BinarySummary;
            return;
        }
        const std::string ext = core::PathUtils::extension_lower(target);
        core::PreviewData plug_prev;
        if (plugin_host_.try_render_preview(target, ext, plug_prev)) {
            preview_ = std::move(plug_prev);
            return;
        }
        preview_ = core::PreviewInspector::inspect_path(core::PathUtils::from_utf8(target));
    } catch (const std::exception& ex) {
        preview_ = {};
        preview_.type = core::PreviewType::BinarySummary;
        preview_.subtitle = std::string("Preview skipped: ") + ex.what();
    } catch (...) {
        preview_ = {};
    }
}

core::MenuTargetContext MainViewModel::build_menu_context(bool force_background) const {
    core::MenuTargetContext ctx;
    const TabState& pane = focused_pane();
    ctx.current_dir = pane.is_home() ? shell::ShellEnumerator::user_profile_directory() : pane.current_path;

    if (force_background || pane.selected_indices.empty()) {
        ctx.kind = core::MenuSelectionKind::Background;
        return ctx;
    }

    ctx.selected_paths = selected_paths();
    bool all_files   = true;
    bool all_folders = true;
    for (size_t idx : pane.selected_indices) {
        if (idx < pane.items.size()) {
            if (pane.items[idx].is_directory) all_files = false;
            else all_folders = false;
        }
    }
    ctx.selected_all_files   = all_files;
    ctx.selected_all_folders = all_folders;

    if (ctx.selected_paths.size() == 1) {
        ctx.kind = all_folders ? core::MenuSelectionKind::SingleFolder : core::MenuSelectionKind::SingleFile;
    } else {
        ctx.kind = core::MenuSelectionKind::MultiSelection;
    }
    return ctx;
}

bool MainViewModel::expand_context_menu_submenu(const std::vector<size_t>& path) {
    std::vector<shell::UnifiedMenuItem>* items = &context_menu_model_.items;
    shell::UnifiedMenuItem* found = nullptr;
    for (size_t d = 0; d < path.size(); ++d) {
        if (path[d] >= items->size()) return false;
        found = &(*items)[path[d]];
        items = &found->children;
    }
    if (!found) return false;
    return menu_extractor_.expand_lazy_submenu(*found);
}

void MainViewModel::open_context_menu_at(int client_x, int client_y, bool background_only) {
    last_menu_ctx_ = build_menu_context(background_only);
    const auto plug_items = plugin_host_.query_menu_items(last_menu_ctx_, 15);
    // §5: build the menu from the ORIGINAL shell context menu (IContextMenu::QueryContextMenu,
    // exactly what Explorer shows — 7-Zip & co. included) harvested into our skinned popup.
    // Lazy submenu expansion on hover keeps it fast; built-ins/custom JSON items are appended.
    const bool pin_target_is_pinned =
        !last_menu_ctx_.selected_paths.empty() && env_.is_pinned(last_menu_ctx_.selected_paths.front());
    context_menu_model_ = menu_extractor_.build_menu(
        hwnd_,
        last_menu_ctx_,
        env_.context_menu(),
        env_.settings().enable_native_shell_menu,
        plug_items,
        pin_target_is_pinned);
    context_menu_x_    = client_x;
    context_menu_y_    = client_y;
    context_menu_open_ = true;

    perf_metrics_.last_menu_ms = context_menu_model_.extraction_time_ms;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "Context menu opened in %.2f ms (%zu items)%s",
                  context_menu_model_.extraction_time_ms, context_menu_model_.items.size(),
                  context_menu_model_.shell_verbs_pending ? " + shell verbs streaming..." : "");
    status_message_ = buf;
}

void MainViewModel::invoke_context_menu_entry(
    const shell::UnifiedMenuItem& entry,
    int screen_x,
    int screen_y) {
    context_menu_open_ = false;
    if (entry.disabled || entry.origin == shell::MenuEntryOrigin::Separator) return;

    if (entry.origin == shell::MenuEntryOrigin::NativeShellCom) {
        menu_extractor_.invoke_native_command(hwnd_, entry.native_cmd_offset, screen_x, screen_y);
        refresh_current();
        return;
    }

    if (entry.origin == shell::MenuEntryOrigin::PluginItem) {
        plugin_host_.invoke_menu_item(entry.plugin_id, entry.id, last_menu_ctx_);
        refresh_current();
        return;
    }

    if (entry.origin == shell::MenuEntryOrigin::CustomUserJson) {
        const auto inv = core::ContextMenuConfig::prepare_invocation(entry.custom_spec, last_menu_ctx_);
        if (inv.is_builtin_action) {
            if (inv.executable == "builtin:copy_sha256") cmd_copy_sha256();
            else if (inv.executable == "builtin:copy_path") cmd_copy_path(false, false);
            else if (inv.executable == "builtin:edit_menu") set_overlay(ActiveOverlay::ContextMenuEditor);
            return;
        }
        // §5: untrusted arbitrary commands require explicit user confirmation before execution.
        if (!inv.trusted) {
            untrusted_prompt_.item = entry.custom_spec;
            untrusted_prompt_.expanded = inv;
            overlay_ = ActiveOverlay::UntrustedCommandPrompt;
            return;
        }
        shell::ShellContextMenuExtractor::execute_shell_command(
            hwnd_, inv.executable, inv.arguments, inv.working_directory, inv.run_as_admin);
        return;
    }

    if (entry.origin == shell::MenuEntryOrigin::RegistryStaticVerb) {
        std::string cmd = entry.registry_command_template;
        const std::string target = last_menu_ctx_.selected_paths.empty()
            ? last_menu_ctx_.current_dir
            : last_menu_ctx_.selected_paths.front();
        size_t p1 = cmd.find("%1");
        if (p1 != std::string::npos) cmd.replace(p1, 2, target);
        size_t pv = cmd.find("%V");
        if (pv != std::string::npos) cmd.replace(pv, 2, target);
        shell::ShellContextMenuExtractor::execute_shell_command(hwnd_, "cmd.exe", "/c " + cmd, last_menu_ctx_.current_dir, false);
        return;
    }

    // BuiltInStandard actions
    if (entry.id == "std:open") {
        if (!focused_pane().selected_indices.empty()) activate_item(*focused_pane().selected_indices.begin(), false);
    } else if (entry.id == "std:open_new_tab") {
        if (!focused_pane().selected_indices.empty()) activate_item(*focused_pane().selected_indices.begin(), true);
    } else if (entry.id == "std:pin_quick") {
        if (!last_menu_ctx_.selected_paths.empty()) {
            env_.toggle_pinned_folder(last_menu_ctx_.selected_paths.front());
            rebuild_sidebar();
        }
    } else if (entry.id == "std:new_folder") cmd_new_folder();
    else if (entry.id == "std:new_file") cmd_new_file();
    else if (entry.id == "std:cut") cmd_copy_selection(true);
    else if (entry.id == "std:copy") cmd_copy_selection(false);
    else if (entry.id == "std:paste") cmd_paste();
    else if (entry.id == "std:zip") cmd_compress_zip();
    else if (entry.id == "std:unzip") cmd_extract_zip();
    else if (entry.id == "std:rename") begin_inline_rename();
    else if (entry.id == "std:delete") cmd_delete_selection(false);
    else if (entry.id == "std:refresh") refresh_current();
    else if (entry.id == "std:properties") cmd_open_properties();
    else if (entry.id == "std:quick_view") {
        if (!last_menu_ctx_.selected_paths.empty()) {
            show_preview_for_path(last_menu_ctx_.selected_paths.front());
        }
    } else if (entry.id == "std:multi_rename") open_multi_rename();
    else if (entry.id == "std:edit_context_menu") set_overlay(ActiveOverlay::ContextMenuEditor);
    else if (entry.id.rfind("std:tag:", 0) == 0) {
        // §4.10: color tag submenu (`std:tag:red` ... `std:tag:clear`).
        const std::string color = entry.id.substr(8);
        if (color == "clear") clear_tag_on_selection();
        else apply_tag_to_selection(color, "#" + color);
    }
}

void MainViewModel::confirm_untrusted_command(bool trust_permanently) {
    const auto inv = untrusted_prompt_.expanded;
    overlay_ = ActiveOverlay::None;
    if (trust_permanently && !untrusted_prompt_.item.id.empty()) {
        // Persist trust for this command id in contextmenu.json.
        for (auto& item : env_.context_menu().items) {
            if (item.id == untrusted_prompt_.item.id) {
                item.trusted = true;
                break;
            }
        }
        env_.save_context_menu();
    }
    shell::ShellContextMenuExtractor::execute_shell_command(
        hwnd_, inv.executable, inv.arguments, inv.working_directory, inv.run_as_admin);
}

void MainViewModel::reset_preview_interaction_for_target() {
    auto& st = preview_interaction_;
    st.image_zoom        = 1.0f;
    st.image_pan_x       = 0.0f;
    st.image_pan_y       = 0.0f;
    st.video_scrub_ratio = 0.0f;
    st.media_volume      = 0.85f;
    st.media_muted       = false;
    st.text_scroll_line  = 0;
    st.text_sel_anchor   = SIZE_MAX;
    st.text_sel_cursor   = SIZE_MAX;
}

void MainViewModel::show_preview_for_index(size_t index) {
    const TabState& pane = focused_pane();
    if (index >= pane.items.size()) return;
    std::string path = pane.items[index].full_path;
    if (core::archive::ArchiveVirtualFs::is_archive_uri(path)) {
        const auto parts = core::archive::ArchiveVirtualFs::parse_archive_uri(path);
        std::filesystem::path extracted;
        std::string err;
        if (parts.valid && core::archive::ArchiveVirtualFs::extract_single_entry_to_cache(
                core::PathUtils::from_utf8(parts.archive_path), parts.inner_dir, env_.cache_dir() / "archive", extracted, &err)) {
            path = core::PathUtils::to_utf8(extracted);
        }
    }
    show_preview_for_path(path);
}

void MainViewModel::show_preview_for_path(std::string_view file_path) {
    if (file_path.empty()) return;
    // Right-hand Info/Preview panel IS the preview now (floating Quick View removed in 0.0.7).
    reset_preview_interaction_for_target();
    set_right_panel_visible(true);
    preview_target_path_ = std::string(file_path);
    try {
        preview_ = core::PreviewInspector::inspect_path(core::PathUtils::from_utf8(std::string(file_path)));
    } catch (...) {
        preview_ = {};
    }
    status_message_ = "Preview: " + core::PathUtils::file_name(std::string(file_path));
}

void MainViewModel::open_multi_rename() {
    if (selected_paths().empty()) {
        status_message_ = "Select one or more items to Multi-Rename";
        return;
    }
    multi_rename_.spec = {};
    multi_rename_.spec.replace_template = "{name}";
    rebuild_multi_rename_plan();
    overlay_ = ActiveOverlay::MultiRenameDialog;
}

void MainViewModel::rebuild_multi_rename_plan() {
    std::vector<core::FileEntry> sel_entries;
    const TabState& pane = focused_pane();
    std::vector<size_t> idxs(pane.selected_indices.begin(), pane.selected_indices.end());
    std::sort(idxs.begin(), idxs.end());
    for (size_t i : idxs) {
        if (i < pane.items.size()) sel_entries.push_back(pane.items[i]);
    }
    multi_rename_.regex_error.clear();
    multi_rename_.plan = core::rename::MultiRenameEngine::compute_preview(
        sel_entries, multi_rename_.spec, {}, &multi_rename_.regex_error);
}

void MainViewModel::apply_multi_rename() {
    rebuild_multi_rename_plan();
    if (!multi_rename_.regex_error.empty()) return;
    core::rename::BatchRenameUndoEntry undo_rec;
    const auto res = core::rename::MultiRenameEngine::execute_batch(shell_ops_, multi_rename_.plan, &undo_rec);
    if (res.success) {
        if (!undo_rec.old_to_new_leaf_names.empty()) {
            coordinator_.push_batch_rename_undo(undo_rec.directory, undo_rec.old_to_new_leaf_names);
        }
        overlay_ = ActiveOverlay::None;
        status_message_ = "Multi-renamed " + std::to_string(undo_rec.old_to_new_leaf_names.size()) + " item(s) (Ctrl+Z to Undo)";
        refresh_current();
    } else {
        multi_rename_.regex_error = res.error_message;
    }
}

void MainViewModel::open_settings(size_t initial_section_idx) {
    settings_ui_.section_index = std::min<size_t>(11, initial_section_idx);
    settings_ui_.scroll_y = 0.0f;
    settings_ui_.search_query.clear();
    settings_ui_.open_choice_setting_id.clear();
    settings_ui_.editing_text_setting = false;
    settings_ui_.editing_setting_id.clear();
    settings_ui_.editing_buffer.clear();
    refresh_integration_status();
    overlay_ = ActiveOverlay::SettingsWindow;
}

void MainViewModel::sync_file_picker_interceptor() {
    // EXPERIMENTAL §5: no-op off Windows (stubs inside the interceptor).
    shell::FilePickerInterceptor::instance().sync_with_settings(
        env_.settings().replace_file_dialogs,
        env_.settings().file_dialog_scope);
}

void MainViewModel::sync_file_dialog_injection() {
    // EXPERIMENTAL §5 (Method 2): no-op off Windows; needs expstrap-fdt.dll next to the executable.
    const bool want = env_.settings().replace_file_dialogs_injection;
    if (!shell::FileDialogInjection::instance().sync_with_settings(want) && want) {
        const std::string why = shell::FileDialogInjection::instance().last_error();
        env_.logger().log("WARN", "FileDialogInjection", "Injection mode could not be enabled: " + why);
        if (overlay_ == ActiveOverlay::SettingsWindow) {
            settings_ui_.banner_note = "Injection mode could not be enabled: " + why;
        }
        // Reflect reality in the persisted setting (the hook is definitively not active).
        env_.settings().replace_file_dialogs_injection = false;
        env_.save_settings();
    }
}

void MainViewModel::apply_setting_mutation(std::string_view setting_id) {
    // §1.5: toggle/cycle the setting via the catalog, persist, and apply side effects.
    core::SettingsCatalog::cycle_or_toggle(env_.settings(), setting_id);
    env_.save_settings();
    apply_integration_setting_change(setting_id);
    // Live-apply appearance/behavior toggles that need no restart.
    if (setting_id == "appearance.icon_set" || setting_id == "appearance.theme" ||
        setting_id == "appearance.icon_recolor" || setting_id == "appearance.icon_color_src" ||
        setting_id == "appearance.icon_color_hex") {
        thumbnails_.advance_viewport_epoch();
    }
    if (setting_id == "fileops.use_windows_dialogs") {
        shell_ops_.set_use_windows_dialogs(env_.settings().use_windows_file_dialogs);
    }
    if (setting_id == "menu.native_shell") {
        menu_extractor_.prewarm_common_verbs_async();
    }
    if (setting_id == "integration.file_dialogs" || setting_id == "integration.file_dialog_scope") {
        // EXPERIMENTAL §5: start/stop the SetWinEventHook picker interceptor immediately.
        sync_file_picker_interceptor();
    }
    if (setting_id == "integration.file_dialogs_injection") {
        // EXPERIMENTAL §5 (Method 2): register/unregister the global WH_GETMESSAGE hook immediately.
        sync_file_dialog_injection();
    }
    if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
}

void MainViewModel::apply_setting_reset(std::string_view setting_id) {
    core::SettingsCatalog::reset_single_to_default(env_.settings(), setting_id);
    env_.save_settings();
    apply_integration_setting_change(setting_id);
    if (setting_id == "appearance.icon_set" || setting_id == "appearance.theme" ||
        setting_id == "appearance.icon_recolor" || setting_id == "appearance.icon_color_src" ||
        setting_id == "appearance.icon_color_hex") {
        thumbnails_.advance_viewport_epoch();
    }
    if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
}

void MainViewModel::apply_setting_value(std::string_view setting_id, std::string_view choice_value) {
    core::SettingsCatalog::set_value(env_.settings(), setting_id, choice_value);
    env_.save_settings();
    apply_integration_setting_change(setting_id);
    if (setting_id == "appearance.icon_set" || setting_id == "appearance.theme" || setting_id == "appearance.adaptive_preset" || setting_id == "appearance.adaptive_seed" ||
        setting_id == "appearance.icon_recolor" || setting_id == "appearance.icon_color_src" || setting_id == "appearance.icon_color_hex") {
        thumbnails_.advance_viewport_epoch();
    }
    if (setting_id == "fileops.use_windows_dialogs") {
        shell_ops_.set_use_windows_dialogs(env_.settings().use_windows_file_dialogs);
    }
    if (setting_id == "integration.file_dialogs" || setting_id == "integration.file_dialog_scope") {
        sync_file_picker_interceptor();
    }
    if (setting_id == "integration.file_dialogs_injection") {
        sync_file_dialog_injection();
    }
    if (setting_id == "appearance.sidebar_system" || setting_id == "appearance.sidebar_network" ||
        setting_id == "appearance.show_sidebar" || setting_id.rfind("appearance.sidebar_", 0) == 0) {
        // Rebuild so System/Drives & Network groups appear/disappear without a restart.
        rebuild_sidebar();
    }
    if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
}

void MainViewModel::refresh_integration_status() {
    const std::string exe_p = core::PathUtils::to_utf8(win::executable_directory() / "expstrap.exe");
    settings_ui_.integration_status = integration_mgr_.query_status(
        exe_p,
        env_.settings().intercept_win_e_hotkey,
        env_.settings().background_tray_mode);
    // Keep UI toggle flags synchronized with live Windows Registry state
    env_.settings().system_ifeo_redirect = settings_ui_.integration_status.system_wide_ifeo_active;
    if (settings_ui_.integration_status.win_e_clsid_active) {
        env_.settings().intercept_win_e_hotkey = true;
    }
    if (settings_ui_.integration_status.folder_double_click_active) {
        env_.settings().replace_folder_double_click = true;
    }
    if (settings_ui_.integration_status.folder_context_open_active) {
        env_.settings().add_folder_context_verb = true;
    }
}

void MainViewModel::toggle_win_e_override(bool enable) {
    const std::string exe_p = core::PathUtils::to_utf8(win::executable_directory() / "expstrap.exe");
    std::string err;
    if (integration_mgr_.apply_win_e_clsid_override(exe_p, enable, &err)) {
        env_.settings().intercept_win_e_hotkey = enable;
        settings_ui_.banner_note = enable
            ? "Win+E now opens expstrap natively (HKCU OpenNewWindow CLSID — works even when closed!)."
            : "Restored Win+E to Windows File Explorer.";
    } else {
        settings_ui_.banner_note = "Win+E error: " + err;
    }
    env_.save_settings();
    refresh_integration_status();
}

void MainViewModel::toggle_system_ifeo_redirect(bool enable) {
    const std::string exe_p = core::PathUtils::to_utf8(win::executable_directory() / "expstrap.exe");
    std::string err;
    // §13 (v0.0.7): query HKLM first (read-only, no admin needed) and short-circuit the no-op cases —
    // the UAC prompt now appears only when the registry state actually has to change. When an IFEO
    // value really exists, removing it still requires one consent: Windows keeps IFEO machine-wide.
    refresh_integration_status();
    const bool currently_active = settings_ui_.integration_status.system_wide_ifeo_active;
    if (enable == currently_active) {
        env_.settings().system_ifeo_redirect = currently_active;
        env_.save_settings();
        settings_ui_.banner_note = enable
            ? "explorer.exe IFEO redirect is already enabled."
            : "explorer.exe IFEO redirect is not active — nothing to remove.";
        return;
    }
    if (integration_mgr_.apply_system_wide_ifeo_redirect(exe_p, enable, &err)) {
        env_.settings().system_ifeo_redirect = enable;
        settings_ui_.banner_note = enable
            ? "Enabled explorer.exe -> expstrap (--ifeo-shim) redirect."
            : "Removed explorer.exe IFEO redirect.";
        env_.save_settings();
        refresh_integration_status();
        return;
    }

#if defined(_WIN32)
    // Prompt UAC elevation to run `expstrap.exe --apply-ifeo` or `--remove-ifeo`
    const std::wstring wexe = win::utf8_to_wide(exe_p);
    const wchar_t* wparam = enable ? L"--apply-ifeo" : L"--remove-ifeo";
    SHELLEXECUTEINFOW sei{};
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd         = static_cast<HWND>(hwnd_);
    sei.lpVerb       = L"runas";
    sei.lpFile       = wexe.c_str();
    sei.lpParameters = wparam;
    sei.nShow        = SW_HIDE;
    if (ShellExecuteExW(&sei) && sei.hProcess) {
        // §9 (v0.0.6): 5s was shorter than a typical UAC response time. On WAIT_TIMEOUT the helper
        // is still running (user is on the secure desktop) and the IFEO write has not happened yet —
        // re-reading the registry here stamped system_ifeo_redirect=false and persisted it, which is
        // exactly the "toggle reverts after UAC" bug. On timeout we now bail WITHOUT touching
        // settings or the registry, and the banner explains the pending state.
        constexpr DWORD kElevatedHelperTimeoutMs = 30000;
        const DWORD wrc = WaitForSingleObject(sei.hProcess, kElevatedHelperTimeoutMs);
        if (wrc == WAIT_TIMEOUT) {
            CloseHandle(sei.hProcess); // handle close does not kill the helper; it will finish on its own
            settings_ui_.banner_note = "Elevation is taking a while — the IFEO toggle will update once the helper finishes (reopen Integration to refresh).";
            return; // do NOT refresh/save: the registry write is still pending
        }
        if (wrc == WAIT_FAILED) {
            CloseHandle(sei.hProcess);
            settings_ui_.banner_note = "Could not wait for the elevation helper; IFEO state unknown (reopen Integration to re-check).";
            return;
        }
        DWORD rc = 1;
        if (!GetExitCodeProcess(sei.hProcess, &rc)) rc = 1;
        CloseHandle(sei.hProcess);
        // Helper finished: adopt the registry's actual state into settings (query = source of truth).
        refresh_integration_status();
        if (rc == 0) {
            settings_ui_.banner_note = enable
                ? "Enabled explorer.exe -> expstrap redirect (elevated)."
                : "Removed explorer.exe redirect (elevated).";
        } else {
            settings_ui_.banner_note = enable
                ? "Elevation helper failed — the IFEO redirect was NOT enabled."
                : "Elevation helper failed — the IFEO redirect was NOT removed.";
        }
        env_.save_settings();
        return;
    }
#endif
    refresh_integration_status();
    settings_ui_.banner_note = "Administrator privileges required to modify explorer.exe IFEO.";
    env_.save_settings(); // persist the registry-truth value (UAC declined) so the toggle doesn't flip on next launch
}

void MainViewModel::apply_integration_setting_change(std::string_view setting_id) {
    const std::string exe_p = core::PathUtils::to_utf8(win::executable_directory() / "expstrap.exe");
    auto& s = env_.settings();
    std::string err;
    if (setting_id == "integration.default_fm") {
        integration_mgr_.apply_per_user_registration(exe_p, s.replace_folder_double_click, s.add_folder_context_verb, &err);
        integration_mgr_.apply_win_e_clsid_override(exe_p, s.intercept_win_e_hotkey, &err);
        refresh_integration_status();
    } else if (setting_id == "integration.win_e") {
        toggle_win_e_override(s.intercept_win_e_hotkey);
    } else if (setting_id == "integration.double_click" || setting_id == "integration.context_verb") {
        integration_mgr_.apply_per_user_registration(exe_p, s.replace_folder_double_click, s.add_folder_context_verb, &err);
        s.default_file_manager_per_user = s.replace_folder_double_click && s.intercept_win_e_hotkey;
        refresh_integration_status();
    } else if (setting_id == "integration.system_ifeo") {
        toggle_system_ifeo_redirect(s.system_ifeo_redirect);
    } else if (setting_id == "integration.always_on_top") {
#if defined(_WIN32)
        if (hwnd_) {
            SetWindowPos(static_cast<HWND>(hwnd_),
                         s.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        }
#endif
    }
}

void MainViewModel::toggle_explorer_integration(bool enable) {
    const std::string exe_p = core::PathUtils::to_utf8(win::executable_directory() / "expstrap.exe");
    std::string err;
    if (enable) {
        const bool ok_dir = integration_mgr_.apply_per_user_registration(exe_p, true, true, &err);
        const bool ok_we  = integration_mgr_.apply_win_e_clsid_override(exe_p, true, &err);
        if (ok_dir && ok_we) {
            env_.settings().default_file_manager_per_user = true;
            env_.settings().replace_folder_double_click   = true;
            env_.settings().add_folder_context_verb       = true;
            env_.settings().intercept_win_e_hotkey        = true;
            settings_ui_.banner_note = "Replaced Win+E & Folder Open with expstrap (HKCU, no admin). Undo anytime in 1 click!";
        } else {
            settings_ui_.banner_note = "Integration error: " + err;
        }
    } else {
        integration_mgr_.restore_windows_defaults(&err);
        env_.settings().default_file_manager_per_user = false;
        env_.settings().replace_folder_double_click   = false;
        env_.settings().add_folder_context_verb       = false;
        env_.settings().intercept_win_e_hotkey        = false;
        settings_ui_.banner_note = "Disabled expstrap HKCU Explorer replacement.";
    }
    env_.save_settings();
    refresh_integration_status();
}

void MainViewModel::restore_windows_explorer_defaults() {
    std::string err;
    integration_mgr_.restore_windows_defaults(&err);
#if defined(_WIN32)
    if (settings_ui_.integration_status.system_wide_ifeo_active) {
        toggle_system_ifeo_redirect(false);
    }
#endif
    env_.settings().default_file_manager_per_user = false;
    env_.settings().replace_folder_double_click   = false;
    env_.settings().add_folder_context_verb       = false;
    env_.settings().intercept_win_e_hotkey        = false;
    env_.settings().background_tray_mode          = false;
    env_.settings().system_ifeo_redirect          = false;
    env_.settings().replace_file_dialogs          = false;  // §5 EXPERIMENTAL picker override disabled too
    env_.settings().replace_file_dialogs_injection = false;  // §5 EXPERIMENTAL injection hook disabled too
    env_.settings().file_dialog_scope             = "open-and-save";
    env_.save_settings();
    sync_file_picker_interceptor();                          // stop the Method 1 hook immediately
    shell::FileDialogInjection::instance().unregister_hook(); // stop the Method 2 hook immediately
    refresh_integration_status();
    settings_ui_.banner_note = "Restored 100% clean Windows File Explorer defaults (Win+E, Folders, and explorer.exe).";
    status_message_ = "Restored Windows File Explorer defaults";
}

void MainViewModel::open_duplicate_finder() {
    TabState& pane = focused_pane();
    duplicate_ui_.root_folder = pane.is_home()
        ? shell::ShellEnumerator::user_profile_directory()
        : pane.current_path;
    duplicate_ui_.groups.clear();
    duplicate_ui_.scanning = true;
    duplicate_ui_.scroll_y = 0.0f;
    overlay_ = ActiveOverlay::DuplicateFinderDialog;
    const std::string root = duplicate_ui_.root_folder;
    std::thread([this, root]() {
        auto groups = core::DuplicateAndHashTools::find_duplicates(
            core::PathUtils::from_utf8(root), true,
            [this]() { return shutting_down_.load(); });
        duplicate_ui_.groups = std::move(groups);
        duplicate_ui_.scanning = false;
        status_message_ = "Duplicate scan complete: " + std::to_string(duplicate_ui_.groups.size()) + " group(s)";
        if (light_repaint_cb_) light_repaint_cb_(); else if (repaint_cb_) repaint_cb_();
    }).detach();
}

namespace {

// ---------- HSV <-> RGB (for the Advanced / Adaptive Studio color picker) ----------
struct HsvColor { float h = 0.0f, s = 0.0f, v = 0.0f; };  // h in degrees 0..360, s/v in 0..1

HsvColor rgb_to_hsv(core::RgbaColor c) {
    const float r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    const float d = mx - mn;
    HsvColor out;
    out.v = mx;
    out.s = (mx <= 0.0f) ? 0.0f : d / mx;
    if (d <= 0.0f) { out.h = 0.0f; return out; }
    if (mx == r)      out.h = 60.0f * (std::fmod((g - b) / d, 6.0f));
    else if (mx == g) out.h = 60.0f * (((b - r) / d) + 2.0f);
    else              out.h = 60.0f * (((r - g) / d) + 4.0f);
    if (out.h < 0.0f) out.h += 360.0f;
    return out;
}

core::RgbaColor hsv_to_rgb(float h, float s, float v) {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    s = std::clamp(s, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);
    const float c = v * s;
    const float hp = h / 60.0f;
    const float x = c * (1.0f - std::fabs(std::fmod(hp, 2.0f) - 1.0f));
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (hp < 1.0f)      { r = c; g = x; }
    else if (hp < 2.0f) { r = x; g = c; }
    else if (hp < 3.0f) { g = c; b = x; }
    else if (hp < 4.0f) { g = x; b = c; }
    else if (hp < 5.0f) { r = x; b = c; }
    else                { r = c; b = x; }
    const float m = v - c;
    auto q = [m](float f) { return static_cast<uint8_t>(std::lround(std::clamp(f + m, 0.0f, 1.0f) * 255.0f)); };
    return core::RgbaColor{q(r), q(g), q(b), 255};
}

// Advanced-mode token table: label -> member pointer into ThemeColors. Order = display order.
struct ThemeTokenField {
    const char* label;
    core::RgbaColor core::ThemeColors::* field;
};
const ThemeTokenField kThemeTokenFields[] = {
    {"Background",      &core::ThemeColors::background},
    {"Surface",         &core::ThemeColors::surface},
    {"Surface (alt)",   &core::ThemeColors::surface_alt},
    {"Chrome / caption",&core::ThemeColors::chrome_bg},
    {"Chrome text",     &core::ThemeColors::chrome_text},
    {"Sidebar",         &core::ThemeColors::sidebar},
    {"Toolbar",         &core::ThemeColors::toolbar},
    {"Input field bg",  &core::ThemeColors::input_bg},
    {"Tab (active)",    &core::ThemeColors::tab_active},
    {"Tab (inactive)",  &core::ThemeColors::tab_inactive},
    {"Menu background", &core::ThemeColors::menu_bg},
    {"Menu hover",      &core::ThemeColors::menu_hover},
    {"Scrollbar",       &core::ThemeColors::scrollbar_thumb},
    {"Badge background",&core::ThemeColors::badge_bg},
    {"Tooltip",         &core::ThemeColors::tooltip_bg},
    {"Accent",          &core::ThemeColors::accent},
    {"Accent hover",    &core::ThemeColors::accent_hover},
    {"Selection bg",    &core::ThemeColors::selection_bg},
    {"Hover bg",        &core::ThemeColors::hover_bg},
    {"Text (primary)",  &core::ThemeColors::text_primary},
    {"Text (secondary)",&core::ThemeColors::text_secondary},
    {"Text (muted)",    &core::ThemeColors::text_muted},
    {"Border",          &core::ThemeColors::border},
    {"Warning",         &core::ThemeColors::warning},
    {"Danger",          &core::ThemeColors::danger},
    {"Success",         &core::ThemeColors::success},
};
constexpr size_t kThemeTokenCount = sizeof(kThemeTokenFields) / sizeof(kThemeTokenFields[0]);

std::string trim_copy(std::string v) {
    const size_t a = v.find_first_not_of(" \t\r\n");
    const size_t b = v.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : v.substr(a, b - a + 1);
}

std::string slugify_theme_id(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    bool dash = false;
    for (const unsigned char c : name) {
        char ch = static_cast<char>(std::tolower(c));
        if (std::isalnum(c) || c == '-') { out += ch; dash = false; }
        else if (!dash && !out.empty()) { out += '-'; dash = true; }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out;
}

bool id_is_builtin(std::string_view id) {
    for (const auto& t : core::ThemeDefinition::builtin_themes()) {
        if (t.id == id) return true;
    }
    return false;
}

} // namespace

const std::vector<ThemeTokenDisplay>& theme_token_table() {
    static std::vector<ThemeTokenDisplay> table = [] {
        std::vector<ThemeTokenDisplay> t;
        t.reserve(kThemeTokenCount);
        for (const auto& f : kThemeTokenFields) t.push_back({f.label});
        return t;
    }();
    return table;
}

std::string theme_token_hex(const core::ThemeDefinition& theme, size_t index) {
    if (index >= kThemeTokenCount) return {};
    return (theme.colors.*(kThemeTokenFields[index].field)).to_hex();
}

void MainViewModel::open_theme_editor(std::string_view base_id) {
    env_.reload_themes(); // pick up hand-edited files in the themes folder every time the editor opens
    auto& t = theme_editor_ui_;
    const auto& active = env_.active_theme();
    const core::ThemeDefinition* found = nullptr;
    for (const auto& cand : env_.themes()) {
        const bool match = base_id.empty() ? (cand.id == active.id) : (cand.id == base_id);
        if (match) { found = &cand; break; }
    }
    t.draft = found ? *found : active;
    t.advanced = false;
    t.name_editing = false;
    t.name_buffer = t.draft.name;
    t.seed_editing = false;
    t.seed_buffer = t.draft.colors.accent.to_hex();
    t.simple_variant = t.draft.is_dark ? "dark" : "light";
    t.focused_token = -1;
    t.editing_field = -1;
    t.token_hex_buffer.clear();
    t.rgb_buffer.clear();
    t.token_scroll = 0;
    t.advanced = false;
    t.adaptive = false;
    t.adaptive_seed_buffer = env_.settings().adaptive_seed_hex;
    t.adaptive_variant = env_.settings().adaptive_preset;
    // Seed the picker from the accent token so dragging feels alive immediately
    {
        const auto hsv = rgb_to_hsv(t.draft.colors.accent);
        t.picker_h = hsv.h; t.picker_s = hsv.s; t.picker_v = hsv.v;
    }
    t.status.clear();
    overlay_ = ActiveOverlay::ThemeEditor;
}

void MainViewModel::theme_editor_derive_simple() {
    auto& t = theme_editor_ui_;
    core::RgbaColor seed{217, 119, 6, 255};
    if (!core::RgbaColor::parse_hex(t.seed_buffer, seed)) {
        t.status = "Invalid seed color — use #RRGGBB (e.g. #3B82F6).";
        return;
    }
    const std::string name = trim_copy(t.name_buffer).empty() ? std::string("My Theme") : trim_copy(t.name_buffer);
    t.draft = core::ThemeDefinition::generate_adaptive_theme(seed, t.simple_variant, t.draft.id, name);
    t.seed_buffer = seed.to_hex();
    t.status = "Palette derived from " + seed.to_hex() + " (" + t.simple_variant + "). Fine-tune in Advanced, then Save.";
}

void MainViewModel::theme_editor_sync_token_buffers_(const core::RgbaColor& c) {
    auto& t = theme_editor_ui_;
    t.token_hex_buffer = c.to_hex();
    char rbuf[8], gbuf[8], bbuf[8];
    std::snprintf(rbuf, sizeof(rbuf), "%u", static_cast<unsigned>(c.r));
    std::snprintf(gbuf, sizeof(gbuf), "%u", static_cast<unsigned>(c.g));
    std::snprintf(bbuf, sizeof(bbuf), "%u", static_cast<unsigned>(c.b));
    t.rgb_buffer = (t.editing_field == 1) ? rbuf : (t.editing_field == 2) ? gbuf : (t.editing_field == 3) ? bbuf : t.rgb_buffer;
}

void MainViewModel::theme_editor_focus_tab(int tab) {
    auto& t = theme_editor_ui_;
    t.advanced = (tab == 1);
    t.adaptive = (tab == 2);
    t.name_editing = false;
    t.seed_editing = false;
    t.editing_field = -1;
    t.focused_token = -1;
    if (t.adaptive) {
        t.adaptive_seed_buffer = env_.settings().adaptive_seed_hex;
        t.adaptive_variant = env_.settings().adaptive_preset;
        t.token_hex_buffer = t.adaptive_seed_buffer;
        t.editing_field = 0;
        core::RgbaColor seed{217, 119, 6, 255};
        core::RgbaColor::parse_hex(t.adaptive_seed_buffer, seed);
        const auto hsv = rgb_to_hsv(seed);
        t.picker_h = hsv.h; t.picker_s = hsv.s; t.picker_v = hsv.v;
        // Start the draft from the live adaptive palette so edits default to it.
        t.draft = core::ThemeDefinition::generate_adaptive_theme(seed, t.adaptive_variant == "auto"
                     ? ( (env_.system_prefers_light() ? "light" : "dark") ) : t.adaptive_variant,
                     "adaptive", "Adaptive");
        t.status = "Pick any color — the app repaints live. Save when you like it.";
        return;
    }
    t.adaptive_seed_buffer = t.draft.colors.accent.to_hex();
}

void MainViewModel::theme_editor_sync_picker_from_target() {
    auto& t = theme_editor_ui_;
    core::RgbaColor c{217, 119, 6, 255};
    if (t.adaptive) {
        core::RgbaColor::parse_hex(t.adaptive_seed_buffer, c);
    } else if (t.focused_token >= 0 && static_cast<size_t>(t.focused_token) < kThemeTokenCount) {
        c = t.draft.colors.*(kThemeTokenFields[t.focused_token].field);
    } else {
        c = t.draft.colors.accent;
    }
    const auto hsv = rgb_to_hsv(c);
    t.picker_h = hsv.h; t.picker_s = hsv.s; t.picker_v = hsv.v;
    t.token_hex_buffer = c.to_hex();
    if (!t.adaptive) {
        if (t.editing_field >= 1 && t.editing_field <= 3) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "%u",
                          static_cast<unsigned>(t.editing_field == 1 ? c.r : (t.editing_field == 2 ? c.g : c.b)));
            t.rgb_buffer = buf;
        }
    }
}

std::string MainViewModel::theme_editor_channel(int channel) const {
    const auto& t = theme_editor_ui_;
    core::RgbaColor c{217, 119, 6, 255};
    if (t.adaptive) {
        core::RgbaColor::parse_hex(t.adaptive_seed_buffer, c);
    } else if (t.focused_token >= 0 && static_cast<size_t>(t.focused_token) < kThemeTokenCount) {
        c = t.draft.colors.*(kThemeTokenFields[t.focused_token].field);
    }
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%u",
                  static_cast<unsigned>(channel == 0 ? c.r : (channel == 1 ? c.g : c.b)));
    return buf;
}

void MainViewModel::theme_editor_apply_picker_hsv() {
    auto& t = theme_editor_ui_;
    const core::RgbaColor c = hsv_to_rgb(t.picker_h, t.picker_s, t.picker_v);
    if (t.adaptive) {
        t.adaptive_seed_buffer = c.to_hex();
        theme_editor_adaptive_regenerate();   // also syncs token_hex_buffer + picker
        return;
    }
    if (t.focused_token < 0 || static_cast<size_t>(t.focused_token) >= kThemeTokenCount) {
        t.status = "Select a token first, then drag the picker.";
        return;
    }
    t.draft.colors.*(kThemeTokenFields[t.focused_token].field) = c;
    theme_editor_sync_token_buffers_(c);
    t.status = std::string(kThemeTokenFields[t.focused_token].label) + " updated live.";
    // keep the seed field in Simple mode honest if accent is the edited token
    if (kThemeTokenFields[t.focused_token].field == &core::ThemeColors::accent) {
        t.seed_buffer = c.to_hex();
    }
}

void MainViewModel::theme_editor_apply_rgb_field() {
    auto& t = theme_editor_ui_;
    if (t.editing_field < 1 || t.editing_field > 3) return;
    const int channel = t.editing_field - 1;   // 0=R 1=G 2=B
    char* endp = nullptr;
    const long v = std::strtol(t.rgb_buffer.c_str(), &endp, 10);
    if (endp == t.rgb_buffer.c_str() || v < 0 || v > 255) {
        t.status = "Channel must be 0-255.";
        return;
    }
    if (t.adaptive) {
        // Adaptive Studio: the channel belongs to the SEED color.
        core::RgbaColor seed{217, 119, 6, 255};
        core::RgbaColor::parse_hex(t.adaptive_seed_buffer, seed);
        if (channel == 0) seed.r = static_cast<uint8_t>(v);
        else if (channel == 1) seed.g = static_cast<uint8_t>(v);
        else seed.b = static_cast<uint8_t>(v);
        seed.a = 255;
        t.adaptive_seed_buffer = seed.to_hex();
        const auto hsv = rgb_to_hsv(seed);
        t.picker_h = hsv.h; t.picker_s = hsv.s; t.picker_v = hsv.v;
        theme_editor_adaptive_regenerate();
        return;
    }
    if (t.focused_token < 0 || static_cast<size_t>(t.focused_token) >= kThemeTokenCount) return;
    auto c = t.draft.colors.*(kThemeTokenFields[t.focused_token].field);
    if (channel == 0) c.r = static_cast<uint8_t>(v);
    else if (channel == 1) c.g = static_cast<uint8_t>(v);
    else c.b = static_cast<uint8_t>(v);
    c.a = 255;
    t.draft.colors.*(kThemeTokenFields[t.focused_token].field) = c;
    const auto hsv = rgb_to_hsv(c);
    t.picker_h = hsv.h; t.picker_s = hsv.s; t.picker_v = hsv.v;
    t.token_hex_buffer = c.to_hex();
    t.status = std::string(kThemeTokenFields[t.focused_token].label) + " updated.";
}

void MainViewModel::theme_editor_adaptive_regenerate() {
    auto& t = theme_editor_ui_;
    core::RgbaColor seed{217, 119, 6, 255};
    if (!core::RgbaColor::parse_hex(t.adaptive_seed_buffer, seed)) {
        t.status = "Invalid seed color — use #RRGGBB (e.g. #3B82F6).";
        return;
    }
    std::string preset = t.adaptive_variant;
    if (preset == "auto") preset = env_.system_prefers_light() ? "light" : "dark";
    t.draft = core::ThemeDefinition::generate_adaptive_theme(seed, preset, "adaptive", "Adaptive");
    const auto hsv = rgb_to_hsv(seed);
    t.picker_h = hsv.h; t.picker_s = hsv.s; t.picker_v = hsv.v;
    t.adaptive_seed_buffer = seed.to_hex();
    t.token_hex_buffer = seed.to_hex();
    t.status = "Adaptive preview from " + seed.to_hex() + " (" + t.adaptive_variant + ") — unsaved. Save commits it.";
}

void MainViewModel::theme_editor_adaptive_save() {
    auto& t = theme_editor_ui_;
    core::RgbaColor seed{217, 119, 6, 255};
    if (!core::RgbaColor::parse_hex(t.adaptive_seed_buffer, seed)) {
        t.status = "Invalid seed color — use #RRGGBB.";
        return;
    }
    env_.settings().adaptive_seed_hex = seed.to_hex();
    env_.settings().adaptive_preset  = t.adaptive_variant;
    env_.settings().theme_id         = "adaptive";
    env_.save_settings();
    env_.refresh_active_theme();
    t.status = "Adaptive theme saved — the whole app will use " + seed.to_hex() + " on every run.";
    status_message_ = t.status;
}

void MainViewModel::theme_editor_apply_token_hex() {
    auto& t = theme_editor_ui_;
    if (t.adaptive) {
        std::string buf = t.token_hex_buffer;
        if (!buf.empty() && buf.front() != '#') buf = "#" + buf;
        core::RgbaColor parsed{217, 119, 6, 255};
        if (!core::RgbaColor::parse_hex(buf, parsed)) {
            t.status = "Invalid seed color — expected #RRGGBB.";
            return;
        }
        parsed.a = 255;
        t.adaptive_seed_buffer = parsed.to_hex();
        t.token_hex_buffer = parsed.to_hex();
        const auto hsv = rgb_to_hsv(parsed);
        t.picker_h = hsv.h; t.picker_s = hsv.s; t.picker_v = hsv.v;
        theme_editor_adaptive_regenerate();
        return;
    }
    if (t.focused_token < 0 || static_cast<size_t>(t.focused_token) >= kThemeTokenCount) return;
    core::RgbaColor parsed{0, 0, 0, 255};
    if (!core::RgbaColor::parse_hex(t.token_hex_buffer, parsed)) {
        t.status = std::string("Invalid hex for ") + kThemeTokenFields[t.focused_token].label + " — expected #RRGGBB.";
        return;
    }
    parsed.a = 255; // token alpha is 255 for all editable fields
    t.draft.colors.*(kThemeTokenFields[t.focused_token].field) = parsed;
    t.token_hex_buffer = parsed.to_hex();
    const auto hsv = rgb_to_hsv(parsed);
    t.picker_h = hsv.h; t.picker_s = hsv.s; t.picker_v = hsv.v;
    t.status = std::string(kThemeTokenFields[t.focused_token].label) + " updated.";
}

void MainViewModel::theme_editor_focus_token(int token_index) {
    auto& t = theme_editor_ui_;
    if (token_index < 0 || static_cast<size_t>(token_index) >= kThemeTokenCount) {
        t.focused_token = -1;
        t.token_hex_buffer.clear();
        return;
    }
    t.focused_token = token_index;
    t.editing_field = 0;   // hex field is the focused edit context by default
    t.token_hex_buffer = (t.draft.colors.*(kThemeTokenFields[token_index].field)).to_hex();
    t.name_editing = false;
    t.seed_editing = false;
    theme_editor_sync_picker_from_target();
}

void MainViewModel::theme_editor_save(bool apply) {
    auto& t = theme_editor_ui_;
    std::string name = trim_copy(t.name_buffer);
    if (name.empty()) name = trim_copy(t.draft.name);
    if (name.empty()) name = "My Theme";
    t.draft.name = name;
    // Never clobber a built-in theme id: derive a custom id from the name.
    if (t.draft.id.empty() || id_is_builtin(t.draft.id)) {
        std::string id = slugify_theme_id(name);
        if (id.empty()) id = "custom-theme";
        if (id_is_builtin(id)) id = "my-" + id;
        t.draft.id = id;
    }
    t.name_buffer = t.draft.name;
    env_.register_or_update_theme(t.draft, /*persist_to_disk=*/true);
    if (apply) {
        env_.set_active_theme(t.draft.id);
        env_.save_settings();
    }
    t.status = std::string("Saved \"") + t.draft.name + "\" to the themes folder" + (apply ? " and applied it." : ".");
    status_message_ = t.status;
}

void MainViewModel::theme_editor_refresh_themes() {
    env_.reload_themes();
    theme_editor_ui_.status = "Themes folder refreshed (" + std::to_string(env_.themes().size()) + " themes loaded).";
}

bool MainViewModel::is_any_text_input_focused() const noexcept {
    return address_edit_mode_ ||
           focused_pane().is_renaming ||
           focused_pane().type_to_search_active ||
           settings_ui_.editing_text_setting ||
           overlay_ == ActiveOverlay::CommandPalette ||
           (overlay_ == ActiveOverlay::ThemeEditor &&
            (theme_editor_ui_.name_editing || theme_editor_ui_.seed_editing || theme_editor_ui_.focused_token >= 0 ||
             theme_editor_ui_.editing_field >= 0));
}

std::vector<core::CommandItem> MainViewModel::collect_all_commands() const {
    std::vector<core::CommandItem> cmds = {
        {"nav:home",              "Go to Home Page",                  "Navigation", "Alt+Home"},
        {"nav:up",                "Go Up One Directory",              "Navigation", "Alt+Up"},
        {"nav:back",              "Navigate Back",                    "Navigation", "Alt+Left"},
        {"nav:forward",           "Navigate Forward",                 "Navigation", "Alt+Right"},
        {"nav:new_tab",           "Open New Tab",                     "Tabs",       "Ctrl+T"},
        {"nav:close_tab",         "Close Current Tab",                "Tabs",       "Ctrl+W"},
        {"nav:duplicate_tab",     "Duplicate Current Tab",            "Tabs",       "Ctrl+D"},
        {"nav:reopen_tab",        "Reopen Closed Tab",                "Tabs",       "Ctrl+Shift+T"},
        {"view:dual_pane",        "Toggle Dual-Pane Split View",      "View",       "F3"},
        {"view:focus_pane",       "Focus Other Dual-Pane Pane",       "View",       "F6"},
        {"view:preview_pane",     "Toggle Preview Pane",              "View",       "Alt+P"},
        {"view:sidebar",          "Toggle Left Sidebar",              "View",       "Ctrl+Shift+B"},
        {"view:details",          "Switch to Details View",           "View",       "Ctrl+Shift+1"},
        {"view:list",             "Switch to Compact List View",      "View",       "Ctrl+Shift+2"},
        {"view:grid",             "Switch to Grid Thumbnails View",   "View",       "Ctrl+Shift+3"},
        {"view:tiles",            "Switch to Tiles View",             "View",       "Ctrl+Shift+4"},
        {"view:hidden",           "Toggle Show Hidden Files",         "View",       "Ctrl+H"},
        {"view:always_on_top",    "Toggle Always on Top",             "Window",     "Ctrl+Shift+A"},
        {"view:folder_sizes",     "Toggle Folder Sizes View",         "View",       ""},
        {"view:perf",             "Open Performance & Diagnostics",   "View",       ""},
        {"win:new_window",        "Open New expstrap Window",         "Window",     "Ctrl+N"},
        {"file:new_folder",       "Create New Folder",                "File",       "Ctrl+Shift+N"},
        {"file:new_file",         "Create New Empty File",            "File",       ""},
        {"file:zip",              "Compress Selection to ZIP",        "File",       ""},
        {"file:unzip",            "Extract Selected ZIP Archive",     "File",       ""},
        {"file:sha256",           "Copy SHA-256 Checksum",            "File",       ""},
        {"file:checksums",        "Compute CRC32/MD5/SHA-256",        "File",       ""},
        {"file:copy_path",        "Copy Full Path",                   "File",       "Ctrl+Shift+C"},
        {"file:copy_quoted_path", "Copy Path with Quotes",            "File",       ""},
        {"file:multi_rename",     "Multi-Rename Selected Items...",   "File",       "Ctrl+Shift+R"},
        {"file:properties",       "Show Properties Dialog",           "File",       "Alt+Enter"},
        {"file:duplicates",       "Find Duplicate Files...",          "File",       ""},
        {"file:undo_history",     "Open Undo/Redo History",           "File",       ""},
        {"filter:all",            "Filter: Show All Items",           "Filter",     ""},
        {"filter:files",          "Filter: Files Only",               "Filter",     ""},
        {"filter:folders",        "Filter: Folders Only",             "Filter",     ""},
        {"filter:images",         "Filter: Images Only",              "Filter",     ""},
        {"filter:videos",         "Filter: Videos Only",              "Filter",     ""},
        {"filter:audio",          "Filter: Audio Only",               "Filter",     ""},
        {"filter:documents",      "Filter: Documents Only",           "Filter",     ""},
        {"filter:archives",       "Filter: Archives Only",            "Filter",     ""},
        {"tag:red",               "Tag Selection: Red",               "Tags",       ""},
        {"tag:orange",            "Tag Selection: Orange",            "Tags",       ""},
        {"tag:yellow",            "Tag Selection: Yellow",            "Tags",       ""},
        {"tag:green",             "Tag Selection: Green",             "Tags",       ""},
        {"tag:blue",              "Tag Selection: Blue",              "Tags",       ""},
        {"tag:purple",            "Tag Selection: Purple",            "Tags",       ""},
        {"tag:clear",             "Clear Tags on Selection",          "Tags",       ""},
        {"session:save",          "Save Current Session...",          "Sessions",   ""},
        {"session:open",          "Open Saved Session...",            "Sessions",   ""},
        {"settings:open",         "Open Settings Window",             "Settings",   "Ctrl+,"},
        {"settings:integration",  "Replace Windows Explorer (Win+E / explorer.exe)", "Settings", ""},
        {"customize:toggle",      "Toggle Customize Mode Overlay",    "Customize",  "Ctrl+Shift+M"},
        {"edit:context_menu",     "Open Context Menu Editor",         "Customize",  ""},
        {"edit:theme_editor",     "Open Live Theme Editor",           "Theme",      ""},
        {"setup:first_run",       "Re-open Quick Setup Overlay",      "Settings",   ""},
    };

    for (const auto& t : env_.themes()) {
        cmds.push_back({"theme:" + t.id, "Apply Theme: " + t.name, "Theme", ""});
    }
    for (const auto& c : env_.context_menu().items) {
        if (c.enabled) {
            cmds.push_back({"custom:" + c.id, c.label, "Context Menu", ""});
        }
    }
    for (auto& pc : plugin_host_.query_commands()) {
        cmds.push_back(std::move(pc));
    }
    return cmds;
}

void MainViewModel::set_overlay(ActiveOverlay ov) {
    overlay_ = ov;
    if (ov == ActiveOverlay::CommandPalette) {
        palette_query_.clear();
        palette_selected_ = 0;
        update_palette_results();
    } else if (ov == ActiveOverlay::PerformancePanel) {
        refresh_perf_metrics();
    }
}

void MainViewModel::refresh_perf_metrics() {
    perf_metrics_.open_tabs_count = tabs_.size();
    perf_metrics_.thumb_queue_depth = thumbnails_.pending_async_count();
    perf_metrics_.thumbs_decoded = thumbnails_.completed_async_count();
    perf_metrics_.worker_restarts = thumbnails_.worker_restart_count();
    perf_metrics_.indexed_files_count = env_.search_index().stats().indexed_entries;
    perf_metrics_.last_enum_ms = focused_pane().last_enum_ms;
    perf_metrics_.last_search_ms = focused_pane().last_search_ms;
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        perf_metrics_.working_set_bytes = pmc.WorkingSetSize;
    }
#endif
}

void MainViewModel::update_palette_results() {
    palette_results_ = core::FuzzyMatcher::filter_and_rank(palette_query_, collect_all_commands(), 25);
    if (palette_selected_ >= palette_results_.size()) {
        palette_selected_ = 0;
    }
}

void MainViewModel::execute_command_by_id(std::string_view cmd_id) {
    overlay_ = ActiveOverlay::None;

    if (cmd_id == "nav:home") go_home();
    else if (cmd_id == "nav:up") go_up();
    else if (cmd_id == "nav:back") go_back();
    else if (cmd_id == "nav:forward") go_forward();
    else if (cmd_id == "nav:new_tab") open_home_tab_singleton(); // Ctrl+T: single Home tab, never stack duplicates
    else if (cmd_id == "nav:close_tab") close_tab(active_tab_);
    else if (cmd_id == "nav:duplicate_tab") duplicate_tab(active_tab_);
    else if (cmd_id == "nav:reopen_tab" || cmd_id == "nav:reopen_closed_tab") reopen_closed_tab();
    else if (cmd_id == "view:toggle_sidebar") toggle_sidebar_visibility();
    else if (cmd_id == "view:toggle_info") handle_spacebar_shortcut(); // respects behavior.space_action (off/toggle-info)
    else if (cmd_id == "view:quick_view" || cmd_id == "file:quick_view") {
        // §17 (v0.0.7): kept as deprecated aliases — the floating Quick View window no longer exists;
        // both ids now just pin + open the right-hand Info/Preview panel.
        if (!focused_pane().selected_indices.empty()) {
            show_preview_for_index(*focused_pane().selected_indices.begin());
        } else {
            toggle_right_panel();
        }
    }
    else if (cmd_id == "view:customize_mode") toggle_customize_mode();
    else if (cmd_id == "edit:settings") open_settings(0);
    else if (cmd_id == "edit:multi_rename") open_multi_rename();
    else if (cmd_id == "edit:palette") { overlay_ = ActiveOverlay::CommandPalette; palette_query_.clear(); update_palette_results(); }
    else if (cmd_id == "view:dual_pane") toggle_dual_pane();
    else if (cmd_id == "view:focus_pane") { if (is_dual_pane()) set_right_pane_focused(!is_right_pane_focused()); }
    else if (cmd_id == "view:preview_pane") toggle_right_panel();
    else if (cmd_id == "view:sidebar") toggle_sidebar_visibility();
    else if (cmd_id == "view:details") { focused_pane().view_mode = core::ViewMode::Details; remember_current_folder_state(); }
    else if (cmd_id == "view:list")    { focused_pane().view_mode = core::ViewMode::List;    remember_current_folder_state(); }
    else if (cmd_id == "view:grid")    { focused_pane().view_mode = core::ViewMode::Grid;    remember_current_folder_state(); }
    else if (cmd_id == "view:tiles")   { focused_pane().view_mode = core::ViewMode::Tiles;   remember_current_folder_state(); }
    else if (cmd_id == "view:hidden") {
        env_.settings().show_hidden_files = !env_.settings().show_hidden_files;
        env_.save_settings();
        refresh_current();
    } else if (cmd_id == "view:always_on_top") {
        env_.settings().always_on_top = !env_.settings().always_on_top;
        env_.save_settings();
#if defined(_WIN32)
        if (hwnd_) {
            SetWindowPos(static_cast<HWND>(hwnd_),
                         env_.settings().always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        }
#endif
    } else if (cmd_id == "view:folder_sizes") toggle_folder_sizes_view();
    else if (cmd_id == "view:perf") set_overlay(ActiveOverlay::PerformancePanel);
    else if (cmd_id == "win:new_window") {
#if defined(_WIN32)
        wchar_t self_exe[4096]{};
        if (GetModuleFileNameW(nullptr, self_exe, 4096) > 0) {
            ShellExecuteW(nullptr, L"open", self_exe, nullptr, nullptr, SW_SHOWNORMAL);
        }
#endif
    } else if (cmd_id == "file:new_folder") cmd_new_folder();
    else if (cmd_id == "file:new_file") cmd_new_file();
    else if (cmd_id == "file:zip") cmd_compress_zip();
    else if (cmd_id == "file:unzip") cmd_extract_zip();
    else if (cmd_id == "file:sha256") cmd_copy_sha256();
    else if (cmd_id == "file:checksums") cmd_compute_all_checksums();
    else if (cmd_id == "file:copy_path") cmd_copy_path(false, false);
    else if (cmd_id == "file:copy_quoted_path") cmd_copy_path(true, false);
    else if (cmd_id == "file:multi_rename") open_multi_rename();
    else if (cmd_id == "view:toggle_info") handle_spacebar_shortcut(); // respects behavior.space_action (off/toggle-info)
    else if (cmd_id == "view:quick_view" || cmd_id == "file:quick_view") {
        // §17 (v0.0.7): kept as deprecated aliases — the floating Quick View window no longer exists;
        // both ids now just pin + open the right-hand Info/Preview panel.
        if (!focused_pane().selected_indices.empty()) {
            show_preview_for_index(*focused_pane().selected_indices.begin());
        } else {
            toggle_right_panel();
        }
    }
    else if (cmd_id == "file:properties") cmd_open_properties();
    else if (cmd_id == "file:duplicates") open_duplicate_finder();
    else if (cmd_id == "file:undo_history") set_overlay(ActiveOverlay::UndoHistoryDialog);
    else if (cmd_id.rfind("filter:", 0) == 0) set_active_filter(cmd_id.substr(7));
    else if (cmd_id.rfind("tag:", 0) == 0) {
        const std::string color(cmd_id.substr(4));
        if (color == "clear") clear_tag_on_selection();
        else apply_tag_to_selection(color, "#" + color);
    }
    else if (cmd_id == "session:save") set_overlay(ActiveOverlay::SessionsDialog);
    else if (cmd_id == "session:open") set_overlay(ActiveOverlay::SessionsDialog);
    else if (cmd_id == "settings:open") open_settings(0);
    else if (cmd_id == "settings:integration") open_settings(9);
    else if (cmd_id == "customize:toggle") toggle_customize_mode();
    else if (cmd_id == "edit:context_menu") set_overlay(ActiveOverlay::ContextMenuEditor);
    else if (cmd_id == "edit:theme_editor") set_overlay(ActiveOverlay::ThemeEditor);
    else if (cmd_id == "setup:first_run") set_overlay(ActiveOverlay::FirstRunSetup);
    else if (cmd_id.rfind("theme:", 0) == 0) {
        if (env_.set_active_theme(cmd_id.substr(6))) {
            env_.save_settings();
            status_message_ = "Switched theme to " + env_.active_theme().name;
        }
    } else if (cmd_id.rfind("custom:", 0) == 0) {
        const std::string cid(cmd_id.substr(7));
        for (const auto& item : env_.context_menu().items) {
            if (item.id == cid) {
                shell::UnifiedMenuItem u;
                u.origin = shell::MenuEntryOrigin::CustomUserJson;
                u.custom_spec = item;
                last_menu_ctx_ = build_menu_context(false);
                invoke_context_menu_entry(u, 0, 0);
                break;
            }
        }
    } else if (cmd_id.rfind("plugin:", 0) == 0) {
        plugin_host_.invoke_command(cmd_id, build_menu_context(false));
        refresh_current();
    }
}

void MainViewModel::set_status_message(std::string msg) {
    status_message_ = std::move(msg);
}

uint64_t MainViewModel::current_drive_free_bytes() const {
    const std::string& p = focused_pane().current_path;
    if (p.size() >= 2 && p[1] == ':') {
        for (const auto& d : drives_) {
            if (!d.root_path.empty() && d.root_path[0] == p[0]) return d.free_bytes;
        }
    }
    return drives_.empty() ? 0 : drives_.front().free_bytes;
}

void MainViewModel::persist_session() {
    services::SessionState s;
    for (const auto& t : tabs_) {
        s.tab_paths.push_back(t.current_path);
        core::SavedTabSpec spec;
        spec.path            = t.current_path;
        spec.custom_title    = t.custom_title;
        spec.group_name      = t.group_name;
        spec.group_color_hex = t.group_color_hex;
        spec.pinned          = t.pinned;
        spec.view_mode       = t.view_mode;
        spec.active_filter   = t.active_filter;
        s.rich_tabs.push_back(std::move(spec));
    }
    s.active_tab          = active_tab_;
    s.dual_pane           = dual_pane_;
    s.secondary_pane_path = secondary_pane_.current_path;
    env_.save_session(s);
    env_.save_settings();
    // §4.2: keep the auto-session snapshot in sync for crash recovery.
    core::NamedSession auto_sess;
    auto_sess.name            = "__auto__";
    auto_sess.dual_pane       = dual_pane_;
    auto_sess.secondary_path  = secondary_pane_.current_path;
    auto_sess.active_tab_index = static_cast<int>(active_tab_);
    auto_sess.tabs            = s.rich_tabs;
    env_.named_sessions().last_auto_session = auto_sess;
    env_.save_named_sessions();
}

} // namespace expstrap::vm
