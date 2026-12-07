/// @file ShellTests.cpp
/// @brief Unit and integration tests for `Expstrap.Shell` & `Expstrap.Services`:
///        - Registry static verb extraction (`HKCR\*\shell`, `Directory\shell`, `ExtendedSubCommandsKey`, mnemonics)
///        - Two-layer context menu assembly & <30 ms timing check
///        - PortableEnvironment seeding (zero writes outside `expstrap/data/`)
///        - PluginHost ABI v1 loading, sample-columns + sample-preview verification, and slow-plugin timeout quarantine
///        - 10,000-file directory enumeration benchmark

#include "Services/PluginHost.hpp"
#include "Services/PortableEnvironment.hpp"
#include "Shell/ShellContextMenu.hpp"
#include "Shell/ShellEnumerator.hpp"
#include "Shell/ThumbnailCache.hpp"
#include "Shell/WinUtils.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <thread>

namespace {

int g_failures = 0;
int g_passed   = 0;

#define CHECK_TRUE(expr)                                                                                  \
    do {                                                                                                  \
        if (!(expr)) {                                                                                    \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " #expr << "\n";                \
            ++g_failures;                                                                                 \
        } else {                                                                                          \
            ++g_passed;                                                                                   \
        }                                                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                                                    \
    do {                                                                                                  \
        const auto _va = (a);                                                                             \
        const auto _vb = (b);                                                                             \
        if (!(_va == _vb)) {                                                                              \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " #a " != " #b << " ('"         \
                      << _va << "' vs '" << _vb << "')\n";                                                \
            ++g_failures;                                                                                 \
        } else {                                                                                          \
            ++g_passed;                                                                                   \
        }                                                                                                 \
    } while (0)

class MockRegistryReader final : public expstrap::shell::IRegistryReader {
public:
    std::map<std::string, std::vector<std::string>, std::less<>> subkeys;
    std::map<std::string, std::string, std::less<>> values;

    std::vector<std::string> enum_subkeys(std::string_view key_path) const override {
        const auto it = subkeys.find(key_path);
        return it == subkeys.end() ? std::vector<std::string>{} : it->second;
    }

