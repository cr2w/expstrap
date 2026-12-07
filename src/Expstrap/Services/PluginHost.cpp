#include "PluginHost.hpp"
#include "../Shell/WinUtils.hpp"
#include "../Shell/ShellFileOperations.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <chrono>
#include <fstream>
#include <future>
#include <sstream>

#if !defined(_WIN32)
  #include <dlfcn.h>
#endif

namespace expstrap::services {

namespace {

uint32_t to_abi_flags(const core::MenuTargetContext& ctx) noexcept {
    switch (ctx.kind) {
        case core::MenuSelectionKind::Background: return EXPSTRAP_TARGET_BACKGROUND;
        case core::MenuSelectionKind::SingleFile: return EXPSTRAP_TARGET_FILE;
        case core::MenuSelectionKind::SingleFolder: return EXPSTRAP_TARGET_FOLDER;
        case core::MenuSelectionKind::MultiSelection: {
            uint32_t f = EXPSTRAP_TARGET_MULTI;
            if (ctx.selected_all_files) f |= EXPSTRAP_TARGET_FILE;
            if (ctx.selected_all_folders) f |= EXPSTRAP_TARGET_FOLDER;
            return f;
        }
    }
    return EXPSTRAP_TARGET_NONE;
}

} // namespace

PluginHost::PluginHost(PortableEnvironment& env) : env_(env) {
    host_api_.struct_size         = sizeof(ExpstrapHostApi);
    host_api_.abi_version         = EXPSTRAP_PLUGIN_ABI_VERSION;
    host_api_.host_handle         = this;
    host_api_.log                 = &PluginHost::host_log;
    host_api_.register_theme_json = &PluginHost::host_register_theme;
    host_api_.navigate_to         = &PluginHost::host_navigate;
    host_api_.set_clipboard_text  = &PluginHost::host_set_clipboard;
}

PluginHost::~PluginHost() {
    unload_all();
}

void PluginHost::set_callbacks(NavigateCallback on_nav, ClipboardCallback on_clip) {
    on_navigate_  = std::move(on_nav);
    on_clipboard_ = std::move(on_clip);
}

void PluginHost::host_log(void* handle, ExpstrapLogLevel level, const char* plugin_id, const char* msg) {
    auto* self = static_cast<PluginHost*>(handle);
    if (!self) return;
    const char* lvl = "INFO";
    if (level == EXPSTRAP_LOG_TRACE) lvl = "TRACE";
    else if (level == EXPSTRAP_LOG_WARN) lvl = "WARN";
    else if (level == EXPSTRAP_LOG_ERROR) lvl = "ERROR";
    self->env_.logger().log(lvl, plugin_id ? plugin_id : "plugin", msg ? msg : "");
}

int32_t PluginHost::host_register_theme(void* handle, const char* plugin_id, const char* theme_json) {
    auto* self = static_cast<PluginHost*>(handle);
    if (!self || !theme_json) return -1;
    core::ThemeDefinition td;
    std::string err;
    if (!core::ThemeDefinition::from_json_string(theme_json, td, &err)) {
        self->env_.logger().log("WARN", plugin_id ? plugin_id : "plugin", "Invalid plugin theme JSON: " + err);
        return -1;
    }
    self->env_.register_or_update_theme(td, false);
    return 0;
}

int32_t PluginHost::host_navigate(void* handle, const char* utf8_path) {
    auto* self = static_cast<PluginHost*>(handle);
    if (!self || !utf8_path || !self->on_navigate_) return -1;
    self->on_navigate_(utf8_path);
    return 0;
}

int32_t PluginHost::host_set_clipboard(void* handle, const char* utf8_text) {
    auto* self = static_cast<PluginHost*>(handle);
    if (!self || !utf8_text || !self->on_clipboard_) return -1;
    self->on_clipboard_(utf8_text);
    return 0;
}

void PluginHost::load_all() {
    pending_approvals_.clear();
    if (!env_.settings().plugins_enabled) {
        env_.logger().log("INFO", "PluginHost", "Plugins are disabled (plugins.enabled = false); skipping scan.");
        return;
    }

    // §5 supply-chain guard: only load assemblies whose SHA-256 the user explicitly
    // approved (or when plugin developer mode is enabled for local ABI experiments).
    const bool dev_mode = env_.settings().plugin_developer_mode;
    const auto& approved = env_.settings().approved_plugin_hashes;

    std::error_code ec;
    if (!std::filesystem::exists(env_.plugins_dir(), ec)) return;

    for (const auto& subdir : std::filesystem::directory_iterator(env_.plugins_dir(), ec)) {
        if (!subdir.is_directory(ec)) continue;
        const auto manifest_path = subdir.path() / "plugin.json";
        if (!std::filesystem::exists(manifest_path, ec)) continue;

        std::ifstream ifs(manifest_path, std::ios::binary);
        std::ostringstream oss;
        oss << ifs.rdbuf();
        core::JsonValue manifest;
        if (!core::JsonValue::parse(oss.str(), manifest) || !manifest.is_object()) {
            env_.logger().log("WARN", "PluginHost", "Malformed plugin.json in " + core::PathUtils::to_utf8(subdir.path()));
            continue;
        }
        if (!manifest.get_bool("enabled", true)) continue;

        const std::string entry_dll = manifest.get_string("assembly", manifest.get_string("entry"));
        if (entry_dll.empty()) continue;

        const auto dll_full = subdir.path() / core::PathUtils::from_utf8(entry_dll);
        if (!std::filesystem::exists(dll_full, ec)) continue;

        const std::string manifest_id = manifest.get_string("id", core::PathUtils::to_utf8(subdir.path().filename()));

        // --- SHA-256 allowlist gate (§5) -------------------------------------
        std::string assembly_sha256;
        const bool hash_ok = shell::Win32ShellFileOperation::compute_file_sha256(
            core::PathUtils::to_utf8(dll_full), assembly_sha256);
        if (!hash_ok) {
            env_.logger().log("ERROR", "PluginHost",
                "Failed to hash plugin assembly " + core::PathUtils::to_utf8(dll_full) + " — refusing to load.");
            PendingPluginApproval blocked;
            blocked.plugin_id  = manifest_id;
            blocked.plugin_dir = core::PathUtils::to_utf8(subdir.path());
            blocked.assembly   = entry_dll;
            blocked.reason     = "assembly could not be hashed";
            pending_approvals_.push_back(std::move(blocked));
            continue;
        }
        bool approved_found = false;
        if (const auto it = approved.find(manifest_id); it != approved.end()) {
            approved_found = (it->second == assembly_sha256);
        }
        if (!approved_found) {
            for (const auto& [k, v] : approved) {
                if (v == assembly_sha256) { approved_found = true; break; }
            }
        }
        if (!approved_found && !dev_mode) {
            env_.logger().log("WARN", "PluginHost",
                "Blocked unapproved plugin \"" + manifest_id + "\" (sha256 " + assembly_sha256.substr(0, 12) +
                "…) in " + core::PathUtils::to_utf8(subdir.path()) + ". Approve it in Settings -> Plugins to load.");
            PendingPluginApproval blocked;
            blocked.plugin_id  = manifest_id;
            blocked.plugin_dir = core::PathUtils::to_utf8(subdir.path());
            blocked.assembly   = entry_dll;
            blocked.sha256_hex = assembly_sha256;
            blocked.reason     = "assembly hash not in approved_plugin_hashes";
            pending_approvals_.push_back(std::move(blocked));
            continue;
        }
        if (dev_mode && !approved_found) {
            env_.logger().log("WARN", "PluginHost",
                "Plugin developer mode: loading UNAPPROVED plugin \"" + manifest_id + "\" (sha256 " +
                assembly_sha256.substr(0, 12) + "…). Do not use in production.");
        }
        // ----------------------------------------------------------------------

        void* mod = nullptr;
        ExpstrapPluginQueryFn query_fn = nullptr;
#if defined(_WIN32)
        HMODULE hMod = LoadLibraryW(dll_full.c_str());
        if (!hMod) {
            env_.logger().log("ERROR", "PluginHost", "LoadLibraryW failed for " + core::PathUtils::to_utf8(dll_full));
            continue;
        }
        mod = hMod;
        query_fn = reinterpret_cast<ExpstrapPluginQueryFn>(
            reinterpret_cast<void*>(GetProcAddress(hMod, "expstrap_plugin_query_v1")));
#else
        mod = dlopen(dll_full.c_str(), RTLD_NOW);
        if (mod) {
            query_fn = reinterpret_cast<ExpstrapPluginQueryFn>(dlsym(mod, "expstrap_plugin_query_v1"));
        }
#endif
        if (!query_fn) {
            env_.logger().log("ERROR", "PluginHost", "Missing expstrap_plugin_query_v1 in " + core::PathUtils::to_utf8(dll_full));
#if defined(_WIN32)
            FreeLibrary(static_cast<HMODULE>(mod));
#else
            if (mod) dlclose(mod);
#endif
            continue;
        }

        try {
            const ExpstrapPluginDescriptor* desc = query_fn();
            if (!desc || desc->abi_version != EXPSTRAP_PLUGIN_ABI_VERSION || !desc->id) {
                env_.logger().log("ERROR", "PluginHost", "ABI mismatch in " + core::PathUtils::to_utf8(dll_full));
#if defined(_WIN32)
                FreeLibrary(static_cast<HMODULE>(mod));
#else
                if (mod) dlclose(mod);
#endif
                continue;
            }
            if (desc->on_startup && desc->on_startup(&host_api_) != 0) {
                env_.logger().log("ERROR", "PluginHost", std::string("Plugin startup returned non-zero: ") + desc->id);
#if defined(_WIN32)
                FreeLibrary(static_cast<HMODULE>(mod));
#else
                if (mod) dlclose(mod);
#endif
                continue;
            }

            LoadedPlugin lp;
            lp.id            = desc->id;
            lp.name          = desc->name ? desc->name : desc->id;
            lp.version       = desc->version ? desc->version : "0.0.1";
            lp.dll_path      = core::PathUtils::to_utf8(dll_full);
            lp.module_handle = mod;
            lp.descriptor    = desc;
            lp.healthy       = true;
            plugins_.push_back(std::move(lp));
            env_.logger().log("INFO", "PluginHost", std::string("Loaded plugin: ") + desc->id);
        } catch (...) {
            env_.logger().log("ERROR", "PluginHost", "Exception loading plugin " + core::PathUtils::to_utf8(dll_full));
        }
    }
}

bool PluginHost::approve_pending_plugin(size_t index) {
    if (index >= pending_approvals_.size()) return false;
    PendingPluginApproval& pending = pending_approvals_[index];
    if (pending.sha256_hex.empty() || pending.plugin_id.empty()) return false;
    env_.settings().approved_plugin_hashes[pending.plugin_id] = pending.sha256_hex;
    env_.save_settings();
    env_.logger().log("INFO", "PluginHost",
        "Approved plugin \"" + pending.plugin_id + "\" (sha256 " + pending.sha256_hex.substr(0, 12) +
        "…) — loads on next startup.");
    pending_approvals_.erase(pending_approvals_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

bool PluginHost::register_descriptor(const ExpstrapPluginDescriptor* desc) {
    if (!desc || desc->abi_version != EXPSTRAP_PLUGIN_ABI_VERSION || !desc->id) return false;
    try {
        if (desc->on_startup && desc->on_startup(&host_api_) != 0) return false;
        LoadedPlugin lp;
        lp.id         = desc->id;
        lp.name       = desc->name ? desc->name : desc->id;
        lp.version    = desc->version ? desc->version : "0.0.1";
        lp.descriptor = desc;
        lp.healthy    = true;
        plugins_.push_back(std::move(lp));
        return true;
    } catch (...) {
        return false;
    }
}

void PluginHost::unload_all() {
    for (auto& lp : plugins_) {
        try {
            if (lp.descriptor && lp.descriptor->on_shutdown) {
                lp.descriptor->on_shutdown();
            }
        } catch (...) {}
#if defined(_WIN32)
        if (lp.module_handle) FreeLibrary(static_cast<HMODULE>(lp.module_handle));
#else
        if (lp.module_handle) dlclose(lp.module_handle);
#endif
        lp.module_handle = nullptr;
    }
    plugins_.clear();
}

std::vector<shell::UnifiedMenuItem> PluginHost::query_menu_items(
    const core::MenuTargetContext& ctx,
    int timeout_ms) {
    std::vector<shell::UnifiedMenuItem> out;
    if (plugins_.empty()) return out;

    std::vector<const char*> ptrs;
    ptrs.reserve(ctx.selected_paths.size());
    for (const auto& s : ctx.selected_paths) ptrs.push_back(s.c_str());

    ExpstrapSelectionContext abi_ctx{};
    abi_ctx.current_directory = ctx.current_dir.c_str();
    abi_ctx.selected_paths    = ptrs.empty() ? nullptr : ptrs.data();
    abi_ctx.selected_count    = ptrs.size();
    abi_ctx.target_flags      = to_abi_flags(ctx);

    for (auto& lp : plugins_) {
        if (!lp.healthy || !lp.descriptor || !lp.descriptor->query_context_menu) continue;

        auto* fn = lp.descriptor->query_context_menu;
        const std::string pid = lp.id;
        // Run with timeout guard so a slow plugin can never stall context menu open (<30 ms budget)
        auto fut = std::async(std::launch::async, [fn, abi_ctx, pid]() -> std::vector<shell::UnifiedMenuItem> {
            std::vector<shell::UnifiedMenuItem> local;
            try {
                ExpstrapPluginMenuItem raw_items[16]{};
                const size_t n = fn(&abi_ctx, raw_items, 16);
                for (size_t i = 0; i < std::min<size_t>(n, 16); ++i) {
                    if (!raw_items[i].id || !raw_items[i].label) continue;
                    shell::UnifiedMenuItem ui;
                    ui.origin        = shell::MenuEntryOrigin::PluginItem;
                    ui.plugin_id     = pid;
                    ui.id            = raw_items[i].id;
                    ui.label         = raw_items[i].label;
                    ui.icon_glyph    = raw_items[i].icon ? raw_items[i].icon : "plugin";
                    ui.shortcut_hint = raw_items[i].shortcut_hint ? raw_items[i].shortcut_hint : "";
                    local.push_back(std::move(ui));
                }
            } catch (...) {}
            return local;
        });

        if (fut.wait_for(std::chrono::milliseconds(timeout_ms)) == std::future_status::ready) {
            for (auto& item : fut.get()) out.push_back(std::move(item));
        } else {
            lp.healthy = false; // quarantine slow/hung plugin
            env_.logger().log("WARN", "PluginHost", "Quarantined plugin exceeding menu timeout: " + lp.id);
        }
    }
    return out;
}

bool PluginHost::invoke_menu_item(
    std::string_view plugin_id,
    std::string_view item_id,
    const core::MenuTargetContext& ctx) {
    std::vector<const char*> ptrs;
    for (const auto& s : ctx.selected_paths) ptrs.push_back(s.c_str());
    ExpstrapSelectionContext abi_ctx{
        ctx.current_dir.c_str(),
        ptrs.empty() ? nullptr : ptrs.data(),
        ptrs.size(),
        to_abi_flags(ctx)
    };
    const std::string item_s(item_id);

    for (auto& lp : plugins_) {
        if (lp.id == plugin_id && lp.healthy && lp.descriptor && lp.descriptor->invoke_context_menu) {
            try {
                return lp.descriptor->invoke_context_menu(item_s.c_str(), &abi_ctx) == 0;
            } catch (...) {
                lp.healthy = false;
                env_.logger().log("ERROR", "PluginHost", "Exception in invoke_context_menu for " + lp.id);
                return false;
            }
        }
    }
    return false;
}

std::vector<core::ColumnState> PluginHost::query_custom_columns() const {
    std::vector<core::ColumnState> cols;
    for (const auto& lp : plugins_) {
        if (!lp.healthy || !lp.descriptor || !lp.descriptor->query_columns) continue;
        try {
            ExpstrapPluginColumnDef defs[8]{};
            const size_t n = lp.descriptor->query_columns(defs, 8);
            for (size_t i = 0; i < std::min<size_t>(n, 8); ++i) {
                if (!defs[i].id || !defs[i].title) continue;
                core::ColumnState cs;
                cs.id            = defs[i].id;
                cs.title         = defs[i].title;
                cs.width         = defs[i].default_width > 40 ? defs[i].default_width : 100;
                cs.visible       = true;
                cs.right_aligned = defs[i].right_aligned != 0;
                cols.push_back(std::move(cs));
            }
        } catch (...) {}
    }
    return cols;
}

std::string PluginHost::compute_column_cell(
    std::string_view column_id,
    std::string_view item_path,
    bool is_directory) const {
    const std::string cid(column_id);
    const std::string ipath(item_path);
    for (const auto& lp : plugins_) {
        if (!lp.healthy || !lp.descriptor || !lp.descriptor->compute_column_value) continue;
        try {
            char buf[256]{};
            if (lp.descriptor->compute_column_value(cid.c_str(), ipath.c_str(), is_directory ? 1 : 0, buf, sizeof(buf)) == 0) {
                return std::string(buf);
            }
        } catch (...) {}
    }
    return {};
}

bool PluginHost::try_render_preview(
    std::string_view item_path,
    std::string_view ext_lower,
    core::PreviewData& out_preview) const {
    const std::string ipath(item_path);
    const std::string ext(ext_lower);
    for (const auto& lp : plugins_) {
        if (!lp.healthy || !lp.descriptor || !lp.descriptor->can_preview || !lp.descriptor->render_preview) continue;
        try {
            if (lp.descriptor->can_preview(ipath.c_str(), ext.c_str()) != 0) {
                ExpstrapPreviewKind kind = EXPSTRAP_PREVIEW_NONE;
                char title_buf[256]{};
                std::vector<char> body_buf(32 * 1024, '\0');
                if (lp.descriptor->render_preview(
                        ipath.c_str(), &kind,
                        title_buf, sizeof(title_buf),
                        body_buf.data(), body_buf.size()) == 0 && kind != EXPSTRAP_PREVIEW_NONE) {
                    out_preview.type      = core::PreviewType::PluginCustom;
                    out_preview.title     = title_buf[0] ? std::string(title_buf) : ipath;
                    out_preview.subtitle  = "Preview by " + lp.name;
                    out_preview.text_body = std::string(body_buf.data());
                    return true;
                }
            }
        } catch (...) {}
    }
    return false;
}

std::vector<core::CommandItem> PluginHost::query_commands() const {
    std::vector<core::CommandItem> cmds;
    for (const auto& lp : plugins_) {
        if (!lp.healthy || !lp.descriptor || !lp.descriptor->query_commands) continue;
        try {
            ExpstrapPluginCommandDef defs[16]{};
            const size_t n = lp.descriptor->query_commands(defs, 16);
            for (size_t i = 0; i < std::min<size_t>(n, 16); ++i) {
                if (!defs[i].id || !defs[i].title) continue;
                core::CommandItem ci;
                ci.id       = "plugin:" + lp.id + ":" + defs[i].id;
                ci.title    = defs[i].title;
                ci.category = defs[i].category ? defs[i].category : lp.name;
                cmds.push_back(std::move(ci));
            }
        } catch (...) {}
    }
    return cmds;
}

bool PluginHost::invoke_command(std::string_view full_command_id, const core::MenuTargetContext& ctx) {
    if (full_command_id.rfind("plugin:", 0) != 0) return false;
    const std::string_view rest = full_command_id.substr(7);
    const size_t colon = rest.find(':');
    if (colon == std::string_view::npos) return false;
    const std::string pid(rest.substr(0, colon));
    const std::string cid(rest.substr(colon + 1));

    std::vector<const char*> ptrs;
    for (const auto& s : ctx.selected_paths) ptrs.push_back(s.c_str());
    ExpstrapSelectionContext abi_ctx{
        ctx.current_dir.c_str(),
        ptrs.empty() ? nullptr : ptrs.data(),
        ptrs.size(),
        to_abi_flags(ctx)
    };

    for (auto& lp : plugins_) {
        if (lp.id == pid && lp.healthy && lp.descriptor && lp.descriptor->invoke_command) {
            try {
                return lp.descriptor->invoke_command(cid.c_str(), &abi_ctx) == 0;
            } catch (...) {
                lp.healthy = false;
                return false;
            }
        }
    }
    return false;
}

} // namespace expstrap::services
