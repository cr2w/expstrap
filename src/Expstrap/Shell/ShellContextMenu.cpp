#include "ShellContextMenu.hpp"
#include "WinUtils.hpp"
#include "Expstrap/Core/Crash/CrashGuard.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/PreviewDetector.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <thread>
#include <unordered_set>

#if defined(_WIN32)
  #include <shlobj.h>
  #include <shobjidl.h>
  #include <shlwapi.h>
  #include <shellapi.h>
#endif

namespace expstrap::shell {

namespace {

std::string lower_ascii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) {
        const char c = sv[i];
        out[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return out;
}

#if defined(_WIN32)
RgbaIconBitmap hbitmap_to_bgra(HBITMAP hbmp) {
    RgbaIconBitmap out;
    if (!hbmp) return out;
    BITMAP bm{};
    if (GetObjectW(hbmp, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return out;
    }
    const int w = bm.bmWidth;
    const int h = std::abs(bm.bmHeight);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = -h; // top-down
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    out.width  = w;
    out.height = h;
    out.bgra_pixels.resize(static_cast<size_t>(w * h * 4), 0);

    HDC hdc = GetDC(nullptr);
    if (GetDIBits(hdc, hbmp, 0, static_cast<UINT>(h), out.bgra_pixels.data(), &bi, DIB_RGB_COLORS) == 0) {
        out.bgra_pixels.clear();
        out.width = out.height = 0;
    } else {
        // Premultiply alpha (if all alpha bytes are 0 on legacy GDI bitmaps, promote non-black pixels to opaque)
        bool any_alpha = false;
        for (size_t i = 3; i < out.bgra_pixels.size(); i += 4) {
            if (out.bgra_pixels[i] != 0) { any_alpha = true; break; }
        }
        for (size_t i = 0; i < out.bgra_pixels.size(); i += 4) {
            if (!any_alpha) {
                if (out.bgra_pixels[i] || out.bgra_pixels[i + 1] || out.bgra_pixels[i + 2]) {
                    out.bgra_pixels[i + 3] = 255;
                }
            } else {
                const uint32_t a = out.bgra_pixels[i + 3];
                out.bgra_pixels[i + 0] = static_cast<uint8_t>((out.bgra_pixels[i + 0] * a) / 255u);
                out.bgra_pixels[i + 1] = static_cast<uint8_t>((out.bgra_pixels[i + 1] * a) / 255u);
                out.bgra_pixels[i + 2] = static_cast<uint8_t>((out.bgra_pixels[i + 2] * a) / 255u);
            }
        }
    }
    ReleaseDC(nullptr, hdc);
    return out;
}

void harvest_hmenu(
    HMENU hMenu,
    UINT id_first,
    IContextMenu2* cm2,
    IContextMenu3* cm3,
    std::vector<UnifiedMenuItem>& dest,
    int depth = 0,
    bool lazy_submenus = true) {
    if (!hMenu || depth > 5) return;

    // §2.1 & §2.6: Send WM_INITMENUPOPUP to IContextMenu3 / IContextMenu2 when expanding a submenu!
    if (depth > 0) {
        if (cm3) {
            LRESULT lr = 0;
            cm3->HandleMenuMsg2(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(hMenu), MAKELPARAM(0, FALSE), &lr);
        } else if (cm2) {
            cm2->HandleMenuMsg(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(hMenu), MAKELPARAM(0, FALSE));
        }
    }

    const int count = GetMenuItemCount(hMenu);
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        mii.fMask  = MIIM_FTYPE | MIIM_ID | MIIM_STATE | MIIM_STRING | MIIM_SUBMENU | MIIM_BITMAP;
        wchar_t label_buf[512]{};
        mii.dwTypeData = label_buf;
        mii.cch        = static_cast<UINT>(std::size(label_buf));

        if (!GetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &mii)) continue;

        if ((mii.fType & MFT_SEPARATOR) != 0) {
            if (!dest.empty() && dest.back().origin != MenuEntryOrigin::Separator) {
                UnifiedMenuItem sep;
                sep.origin = MenuEntryOrigin::Separator;
                dest.push_back(std::move(sep));
            }
            continue;
        }

        const std::string clean = ShellContextMenuExtractor::strip_mnemonics(win::wide_to_utf8(label_buf));
        if (clean.empty()) continue;

        UnifiedMenuItem item;
        item.origin            = MenuEntryOrigin::NativeShellCom;
        item.label             = clean;
        item.native_cmd_offset = (mii.wID >= id_first) ? (mii.wID - id_first) : 0;
        item.id                = "native_" + std::to_string(item.native_cmd_offset);
        item.is_default        = (mii.fState & MFS_DEFAULT) != 0;
        item.disabled          = (mii.fState & (MFS_DISABLED | MFS_GRAYED)) != 0;

        // Split embedded tab shortcut if present
        const size_t tab_pos = item.label.find('\t');
        if (tab_pos != std::string::npos) {
            item.shortcut_hint = item.label.substr(tab_pos + 1);
            item.label.resize(tab_pos);
        }

        if (mii.hbmpItem && mii.hbmpItem != HBMMENU_CALLBACK &&
            reinterpret_cast<uintptr_t>(mii.hbmpItem) > 16) {
            item.icon_bitmap = hbitmap_to_bgra(mii.hbmpItem);
        }

        if (mii.hSubMenu) {
            if (lazy_submenus && depth == 0) {
                // §2.1: Defer expensive dynamic 7-Zip/Git WM_INITMENUPOPUP submenu expansion until hover (<40 ms)!
                item.has_lazy_submenu = true;
                item.native_sub_hmenu = reinterpret_cast<uintptr_t>(mii.hSubMenu);
            } else {
                harvest_hmenu(mii.hSubMenu, id_first, cm2, cm3, item.children, depth + 1, false);
            }
        }
        dest.push_back(std::move(item));
    }
}
#endif

} // namespace

