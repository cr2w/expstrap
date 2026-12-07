/// @file sample_columns_plugin.cpp
/// @brief Sample plugin adding a "Lines" column for text files and a "Copy Line Count" context menu item.

#define EXPSTRAP_PLUGIN_EXPORT_BUILD
#include "expstrap_plugin.h"

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

const ExpstrapHostApi* g_host = nullptr;

std::filesystem::path plugin_path_from_utf8(const char* utf8) {
    if (!utf8 || !*utf8) return {};
#if defined(_WIN32)
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring w(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w.data(), n);
    return std::filesystem::path(w);
#else
    return std::filesystem::path(utf8);
#endif
}

bool is_text_extension(std::string_view path) noexcept {
    const size_t dot = path.find_last_of('.');
    if (dot == std::string_view::npos) return false;
    std::string ext(path.substr(dot));
    for (char& ch : ext) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return ext == ".txt" || ext == ".md" || ext == ".json" || ext == ".xml" || ext == ".yaml" ||
           ext == ".yml" || ext == ".ini" || ext == ".log" || ext == ".csv" || ext == ".cpp" ||
           ext == ".hpp" || ext == ".c" || ext == ".h" || ext == ".cs" || ext == ".rs" ||
           ext == ".py" || ext == ".js" || ext == ".ts" || ext == ".ps1";
}

bool count_file_lines(const char* path_utf8, uint64_t& out_lines) {
    if (!path_utf8 || !is_text_extension(path_utf8)) return false;
    std::ifstream ifs(plugin_path_from_utf8(path_utf8), std::ios::binary);
    if (!ifs) return false;

    uint64_t lines = 0;
    bool any_bytes = false;
    char buf[16 * 1024];
    char last_ch = '\n';
    size_t budget_chunks = 64; // Cap to 1 MB so scrolling stays instant
    while (ifs && budget_chunks-- > 0) {
        ifs.read(buf, sizeof(buf));
        const auto got = ifs.gcount();
        if (got <= 0) break;
        any_bytes = true;
        for (std::streamsize i = 0; i < got; ++i) {
            if (buf[i] == '\n') ++lines;
        }
        last_ch = buf[got - 1];
    }
    if (any_bytes && last_ch != '\n') ++lines;
    out_lines = lines;
    return true;
}

int32_t on_startup(const ExpstrapHostApi* host) {
    g_host = host;
    return 0;
}

void on_shutdown() {
    g_host = nullptr;
}

size_t query_columns(ExpstrapPluginColumnDef* out_cols, size_t max_cols) {
    if (!out_cols || max_cols == 0) return 0;
    out_cols[0].id            = "sample.lines";
    out_cols[0].title         = "Lines";
    out_cols[0].default_width = 84;
    out_cols[0].right_aligned = 1;
    return 1;
}

int32_t compute_column_value(
    const char* column_id,
    const char* item_path_utf8,
    int32_t is_directory,
    char* out_buf,
    size_t out_buf_cap) {
    if (is_directory || !column_id || std::string_view(column_id) != "sample.lines") {
        expstrap::plugin::copy_to_buffer("", out_buf, out_buf_cap);
        return 0;
    }
    uint64_t lines = 0;
    if (count_file_lines(item_path_utf8, lines)) {
        expstrap::plugin::copy_to_buffer(std::to_string(lines), out_buf, out_buf_cap);
    } else {
        expstrap::plugin::copy_to_buffer("-", out_buf, out_buf_cap);
    }
    return 0;
}

size_t query_context_menu(
    const ExpstrapSelectionContext* ctx,
    ExpstrapPluginMenuItem* out_items,
    size_t max_items) {
    if (!ctx || !out_items || max_items == 0 || ctx->selected_count != 1) return 0;
    if (!ctx->selected_paths || !is_text_extension(ctx->selected_paths[0])) return 0;

    out_items[0].id            = "copy_line_count";
    out_items[0].label         = "Copy Line Count";
    out_items[0].icon          = "lines";
    out_items[0].shortcut_hint = "";
    return 1;
}

int32_t invoke_context_menu(const char* menu_item_id, const ExpstrapSelectionContext* ctx) {
    if (!menu_item_id || std::string_view(menu_item_id) != "copy_line_count") return -1;
    if (!ctx || ctx->selected_count == 0 || !ctx->selected_paths) return -1;

    uint64_t lines = 0;
    if (count_file_lines(ctx->selected_paths[0], lines) && g_host && g_host->set_clipboard_text) {
        const std::string txt = std::to_string(lines);
        g_host->set_clipboard_text(g_host->host_handle, txt.c_str());
        return 0;
    }
    return -1;
}

const ExpstrapPluginDescriptor kDescriptor = {
    sizeof(ExpstrapPluginDescriptor),
    EXPSTRAP_PLUGIN_ABI_VERSION,
    "sample-columns",
    "Line Count Column & Menu",
    "0.0.1",
    "expstrap",
    "Displays line count column for text files and adds Copy Line Count menu item.",
    &on_startup,
    &on_shutdown,
    &query_context_menu,
    &invoke_context_menu,
    &query_columns,
    &compute_column_value,
    nullptr,
    nullptr,
    nullptr,
    nullptr
};

} // namespace

extern "C" EXPSTRAP_PLUGIN_API const ExpstrapPluginDescriptor* expstrap_plugin_query_v1(void) {
    return &kDescriptor;
}
