/// @file sample_preview_plugin.cpp
/// @brief Sample plugin providing formatted `.md` / `.markdown` previews in the Preview Pane.

#define EXPSTRAP_PLUGIN_EXPORT_BUILD
#include "expstrap_plugin.h"

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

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

int32_t can_preview(const char* /*item_path_utf8*/, const char* ext_utf8) {
    if (!ext_utf8) return 0;
    const std::string_view ext(ext_utf8);
    return (ext == ".md" || ext == ".markdown" || ext == ".mdx") ? 1 : 0;
}

int32_t render_preview(
    const char* item_path_utf8,
    ExpstrapPreviewKind* out_kind,
    char* out_title_buf,
    size_t out_title_cap,
    char* out_buf,
    size_t out_buf_cap) {
    if (!item_path_utf8 || !out_kind) return -1;

    std::ifstream ifs(plugin_path_from_utf8(item_path_utf8), std::ios::binary);
    if (!ifs) return -1;

    std::string raw(16 * 1024, '\0');
    ifs.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    raw.resize(static_cast<size_t>(ifs.gcount()));

    // Format Markdown headings & bullet items cleanly for reader preview
    std::istringstream iss(raw);
    std::ostringstream formatted;
    std::string first_h1;
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("# ", 0) == 0) {
            if (first_h1.empty()) first_h1 = line.substr(2);
            formatted << "══ " << line.substr(2) << " ══\n";
        } else if (line.rfind("## ", 0) == 0) {
            formatted << "── " << line.substr(3) << "\n";
        } else if (line.rfind("### ", 0) == 0) {
            formatted << "• " << line.substr(4) << "\n";
        } else if (line.rfind("- ", 0) == 0 || line.rfind("* ", 0) == 0) {
            formatted << "  • " << line.substr(2) << "\n";
        } else {
            formatted << line << "\n";
        }
    }

    *out_kind = EXPSTRAP_PREVIEW_MARKDOWN;
    expstrap::plugin::copy_to_buffer(first_h1.empty() ? "Markdown Document" : first_h1, out_title_buf, out_title_cap);
    expstrap::plugin::copy_to_buffer(formatted.str(), out_buf, out_buf_cap);
    return 0;
}

const ExpstrapPluginDescriptor kDescriptor = {
    sizeof(ExpstrapPluginDescriptor),
    EXPSTRAP_PLUGIN_ABI_VERSION,
    "sample-preview",
    "Markdown Preview Handler",
    "0.0.1",
    "expstrap",
    "Renders formatted .md files in the expstrap preview pane.",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    &can_preview,
    &render_preview,
    nullptr,
    nullptr
};

} // namespace

extern "C" EXPSTRAP_PLUGIN_API const ExpstrapPluginDescriptor* expstrap_plugin_query_v1(void) {
    return &kDescriptor;
}