// ---------------------------------------------------------------------------
// Win32RegistryReader
// ---------------------------------------------------------------------------

std::vector<std::string> Win32RegistryReader::enum_subkeys(std::string_view key_path) const {
    std::vector<std::string> names;
#if defined(_WIN32)
    std::string rel(key_path);
    if (rel.rfind("HKCR\\", 0) == 0) rel = rel.substr(5);
    HKEY hKey = nullptr;
    const std::wstring wrel = win::utf8_to_wide(rel);
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, wrel.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return names;
    }
    wchar_t sub[256]{};
    for (DWORD idx = 0; idx < 256; ++idx) {
        DWORD len = static_cast<DWORD>(std::size(sub));
        if (RegEnumKeyExW(hKey, idx, sub, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            break;
        }
        names.push_back(win::wide_to_utf8(std::wstring_view(sub, len)));
    }
    RegCloseKey(hKey);
#else
    (void)key_path;
#endif
    return names;
}

std::string Win32RegistryReader::read_string(std::string_view key_path, std::string_view value_name) const {
#if defined(_WIN32)
    std::string rel(key_path);
    if (rel.rfind("HKCR\\", 0) == 0) rel = rel.substr(5);
    const std::wstring wrel = win::utf8_to_wide(rel);
    const std::wstring wval = win::utf8_to_wide(value_name);
    wchar_t buf[2048]{};
    DWORD cb = sizeof(buf);
    if (SHRegGetValueW(HKEY_CLASSES_ROOT, wrel.c_str(), value_name.empty() ? nullptr : wval.c_str(),
                       SRRF_RT_REG_SZ | SRRF_RT_REG_EXPAND_SZ, nullptr, buf, &cb) == ERROR_SUCCESS) {
        wchar_t indirect[512]{};
        if (buf[0] == L'@' && SUCCEEDED(SHLoadIndirectString(buf, indirect, static_cast<UINT>(std::size(indirect)), nullptr))) {
            return win::wide_to_utf8(indirect);
        }
        return win::wide_to_utf8(buf);
    }
#else
    (void)key_path; (void)value_name;
#endif
    return {};
}

// ---------------------------------------------------------------------------
// ShellContextMenuExtractor
// ---------------------------------------------------------------------------

struct ShellContextMenuExtractor::NativeSession {
#if defined(_WIN32)
    IContextMenu*  cm  = nullptr;
    IContextMenu2* cm2 = nullptr;
    IContextMenu3* cm3 = nullptr;
    HMENU          hmenu = nullptr;
    UINT           id_first = 1;