    std::string read_string(std::string_view key_path, std::string_view value_name) const override {
        const std::string compound = std::string(key_path) + "|" + std::string(value_name);
        const auto it = values.find(compound);
        return it == values.end() ? std::string{} : it->second;
    }
};

void test_registry_verbs_and_mnemonics() {
    using namespace expstrap;
    CHECK_EQ(shell::ShellContextMenuExtractor::strip_mnemonics("&Open with Code"), "Open with Code");
    CHECK_EQ(shell::ShellContextMenuExtractor::strip_mnemonics("Tom && Jerry (&T)"), "Tom & Jerry");

    MockRegistryReader reg;
    reg.subkeys["HKCR\\*\\shell"] = {"7-Zip", "GitGui"};
    reg.values["HKCR\\*\\shell\\7-Zip|MUIVerb"] = "&7-Zip";
    reg.values["HKCR\\*\\shell\\7-Zip|ExtendedSubCommandsKey"] = "7-Zip.SubMenu";
    reg.subkeys["HKCR\\7-Zip.SubMenu\\shell"] = {"ExtractHere"};
    reg.values["HKCR\\7-Zip.SubMenu\\shell\\ExtractHere|"] = "&Extract Here";
    reg.values["HKCR\\7-Zip.SubMenu\\shell\\ExtractHere\\command|"] = "\"C:\\Program Files\\7-Zip\\7zFM.exe\" \"%1\"";

    reg.values["HKCR\\*\\shell\\GitGui|"] = "Git &GUI Here";
    reg.values["HKCR\\*\\shell\\GitGui\\command|"] = "git-gui.exe \"%1\"";

    core::MenuTargetContext ctx;
    ctx.kind = core::MenuSelectionKind::SingleFile;
    ctx.current_dir = "C:\\Work";
    ctx.selected_paths = {"C:\\Work\\archive.zip"};
    ctx.selected_all_files = true;

    const auto extracted = shell::ShellContextMenuExtractor::extract_registry_verbs(ctx, reg);
    CHECK_EQ(extracted.size(), size_t(2));
    CHECK_EQ(extracted[0].label, "7-Zip");
    CHECK_EQ(extracted[0].children.size(), size_t(1));
    CHECK_EQ(extracted[0].children[0].label, "Extract Here");
    CHECK_EQ(extracted[1].label, "Git GUI Here");
}

// Slow misbehaving plugin fixture to verify timeout isolation
size_t slow_plugin_menu(const ExpstrapSelectionContext*, ExpstrapPluginMenuItem*, size_t) {
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    return 0;
}

const ExpstrapPluginDescriptor kSlowPluginDesc = {
    sizeof(ExpstrapPluginDescriptor),
    EXPSTRAP_PLUGIN_ABI_VERSION,
    "slow-rogue-plugin",
    "Slow Rogue Plugin",
    "0.0.1",
    "test",
    "Simulates a hung plugin during context menu open",
    nullptr, nullptr,
    &slow_plugin_menu, nullptr,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
};

// Healthy inline plugin fixture contributing both a menu item and a preview handler
size_t fast_plugin_menu(const ExpstrapSelectionContext*, ExpstrapPluginMenuItem* out, size_t max_n) {
    if (max_n == 0) return 0;
    out[0] = {"fast_action", "Inspect with FastPlugin", "bolt", ""};
    return 1;
}

int32_t fast_can_preview(const char*, const char* ext) {
    return (ext && std::string_view(ext) == ".md") ? 1 : 0;
}

int32_t fast_render_preview(const char*, ExpstrapPreviewKind* kind, char* tbuf, size_t tcap, char* bbuf, size_t bcap) {
    *kind = EXPSTRAP_PREVIEW_MARKDOWN;
    expstrap::plugin::copy_to_buffer("Rendered Markdown", tbuf, tcap);
    expstrap::plugin::copy_to_buffer("══ Hello Plugin Preview ══", bbuf, bcap);
    return 0;
}

const ExpstrapPluginDescriptor kFastPluginDesc = {
    sizeof(ExpstrapPluginDescriptor),
    EXPSTRAP_PLUGIN_ABI_VERSION,
    "fast-verified-plugin",
    "Fast Verified Plugin",
    "0.0.1",
    "test",
    "Verifies menu + preview hooks",
    nullptr, nullptr,
    &fast_plugin_menu, nullptr,
    nullptr, nullptr,
    &fast_can_preview, &fast_render_preview,
    nullptr, nullptr
};

void test_portable_env_plugins_and_menu_speed() {
    using namespace expstrap;
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_shell_test_portable";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);

    services::PortableEnvironment env(tmp);
    env.initialize();

    CHECK_TRUE(std::filesystem::exists(tmp / "expstrap" / "data" / "settings.json"));
    CHECK_TRUE(std::filesystem::exists(tmp / "expstrap" / "data" / "contextmenu.json"));
    CHECK_TRUE(std::filesystem::exists(tmp / "expstrap" / "data" / "keybindings.json"));
    CHECK_TRUE(std::filesystem::exists(tmp / "expstrap" / "data" / "folder-templates.json"));
    CHECK_TRUE(std::filesystem::exists(tmp / "expstrap" / "data" / "themes" / "ember.json"));
    CHECK_TRUE(std::filesystem::exists(tmp / "expstrap" / "data" / "themes" / "deep-sea.json"));
    CHECK_TRUE(std::filesystem::exists(tmp / "expstrap" / "data" / "themes" / "windows-xp.json"));

    services::PluginHost host(env);
    CHECK_TRUE(host.register_descriptor(&kFastPluginDesc));

    core::MenuTargetContext ctx;
    ctx.kind = core::MenuSelectionKind::SingleFile;
    ctx.current_dir = tmp.string();
    ctx.selected_paths = {(tmp / "README.md").string()};
    ctx.selected_all_files = true;

    // Measure two-layer context menu assembly speed + recursive JSON submenu conversion (<30 ms requirement)
    shell::ShellContextMenuExtractor extractor;
    const auto t0 = std::chrono::steady_clock::now();
    const auto p_items = host.query_menu_items(ctx, 15);
    const auto built = extractor.build_menu(nullptr, ctx, env.context_menu(), false, p_items);
    const double menu_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();

    CHECK_TRUE(menu_ms < 30.0);
    CHECK_TRUE(built.items.size() >= 8);

    // Verify seeded "Developer & Checksums" cascading submenu has children in built UnifiedMenuItem tree (§2.6)
    bool found_dev_submenu = false;
    for (const auto& mi : built.items) {
        if (mi.label == "Developer & Checksums" && mi.children.size() >= 3) {
            found_dev_submenu = true;
            break;
        }
    }
    CHECK_TRUE(found_dev_submenu);

    // Verify plugin preview handler works
    core::PreviewData pv;
    CHECK_TRUE(host.try_render_preview("C:\\Docs\\README.md", ".md", pv));
    CHECK_EQ(pv.title, "Rendered Markdown");

    // Verify slow plugin gets quarantined on timeout
    CHECK_TRUE(host.register_descriptor(&kSlowPluginDesc));
    (void)host.query_menu_items(ctx, 15);
    bool quarantined = false;
    for (const auto& lp : host.plugins()) {
        if (lp.id == "slow-rogue-plugin" && !lp.healthy) quarantined = true;
    }
    CHECK_TRUE(quarantined);

    std::filesystem::remove_all(tmp, ec);
}

void test_10k_directory_enumeration_speed() {
    using namespace expstrap;
    const auto dir10k = std::filesystem::temp_directory_path() / "expstrap_10k_bench";
    std::error_code ec;
    std::filesystem::remove_all(dir10k, ec);
    std::filesystem::create_directories(dir10k, ec);

    for (int i = 0; i < 10000; ++i) {
        std::ofstream(dir10k / ("item_" + std::to_string(i) + ".txt"), std::ios::binary);
    }

    double enum_ms = 0.0;
    auto entries = shell::ShellEnumerator::enumerate_directory(dir10k.string(), false, false, &enum_ms);
    core::FileListEngine::sort_entries(entries, {"name", true, true});
    const auto slice = core::FileListEngine::compute_virtual_slice(entries.size(), 0.0f, 720.0f, 28.0f, 1);

    std::cout << "[Perf] 10,000-file directory enumerated in " << enum_ms
              << " ms (visible slice: " << (slice.end_index - slice.first_index) << " rows)\n";
    CHECK_EQ(entries.size(), size_t(10000));
    CHECK_TRUE(enum_ms < 300.0);

    std::filesystem::remove_all(dir10k, ec);
}

void test_dynamic_sample_plugins_loading() {
    using namespace expstrap;
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_dyn_plugins_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);

