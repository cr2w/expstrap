#include "Expstrap/Core/ContextMenuSchema.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <cctype>

namespace expstrap::core {

namespace {

void replace_all(std::string& target, std::string_view token, std::string_view replacement) {
    if (token.empty()) return;
    size_t pos = 0;
    while ((pos = target.find(token, pos)) != std::string::npos) {
        target.replace(pos, token.size(), replacement);
        pos += replacement.size();
    }
}

std::string quote_if_needed(std::string_view path) {
    if (path.find(' ') != std::string_view::npos && (path.empty() || path.front() != '"')) {
        std::string quoted;
        quoted.reserve(path.size() + 2);
        quoted.push_back('"');
        quoted.append(path);
        quoted.push_back('"');
        return quoted;
    }
    return std::string(path);
}

} // namespace

bool CustomMenuItem::is_builtin_or_submenu() const noexcept {
    if (!items.empty() && command.empty()) return true;
    return command.rfind("builtin:", 0) == 0;
}

bool CustomMenuItem::matches(
    const MenuTargetContext& ctx,
    std::function<bool(std::string_view)> binary_exists) const {
    if (!enabled) return false;
    if (!detect_path.empty() && binary_exists && !binary_exists(detect_path)) {
        return false;
    }

    const std::string m = UnicodeText::fold_case(match);
    if (m.empty() || m == "*" || m == "any" || m == "all") {
        return true;
    }

    size_t pos = 0;
    while (pos <= m.size()) {
        const size_t sep = m.find_first_of(";|,", pos);
        std::string_view tok = (sep == std::string::npos)
            ? std::string_view(m).substr(pos)
            : std::string_view(m).substr(pos, sep - pos);
        while (!tok.empty() && tok.front() == ' ') tok.remove_prefix(1);
        while (!tok.empty() && tok.back() == ' ') tok.remove_suffix(1);

        if (tok == "background" && ctx.kind == MenuSelectionKind::Background) return true;
        if (tok == "folder" && (ctx.kind == MenuSelectionKind::SingleFolder ||
            (ctx.kind == MenuSelectionKind::MultiSelection && ctx.selected_all_folders))) {
            return true;
        }
        if (tok == "file" && (ctx.kind == MenuSelectionKind::SingleFile ||
            (ctx.kind == MenuSelectionKind::MultiSelection && ctx.selected_all_files))) {
            return true;
        }
        if (tok.find('*') != std::string_view::npos || tok.find('?') != std::string_view::npos) {
            if (!ctx.selected_paths.empty() && ctx.kind != MenuSelectionKind::Background &&
                ctx.kind != MenuSelectionKind::SingleFolder) {
                bool all_glob = true;
                for (const auto& sp : ctx.selected_paths) {
                    if (!PathUtils::glob_match(tok, PathUtils::file_name(sp))) {
                        all_glob = false;
                        break;
                    }
                }
                if (all_glob) return true;
            }
        }

        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    return false;
}

namespace {

bool parse_custom_item_recursive(const JsonValue& elem, size_t idx, CustomMenuItem& item, std::string* error_out, int depth = 0) {
    if (!elem.is_object() || depth > 8) {
        if (error_out) *error_out = "Menu item must be a JSON object (depth <= 8)";
        return false;
    }
    item.id              = elem.get_string("id", "custom_" + std::to_string(idx));
    item.label           = elem.get_string("label");
    item.icon            = elem.get_string("icon");
    item.command         = elem.get_string("command");
    item.args            = elem.get_string("args");
    item.working_dir     = elem.get_string("workingDir");
    item.match           = elem.get_string("match", "*");
    item.detect_path     = elem.get_string("detectPath");
    item.run_as_admin    = elem.get_bool("runAsAdmin", elem.get_bool("run_as_admin", false));
    item.trusted         = elem.get_bool("trusted", false); // §5: arbitrary shell commands default to untrusted
    item.enabled         = elem.get_bool("enabled", true);
    item.separator_after = elem.get_bool("separatorAfter", false);

    if (elem.contains("items") && elem.get("items").is_array()) {
        const auto& sub_arr = elem.get("items").as_array();
        for (size_t k = 0; k < sub_arr.size(); ++k) {
            CustomMenuItem child;
            if (!parse_custom_item_recursive(sub_arr[k], k, child, error_out, depth + 1)) {
                return false;
            }
            item.items.push_back(std::move(child));
        }
    }

    if (item.label.empty() || (item.command.empty() && item.items.empty())) {
        if (error_out) *error_out = "Item '" + item.id + "' requires non-empty 'label' and either 'command' or 'items' submenu";
        return false;
    }
    return true;
}

JsonValue dump_custom_item_recursive(const CustomMenuItem& item) {
    JsonValue obj = JsonValue::Object{};
    obj["id"]             = item.id;
    obj["label"]          = item.label;
    obj["icon"]           = item.icon;
    obj["command"]        = item.command;
    obj["args"]           = item.args;
    obj["workingDir"]     = item.working_dir;
    obj["match"]          = item.match;
    if (!item.detect_path.empty()) obj["detectPath"] = item.detect_path;
    obj["runAsAdmin"]     = item.run_as_admin;
    obj["trusted"]        = item.trusted;
    obj["enabled"]        = item.enabled;
    obj["separatorAfter"] = item.separator_after;
    if (!item.items.empty()) {
        JsonValue::Array subs;
        for (const auto& ch : item.items) subs.push_back(dump_custom_item_recursive(ch));
        obj["items"] = std::move(subs);
    }
    return obj;
}

} // namespace

bool ContextMenuConfig::from_json(const JsonValue& root, ContextMenuConfig& out, std::string* error_out) {
    if (!root.is_object()) {
        if (error_out) *error_out = "contextmenu.json root must be a JSON object";
        return false;
    }
    if (!root.contains("items") || !root.get("items").is_array()) {
        if (error_out) *error_out = "contextmenu.json must contain an 'items' array";
        return false;
    }

    ContextMenuConfig cfg;
    cfg.schema_version = static_cast<int>(root.get_int64("schemaVersion", 2));
    const auto& arr = root.get("items").as_array();

    for (size_t i = 0; i < arr.size(); ++i) {
        CustomMenuItem item;
        if (!parse_custom_item_recursive(arr[i], i, item, error_out, 0)) {
            return false;
        }
        cfg.items.push_back(std::move(item));
    }

    out = std::move(cfg);
    return true;
}

bool ContextMenuConfig::from_json_string(std::string_view json_text, ContextMenuConfig& out, std::string* error_out) {
    JsonValue root;
    if (!JsonValue::parse(json_text, root, error_out)) {
        return false;
    }
    return from_json(root, out, error_out);
}

bool ContextMenuConfig::from_json_lenient(
    const JsonValue& root,
    ContextMenuConfig& out,
    std::string* error_out,
    size_t* skipped_out) {
    // §context-menu-fix: never let one malformed entry silently nuke the user's whole menu.
    if (!root.is_object()) {
        if (error_out) *error_out = "contextmenu.json root must be a JSON object";
        return false;
    }
    if (!root.contains("items") || !root.get("items").is_array()) {
        if (error_out) *error_out = "contextmenu.json must contain an 'items' array";
        return false;
    }
    ContextMenuConfig cfg;
    cfg.schema_version = static_cast<int>(root.get_int64("schemaVersion", 2));
    const auto& arr = root.get("items").as_array();
    size_t skipped = 0;
    std::string first_err;
    for (size_t i = 0; i < arr.size(); ++i) {
        CustomMenuItem item;
        std::string item_err;
        if (!parse_custom_item_recursive(arr[i], i, item, &item_err, 0)) {
            ++skipped;
            if (first_err.empty()) first_err = item_err;
            continue;
        }
        cfg.items.push_back(std::move(item));
    }
    out = std::move(cfg);
    if (skipped > 0) {
        if (error_out) *error_out = "skipped " + std::to_string(skipped) + " invalid context menu entr" + (skipped == 1 ? "y" : "ies") + ": " + first_err;
        if (skipped_out) *skipped_out = skipped;
        return true; // partial success: caller keeps what parsed
    }
    if (skipped_out) *skipped_out = 0;
    return true;
}

bool ContextMenuConfig::from_json_string_lenient(
    std::string_view json_text,
    ContextMenuConfig& out,
    std::string* error_out,
    size_t* skipped_out) {
    JsonValue root;
    if (!JsonValue::parse(json_text, root, error_out)) {
        return false;
    }
    return from_json_lenient(root, out, error_out, skipped_out);
}

JsonValue ContextMenuConfig::to_json() const {
    JsonValue root = JsonValue::Object{};
    root["schemaVersion"] = schema_version;
    JsonValue::Array arr;
    for (const auto& item : items) {
        arr.push_back(dump_custom_item_recursive(item));
    }
    root["items"] = std::move(arr);
    return root;
}

std::string ContextMenuConfig::to_json_string(int indent) const {
    return to_json().dump(indent);
}

std::string ContextMenuConfig::expand_placeholders(std::string_view tmpl, const MenuTargetContext& ctx) {
    std::string primary_path = ctx.selected_paths.empty() ? ctx.current_dir : ctx.selected_paths.front();
    std::string dir_path = ctx.current_dir;
    if (dir_path.empty() && !primary_path.empty()) {
        dir_path = (ctx.kind == MenuSelectionKind::SingleFolder || ctx.kind == MenuSelectionKind::Background)
            ? primary_path
            : PathUtils::parent_path(primary_path);
    }

    std::string joined_paths;
    for (size_t i = 0; i < ctx.selected_paths.size(); ++i) {
        if (i > 0) joined_paths.push_back(' ');
        joined_paths += quote_if_needed(ctx.selected_paths[i]);
    }
    if (joined_paths.empty() && !primary_path.empty()) {
        joined_paths = quote_if_needed(primary_path);
    }

    const std::string name = PathUtils::file_name(primary_path);
    const std::string ext  = PathUtils::extension_lower(primary_path);
    const std::string count_str = std::to_string(ctx.selected_paths.size());

    std::string res(tmpl);
    replace_all(res, "{path}", primary_path);
    replace_all(res, "{paths}", joined_paths);
    replace_all(res, "{dir}", dir_path);
    replace_all(res, "{name}", name);
    replace_all(res, "{ext}", ext);
    replace_all(res, "{selectionCount}", count_str);
    replace_all(res, "{selection_count}", count_str);
    return res;
}

ExpandedCommand ContextMenuConfig::prepare_invocation(const CustomMenuItem& item, const MenuTargetContext& ctx) {
    ExpandedCommand out;
    out.executable        = PathUtils::expand_env_vars(expand_placeholders(item.command, ctx));
    out.arguments         = PathUtils::expand_env_vars(expand_placeholders(item.args, ctx));
    out.working_directory = PathUtils::expand_env_vars(
        expand_placeholders(item.working_dir.empty() ? "{dir}" : item.working_dir, ctx));
    out.run_as_admin      = item.run_as_admin;
    out.is_builtin_action = (out.executable.rfind("builtin:", 0) == 0);
    out.trusted           = item.trusted || out.is_builtin_action;
    return out;
}

ContextMenuConfig ContextMenuConfig::seeded_defaults() {
    ContextMenuConfig cfg;
    cfg.schema_version = 2;

    cfg.items.push_back({
        "notepadpp",
        "Edit with Notepad++",
        "edit",
        "C:\\Program Files\\Notepad++\\notepad++.exe",
        "\"{path}\"",
        "{dir}",
        "file",
        "C:\\Program Files\\Notepad++\\notepad++.exe",
        false,
        false, // §5: untrusted until user approves or flips trusted=true
        true,
        false,
        {}
    });

    cfg.items.push_back({
        "open_terminal",
        "Open in Terminal Here",
        "terminal",
        "wt.exe",
        "-d \"{dir}\"",
        "{dir}",
        "folder;background",
        "",
        false,
        false,
        true,
        false,
        {}
    });

    cfg.items.push_back({
        "open_vscode",
        "Open in VS Code",
        "code",
        "code",
        "\"{path}\"",
        "{dir}",
        "file;folder;background",
        "",
        false,
        false,
        true,
        true,
        {}
    });

    CustomMenuItem dev_sub;
    dev_sub.id      = "dev_tools_submenu";
    dev_sub.label   = "Developer & Checksums";
    dev_sub.icon    = "code";
    dev_sub.match   = "file;folder;background";
    dev_sub.trusted = true;
    dev_sub.items.push_back({
        "copy_sha256", "Copy SHA-256", "hash", "builtin:copy_sha256", "{path}", "{dir}", "file", "", false, true, true, false, {}
    });
    dev_sub.items.push_back({
        "copy_path", "Copy Path", "copy", "builtin:copy_path", "{path}", "{dir}", "file;folder;background", "", false, true, true, false, {}
    });
    dev_sub.items.push_back({
        "open_ps_here", "Open PowerShell Here", "terminal", "powershell.exe", "-NoExit -Command \"Set-Location '{dir}'\"", "{dir}", "file;folder;background", "", false, false, true, false, {}
    });
    cfg.items.push_back(std::move(dev_sub));

    cfg.items.push_back({
        "open_in_explorer",
        "Open in Windows Explorer",
        "folder",
        "explorer.exe",
        "/select,\"{path}\"",
        "{dir}",
        "file;folder;background",
        "",
        false,
        false,
        true,
        false,
        {}
    });

    return cfg;
}

} // namespace expstrap::core