    ~NativeSession() {
        if (hmenu) DestroyMenu(hmenu);
        if (cm3) cm3->Release();
        if (cm2) cm2->Release();
        if (cm)  cm->Release();
    }
#endif
};

ShellContextMenuExtractor::ShellContextMenuExtractor()
    : verb_cache_(std::make_shared<std::pair<std::mutex, CachedVerbSet>>()) {}
ShellContextMenuExtractor::~ShellContextMenuExtractor() = default;

void ShellContextMenuExtractor::prewarm_common_verbs_async() {
    auto cache_ref = verb_cache_;
    std::thread([cache_ref]() {
        Win32RegistryReader reg;
        core::MenuTargetContext fctx;
        fctx.kind = core::MenuSelectionKind::SingleFile;
        fctx.selected_all_files = true;
        auto fv = extract_registry_verbs(fctx, reg);

        core::MenuTargetContext dctx;
        dctx.kind = core::MenuSelectionKind::SingleFolder;
        dctx.selected_all_folders = true;
        auto dv = extract_registry_verbs(dctx, reg);

        core::MenuTargetContext bctx;
        bctx.kind = core::MenuSelectionKind::Background;
        auto bv = extract_registry_verbs(bctx, reg);

        std::lock_guard<std::mutex> lk(cache_ref->first);
        cache_ref->second.file_verbs   = std::move(fv);
        cache_ref->second.folder_verbs = std::move(dv);
        cache_ref->second.bg_verbs     = std::move(bv);
        cache_ref->second.ready        = true;
    }).detach();
}

bool ShellContextMenuExtractor::expand_lazy_submenu(UnifiedMenuItem& parent_item) {
    if (!parent_item.has_lazy_submenu || parent_item.native_sub_hmenu == 0) return false;
#if defined(_WIN32)
    if (!active_session_ || !active_session_->cm) {
        parent_item.has_lazy_submenu = false;
        return false;
    }
    parent_item.children.clear();
    core::crash::SafeNative::try_invoke("ShellContextMenu:LazySubMenu", [&]() {
        harvest_hmenu(
            reinterpret_cast<HMENU>(parent_item.native_sub_hmenu),
            active_session_->id_first,
            active_session_->cm2,
            active_session_->cm3,
            parent_item.children,
            1,
            false);
    });
    parent_item.has_lazy_submenu = false;
    return !parent_item.children.empty();
#else
    parent_item.has_lazy_submenu = false;
    return false;
#endif
}

BuiltContextMenu ShellContextMenuExtractor::build_fast_first_paint_menu(
    const core::MenuTargetContext& ctx,
    const core::ContextMenuConfig& custom_cfg,
    bool include_native_shell_extensions,
    const std::vector<UnifiedMenuItem>& plugin_items) {
    // §2.1: Construct instant (< 5 ms) menu using built-in Explorer verbs + pre-warmed HKCR verbs + contextmenu.json + plugins!
    const auto t0 = std::chrono::steady_clock::now();
    BuiltContextMenu built = build_menu(nullptr, ctx, custom_cfg, false, plugin_items);
    if (include_native_shell_extensions && verb_cache_) {
        std::lock_guard<std::mutex> lk(verb_cache_->first);
        if (verb_cache_->second.ready) {
            const std::vector<UnifiedMenuItem>* cached = &verb_cache_->second.file_verbs;
            if (ctx.kind == core::MenuSelectionKind::Background) cached = &verb_cache_->second.bg_verbs;
            else if (ctx.kind == core::MenuSelectionKind::SingleFolder ||
                     (ctx.kind == core::MenuSelectionKind::MultiSelection && ctx.selected_all_folders)) {
                cached = &verb_cache_->second.folder_verbs;
            }
            if (!cached->empty()) {
                // Insert pre-cached static verbs right before custom/edit section
                size_t ins = built.items.size();
                if (ins > 0) --ins;
                UnifiedMenuItem sep;
                sep.origin = MenuEntryOrigin::Separator;
                built.items.insert(built.items.begin() + static_cast<ptrdiff_t>(ins++), std::move(sep));
                for (const auto& rv : *cached) {
                    built.items.insert(built.items.begin() + static_cast<ptrdiff_t>(ins++), rv);
                }
            }
        }
        built.shell_verbs_pending = true;
    }
    built.extraction_time_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    return built;
}