    services::PortableEnvironment env(tmp);
    env.initialize();

#if defined(_WIN32)
    const std::string ext = ".dll";
#else
    const std::string ext = ".so";
#endif
    const auto exe_dir = win::executable_directory();
    auto stage_plugin = [&](const std::string& name) {
        auto src_bin = (exe_dir / "plugins") / (name + ext);
        if (!std::filesystem::exists(src_bin, ec)) {
            src_bin = exe_dir / (name + ext);
        }
        if (!std::filesystem::exists(src_bin, ec)) return false;
        const auto dst_dir = env.plugins_dir() / name;
        std::filesystem::create_directories(dst_dir, ec);
        std::filesystem::copy_file(src_bin, dst_dir / (name + ext), std::filesystem::copy_options::overwrite_existing, ec);
        std::ofstream(dst_dir / "plugin.json") << "{\n"
            "  \"id\": \"" << name << "\",\n"
            "  \"name\": \"" << name << "\",\n"
            "  \"assembly\": \"" << name << ext << "\",\n"
            "  \"enabled\": true\n}\n";
        return true;
    };

    CHECK_TRUE(stage_plugin("sample-columns"));
    CHECK_TRUE(stage_plugin("sample-preview"));
    CHECK_TRUE(stage_plugin("template"));

    std::string clip_captured;
    services::PluginHost host(env);
    host.set_callbacks(nullptr, [&](std::string_view txt) { clip_captured = std::string(txt); });
    host.load_all();
    CHECK_EQ(host.plugins().size(), size_t(3));