std::string ShellContextMenuExtractor::strip_mnemonics(std::string_view raw_label) {
    std::string out;
    out.reserve(raw_label.size());
    for (size_t i = 0; i < raw_label.size(); ++i) {
        if (raw_label[i] == '&') {
            if (i + 1 < raw_label.size() && raw_label[i + 1] == '&') {
                out.push_back('&');
                ++i;
                continue;
            }
            // Strip Windows/CJK parenthesized mnemonic suffix such as "(&O)"
            if (!out.empty() && out.back() == '(' && i + 2 < raw_label.size() && raw_label[i + 2] == ')') {
                out.pop_back();
                if (!out.empty() && out.back() == ' ') out.pop_back();
                i += 2;
                continue;
            }
            continue;
        }
        out.push_back(raw_label[i]);
    }
    return out;
}

std::vector<UnifiedMenuItem> ShellContextMenuExtractor::extract_registry_verbs(
    const core::MenuTargetContext& ctx,
    const IRegistryReader& reg) {
    std::vector<UnifiedMenuItem> out;
    std::vector<std::string> roots;

    if (ctx.kind == core::MenuSelectionKind::Background) {
        roots.push_back("HKCR\\Directory\\Background\\shell");
    } else if (ctx.kind == core::MenuSelectionKind::SingleFolder ||
               (ctx.kind == core::MenuSelectionKind::MultiSelection && ctx.selected_all_folders)) {
        roots.push_back("HKCR\\Directory\\shell");
        roots.push_back("HKCR\\Folder\\shell");
    } else {
        roots.push_back("HKCR\\*\\shell");
        if (!ctx.selected_paths.empty()) {
            const std::string ext = core::PathUtils::extension_lower(ctx.selected_paths.front());
            if (!ext.empty()) {
                roots.push_back("HKCR\\SystemFileAssociations\\" + ext + "\\shell");
                const std::string prog_id = reg.read_string("HKCR\\" + ext, "");
                if (!prog_id.empty()) {
                    roots.push_back("HKCR\\" + prog_id + "\\shell");
                }
            }
        }
    }

    std::unordered_set<std::string> seen_verbs;

    auto read_verb_tree = [&](const std::string& shell_root, auto& self_ref, int depth) -> std::vector<UnifiedMenuItem> {
        std::vector<UnifiedMenuItem> branch;
        if (depth > 2) return branch;
        for (const auto& verb_key : reg.enum_subkeys(shell_root)) {
            const std::string full_verb_key = shell_root + "\\" + verb_key;
            // Skip LegacyDisable entries
            if (!reg.read_string(full_verb_key, "LegacyDisable").empty()) continue;

            std::string label = reg.read_string(full_verb_key, "MUIVerb");
            if (label.empty()) label = reg.read_string(full_verb_key, "");
            if (label.empty()) label = verb_key;
            label = strip_mnemonics(label);

            const std::string ext_sub = reg.read_string(full_verb_key, "ExtendedSubCommandsKey");
            const std::string cmd_str = reg.read_string(full_verb_key + "\\command", "");
            const std::string delegate_exec = reg.read_string(full_verb_key + "\\command", "DelegateExecute");

            if (cmd_str.empty() && delegate_exec.empty() && ext_sub.empty()) {
                continue;
            }

            if (depth == 0 && !seen_verbs.insert(lower_ascii(verb_key)).second) {
                continue;
            }

            UnifiedMenuItem item;
            item.origin = MenuEntryOrigin::RegistryStaticVerb;
            item.id     = "reg_" + verb_key;
            item.label  = label;
            item.registry_command_template = cmd_str;
            item.icon_glyph = reg.read_string(full_verb_key, "Icon");

            if (!ext_sub.empty()) {
                item.children = self_ref("HKCR\\" + ext_sub + "\\shell", self_ref, depth + 1);
            }
            branch.push_back(std::move(item));
        }
        return branch;
    };

    for (const auto& r : roots) {
        auto items = read_verb_tree(r, read_verb_tree, 0);
        for (auto& it : items) out.push_back(std::move(it));
    }
    return out;
}

BuiltContextMenu ShellContextMenuExtractor::build_menu(
    void* owner_hwnd,
    const core::MenuTargetContext& ctx,
    const core::ContextMenuConfig& custom_cfg,
    bool include_native_shell_extensions,
    const std::vector<UnifiedMenuItem>& plugin_items,
    bool pin_target_is_pinned) {
    const auto t0 = std::chrono::steady_clock::now();
    BuiltContextMenu built;
    active_session_.reset();

    auto append_sep = [&]() {
        if (!built.items.empty() && built.items.back().origin != MenuEntryOrigin::Separator) {
            UnifiedMenuItem sep;
            sep.origin = MenuEntryOrigin::Separator;
            built.items.push_back(std::move(sep));
        }
    };

    // -----------------------------------------------------------------------
    // Layer A: Real Windows Shell Context Menu (`IContextMenu`) or Standard + Registry Fallback
    // -----------------------------------------------------------------------
    bool extracted_com_menu = false;
#if defined(_WIN32)
    // §0.3 (v0.0.6): native shell menus are used for scripts too — Explorer treats .bat/.cmd/.ps1
    // as code, not fragile text, and that's where "Run as administrator" / 7-Zip come from.
    // (SafeNative::try_invoke still contains any misbehaving extension.)
    const bool is_text_target = false;

    if (include_native_shell_extensions && !is_text_target) {
        auto sess = std::make_unique<NativeSession>();
        core::crash::SafeNative::try_invoke("ShellContextMenu:QueryContextMenu", [&]() {
            if (ctx.kind == core::MenuSelectionKind::Background && !ctx.current_dir.empty() &&
                ctx.current_dir.rfind("shell:", 0) != 0 && ctx.current_dir.find("://") == std::string::npos) {
                PIDLIST_ABSOLUTE dir_pidl = nullptr;
                const std::wstring wdir = win::utf8_to_wide(core::PathUtils::normalize_windows_path(ctx.current_dir));
                if (SUCCEEDED(SHParseDisplayName(wdir.c_str(), nullptr, &dir_pidl, 0, nullptr)) && dir_pidl) {
                    IShellFolder* folder = nullptr;
                    if (SUCCEEDED(SHBindToObject(nullptr, dir_pidl, nullptr, IID_PPV_ARGS(&folder))) && folder) {
                        if (SUCCEEDED(folder->CreateViewObject(static_cast<HWND>(owner_hwnd), IID_PPV_ARGS(&sess->cm))) && sess->cm) {
                            sess->cm->QueryInterface(IID_PPV_ARGS(&sess->cm2));
                            sess->cm->QueryInterface(IID_PPV_ARGS(&sess->cm3));
                            sess->hmenu = CreatePopupMenu();
                            if (SUCCEEDED(sess->cm->QueryContextMenu(sess->hmenu, 0, sess->id_first, 0x7FFF, CMF_NORMAL | CMF_EXPLORE))) {
                                harvest_hmenu(sess->hmenu, sess->id_first, sess->cm2, sess->cm3, built.items);
                                extracted_com_menu = !built.items.empty();
                            }
                        }
                        folder->Release();
                    }
                    ILFree(dir_pidl);
                }
            } else if (!ctx.selected_paths.empty() && ctx.selected_paths.front().find("://") == std::string::npos) {
                // Bind parent folder + child PIDL array via IShellFolder::GetUIObjectOf -> IContextMenu
                const std::string first_norm = core::PathUtils::normalize_windows_path(ctx.selected_paths.front());
                PIDLIST_ABSOLUTE first_pidl = nullptr;
                const std::wstring wfirst = win::utf8_to_wide(first_norm);
                if (SUCCEEDED(SHParseDisplayName(wfirst.c_str(), nullptr, &first_pidl, 0, nullptr)) && first_pidl) {
                    IShellFolder* parent_folder = nullptr;
                    PCUITEMID_CHILD first_child = nullptr;
                    if (SUCCEEDED(SHBindToParent(first_pidl, IID_PPV_ARGS(&parent_folder), &first_child)) && parent_folder) {
                        std::vector<PIDLIST_ABSOLUTE> full_pidls;
                        std::vector<PCUITEMID_CHILD> child_pidls;
                        full_pidls.push_back(first_pidl);
                        child_pidls.push_back(first_child);

                        for (size_t i = 1; i < ctx.selected_paths.size(); ++i) {
                            PIDLIST_ABSOLUTE p = nullptr;
                            const std::wstring wp = win::utf8_to_wide(core::PathUtils::normalize_windows_path(ctx.selected_paths[i]));
                            if (SUCCEEDED(SHParseDisplayName(wp.c_str(), nullptr, &p, 0, nullptr)) && p) {
                                full_pidls.push_back(p);
                                child_pidls.push_back(ILFindLastID(p));
                            }
                        }

                        if (SUCCEEDED(parent_folder->GetUIObjectOf(
                                static_cast<HWND>(owner_hwnd),
                                static_cast<UINT>(child_pidls.size()),
                                child_pidls.data(),
                                IID_IContextMenu,
                                nullptr,
                                reinterpret_cast<void**>(&sess->cm))) && sess->cm) {
                            sess->cm->QueryInterface(IID_PPV_ARGS(&sess->cm2));
                            sess->cm->QueryInterface(IID_PPV_ARGS(&sess->cm3));
                            sess->hmenu = CreatePopupMenu();
                            if (SUCCEEDED(sess->cm->QueryContextMenu(
                                    sess->hmenu, 0, sess->id_first, 0x7FFF,
                                    CMF_NORMAL | CMF_EXPLORE | CMF_CANRENAME))) {
                                harvest_hmenu(sess->hmenu, sess->id_first, sess->cm2, sess->cm3, built.items);
                                extracted_com_menu = !built.items.empty();
                            }
                        }
                        parent_folder->Release();
                        for (size_t i = 1; i < full_pidls.size(); ++i) ILFree(full_pidls[i]);
                    }
                    ILFree(first_pidl);
                }
            }
        });

        if (extracted_com_menu) {
            active_session_ = std::move(sess);
        }
    }
#else
    (void)owner_hwnd;
#endif

    if (!extracted_com_menu) {
        // Fast built-in Explorer-equivalent actions + HKCR static verbs fallback
        auto add_std = [&](const char* id, const char* label, const char* sc, const char* icon, bool def = false) {
            UnifiedMenuItem it;
            it.id = id;
            it.label = label;
            it.shortcut_hint = sc;
            it.icon_glyph = icon;
            it.origin = MenuEntryOrigin::BuiltInStandard;
            it.is_default = def;
            built.items.push_back(std::move(it));
        };

        if (ctx.kind == core::MenuSelectionKind::Background) {
            add_std("std:new_folder", "New Folder", "Ctrl+Shift+N", "folder-plus");
            add_std("std:new_file",   "New Text File", "", "file-plus");
            append_sep();
            add_std("std:paste",      "Paste", "Ctrl+V", "paste");
            add_std("std:refresh",    "Refresh", "F5", "refresh");
            add_std("std:properties", "Properties", "Alt+Enter", "info");
        } else {
            add_std("std:open",       "Open", "Enter", "open", true);
            if (ctx.kind == core::MenuSelectionKind::SingleFolder) {
                add_std("std:open_new_tab", "Open in New Tab", "Ctrl+Enter", "tab");
                add_std("std:pin_quick",    pin_target_is_pinned ? "Unpin from Quick Access" : "Pin to Quick Access", "", "pin");
            }
            append_sep();
            add_std("std:cut",        "Cut", "Ctrl+X", "cut");
            add_std("std:copy",       "Copy", "Ctrl+C", "copy");
            add_std("std:paste",      "Paste", "Ctrl+V", "paste");
            append_sep();
            add_std("std:zip",        "Compress to ZIP...", "", "zip");
            if (ctx.kind == core::MenuSelectionKind::SingleFile &&
                core::PathUtils::extension_lower(ctx.selected_paths.front()) == ".zip") {
                add_std("std:unzip",  "Extract All...", "", "unzip");
            }
            add_std("std:rename",     "Rename", "F2", "edit");
            add_std("std:delete",     "Delete", "Del", "trash");
            add_std("std:properties", "Properties", "Alt+Enter", "info");
        }

        if (include_native_shell_extensions) {
            Win32RegistryReader reg;
            auto reg_verbs = extract_registry_verbs(ctx, reg);
            if (!reg_verbs.empty()) {
                append_sep();
                for (auto& rv : reg_verbs) built.items.push_back(std::move(rv));
            }
        }
    } else {
        // Even when native IContextMenu succeeded, offer quick "Open in New Tab" + "Pin to Quick Access" for folders
        if (ctx.kind == core::MenuSelectionKind::SingleFolder) {
            UnifiedMenuItem pin_item;
            pin_item.id = "std:pin_quick";
            pin_item.label = pin_target_is_pinned ? "Unpin from Quick Access" : "Pin to Quick Access";
            pin_item.shortcut_hint = "";
            pin_item.icon_glyph = "pin";
            pin_item.origin = MenuEntryOrigin::BuiltInStandard;
            built.items.insert(built.items.begin(), pin_item);
            UnifiedMenuItem open_tab;
            open_tab.id = "std:open_new_tab";
            open_tab.label = "Open in New Tab";
            open_tab.shortcut_hint = "Ctrl+Enter";
            open_tab.icon_glyph = "tab";
            open_tab.origin = MenuEntryOrigin::BuiltInStandard;
            built.items.insert(built.items.begin(), std::move(open_tab));
        }
    }

    // -----------------------------------------------------------------------
    // Layer B: expstrap custom user items (`contextmenu.json`) + plugins
    // -----------------------------------------------------------------------
    auto bin_exists = [](std::string_view p) -> bool {
        const std::string expanded = core::PathUtils::expand_env_vars(p);
        std::error_code ec;
        return std::filesystem::exists(core::PathUtils::from_utf8(expanded), ec);
    };

    auto convert_custom_recursive = [&](const core::CustomMenuItem& citem, auto& self_ref, int depth) -> UnifiedMenuItem {
        UnifiedMenuItem u;
        u.id          = "custom:" + citem.id;
        u.label       = citem.label;
        u.icon_glyph  = citem.icon;
        u.origin      = MenuEntryOrigin::CustomUserJson;
        u.custom_spec = citem;
        if (depth < 8) {
            for (const auto& sub : citem.items) {
                if (!sub.matches(ctx, bin_exists)) continue;
                u.children.push_back(self_ref(sub, self_ref, depth + 1));
                if (sub.separator_after) {
                    UnifiedMenuItem sep;
                    sep.origin = MenuEntryOrigin::Separator;
                    u.children.push_back(std::move(sep));
                }
            }
            while (!u.children.empty() && u.children.back().origin == MenuEntryOrigin::Separator) {
                u.children.pop_back();
            }
        }
        return u;
    };

    // Add "Preview in Info Panel" + "Multi-Rename..." built-in actions on file/folder context menus!
    if (ctx.kind != core::MenuSelectionKind::Background) {
        UnifiedMenuItem qv;
        qv.id = "std:quick_view";
        qv.label = "Preview in Info Panel";
        qv.shortcut_hint = "Space";
        qv.icon_glyph = "eye";
        qv.origin = MenuEntryOrigin::BuiltInStandard;
        built.items.insert(built.items.begin() + 1, std::move(qv));

        if (ctx.selected_paths.size() >= 1) {
            UnifiedMenuItem mr;
            mr.id = "std:multi_rename";
            mr.label = "Multi-Rename...";
            mr.shortcut_hint = "Ctrl+Shift+R";
            mr.icon_glyph = "edit";
            mr.origin = MenuEntryOrigin::BuiltInStandard;
            built.items.push_back(std::move(mr));

            // §4.10 Color Tag / Label submenu + §3.5 Per-Folder Icon Tint override
            UnifiedMenuItem tag_sub;
            tag_sub.id         = "std:tag_submenu";
            tag_sub.label      = "Tag / Color Label";
            tag_sub.icon_glyph = "tag";
            tag_sub.origin     = MenuEntryOrigin::BuiltInStandard;
            const struct { const char* id; const char* lbl; } kTagItems[] = {
                {"std:tag:red",    "Red  —  Urgent"},
                {"std:tag:orange", "Orange  —  Active"},
                {"std:tag:yellow", "Yellow  —  Review"},
                {"std:tag:green",  "Green  —  Done"},
                {"std:tag:blue",   "Blue  —  Work"},
                {"std:tag:purple", "Purple  —  Archive"},
                {"std:tag:clear",  "Clear Tag"},
            };
            for (const auto& ti : kTagItems) {
                UnifiedMenuItem tc;
                tc.id     = ti.id;
                tc.label  = ti.lbl;
                tc.origin = MenuEntryOrigin::BuiltInStandard;
                tag_sub.children.push_back(std::move(tc));
            }
            built.items.push_back(std::move(tag_sub));
        }
    }

    bool added_custom_header = false;
    for (const auto& citem : custom_cfg.items) {
        if (!citem.matches(ctx, bin_exists)) continue;
        if (!added_custom_header) {
            append_sep();
            added_custom_header = true;
        }
        built.items.push_back(convert_custom_recursive(citem, convert_custom_recursive, 0));
        if (citem.separator_after) append_sep();
    }

    if (!plugin_items.empty()) {
        append_sep();
        for (const auto& pi : plugin_items) {
            built.items.push_back(pi);
        }
    }

    append_sep();
    {
        UnifiedMenuItem edit_item;
        edit_item.id            = "std:edit_context_menu";
        edit_item.label         = "Edit Context Menu...";
        edit_item.icon_glyph    = "settings";
        edit_item.origin        = MenuEntryOrigin::BuiltInStandard;
        built.items.push_back(std::move(edit_item));
    }

    // Trim trailing separator if any
    while (!built.items.empty() && built.items.back().origin == MenuEntryOrigin::Separator) {
        built.items.pop_back();
    }

    built.extraction_time_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    return built;
}