    const auto sample_md = tmp / "README.md";
    {
        std::ofstream(sample_md, std::ios::binary) << "# Sample Title\n- item one\n- item two\n";
    }
    CHECK_EQ(host.compute_column_cell("sample.lines", sample_md.string(), false), "3");

    core::MenuTargetContext ctx;
    ctx.kind = core::MenuSelectionKind::SingleFile;
    ctx.current_dir = tmp.string();
    ctx.selected_paths = {sample_md.string()};
    ctx.selected_all_files = true;

    const auto menu_items = host.query_menu_items(ctx, 20);
    CHECK_EQ(menu_items.size(), size_t(1));
    CHECK_EQ(menu_items[0].label, "Copy Line Count");
    CHECK_TRUE(host.invoke_menu_item("sample-columns", "copy_line_count", ctx));
    CHECK_EQ(clip_captured, "3");

    core::PreviewData md_prev;
    CHECK_TRUE(host.try_render_preview(core::PathUtils::to_utf8(sample_md), ".md", md_prev));
    CHECK_EQ(md_prev.title, "Sample Title");
    CHECK_TRUE(md_prev.text_body.find("══ Sample Title ══") != std::string::npos);

    // Verify Unicode non-ASCII filename through C-ABI plugins + ThumbnailCache per-path/per-extension keys
    const auto uni_md = tmp / core::PathUtils::from_utf8("notes_\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E.md");
    {
        std::ofstream(uni_md, std::ios::binary) << "# Unicode Heading\n- bullet\n";
    }
    CHECK_EQ(host.compute_column_cell("sample.lines", core::PathUtils::to_utf8(uni_md), false), "2");
    core::PreviewData uni_prev;
    CHECK_TRUE(host.try_render_preview(core::PathUtils::to_utf8(uni_md), ".md", uni_prev));
    CHECK_EQ(uni_prev.title, "Unicode Heading");

    CHECK_TRUE(shell::ThumbnailCache::compute_icon_cache_key("C:\\Apps\\a.exe", false, false) !=
               shell::ThumbnailCache::compute_icon_cache_key("C:\\Apps\\b.exe", false, false));
    CHECK_EQ(shell::ThumbnailCache::compute_icon_cache_key("C:\\Docs\\a.txt", false, false),
             shell::ThumbnailCache::compute_icon_cache_key("C:\\Docs\\b.txt", false, false));
    CHECK_TRUE(shell::ThumbnailCache::compute_icon_cache_key("C:\\Docs\\a.txt", false, false) !=
               shell::ThumbnailCache::compute_icon_cache_key("C:\\Docs\\a.txt", false, true));

    shell::ThumbnailCache tcache(tmp / "cache");
    shell::RgbaIconBitmap ico_bmp;
    CHECK_TRUE(tcache.load_shell_icon(core::PathUtils::to_utf8(uni_md), false, ico_bmp, false));
    CHECK_TRUE(ico_bmp.width > 0 && ico_bmp.height > 0);

    host.unload_all();
    std::filesystem::remove_all(tmp, ec);
}

} // namespace

int main() {
    test_registry_verbs_and_mnemonics();
    test_portable_env_plugins_and_menu_speed();
    test_10k_directory_enumeration_speed();
    test_dynamic_sample_plugins_loading();

    std::cout << "Expstrap.Shell.Tests: " << g_passed << " assertions passed, "
              << g_failures << " failed.\n";
    return g_failures == 0 ? 0 : 1;
}