bool ShellContextMenuExtractor::invoke_native_command(
    void* owner_hwnd,
    uint32_t cmd_offset,
    int screen_x,
    int screen_y) {
#if defined(_WIN32)
    if (!active_session_ || !active_session_->cm) return false;
    bool invoked = false;
    core::crash::SafeNative::try_invoke("ShellContextMenu:InvokeCommand", [&]() {
        CMINVOKECOMMANDINFOEX ici{};
        ici.cbSize   = sizeof(ici);
        ici.fMask    = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
        ici.hwnd     = static_cast<HWND>(owner_hwnd);
        ici.lpVerb   = MAKEINTRESOURCEA(cmd_offset);
        ici.lpVerbW  = MAKEINTRESOURCEW(cmd_offset);
        ici.nShow    = SW_SHOWNORMAL;
        ici.ptInvoke = POINT{screen_x, screen_y};
        invoked = SUCCEEDED(active_session_->cm->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&ici)));
    });
    return invoked;
#else
    (void)owner_hwnd; (void)cmd_offset; (void)screen_x; (void)screen_y;
    return false;
#endif
}

bool ShellContextMenuExtractor::execute_shell_command(
    void* owner_hwnd,
    std::string_view executable,
    std::string_view arguments,
    std::string_view working_dir,
    bool run_as_admin) {
#if defined(_WIN32)
    const std::wstring wexe  = win::utf8_to_wide(executable);
    const std::wstring wargs = win::utf8_to_wide(arguments);
    const std::wstring wdir  = win::utf8_to_wide(working_dir);

    bool ok = false;
    core::crash::SafeNative::try_invoke("ShellExecuteExW", [&]() {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize       = sizeof(sei);
        // §0.3 CRITICAL: Do NOT pass SEE_MASK_INVOKEIDLIST; use SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI
        // so Windows uses verb association lookup without instantiating broken third-party IContextMenu handlers in-process!
        sei.fMask        = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        sei.hwnd         = static_cast<HWND>(owner_hwnd);
        sei.lpVerb       = run_as_admin ? L"runas" : L"open";
        sei.lpFile       = wexe.c_str();
        sei.lpParameters = wargs.empty() ? nullptr : wargs.c_str();
        sei.lpDirectory  = wdir.empty() ? nullptr : wdir.c_str();
        sei.nShow        = SW_SHOWNORMAL;
        ok = (ShellExecuteExW(&sei) != FALSE);
    });
    return ok;
#else
    (void)owner_hwnd; (void)executable; (void)arguments; (void)working_dir; (void)run_as_admin;
    return false;
#endif
}

} // namespace expstrap::shell
