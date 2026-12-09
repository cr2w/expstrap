/// @file ShellTests.cpp
/// @brief Unit and integration tests for `Expstrap.Shell` & `Expstrap.Services`:
///        - Registry static verb extraction (`HKCR\*\shell`, `Directory\shell`, `ExtendedSubCommandsKey`, mnemonics)
///        - Two-layer context menu assembly & <30 ms timing check
///        - PortableEnvironment seeding (zero writes outside `expstrap/data/`)
///        - PluginHost ABI v1 loading, sample-columns + sample-preview verification, and slow-plugin timeout quarantine
///        - 10,000-file directory enumeration benchmark

#include "Services/PluginHost.hpp"
#include "Services/PortableEnvironment.hpp"
#include "Shell/FilePickerInterceptor.hpp"
#include "Shell/ShellContextMenu.hpp"
#include "Shell/ShellEnumerator.hpp"
#include "Shell/ShellFileOperations.hpp"
#include "Shell/ThumbnailCache.hpp"
#include "Shell/WinUtils.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/SearchIndex.hpp"

#include <atomic>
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

    // §5 supply-chain gate: plugins shipped without a prior user approval must be refused.
    {
        services::PluginHost gate(env);
        gate.load_all();
        CHECK_EQ(gate.plugins().size(), size_t(0));
        CHECK_EQ(gate.pending_approvals().size(), size_t(3));
        for (const auto& p : gate.pending_approvals()) {
            CHECK_EQ(p.sha256_hex.size(), size_t(64));
            CHECK_TRUE(!p.plugin_id.empty());
        }
        // Approving only one leaves the other two blocked on the next scan.
        CHECK_TRUE(gate.approve_pending_plugin(0));
        CHECK_EQ(gate.pending_approvals().size(), size_t(2));
    }
    {
        services::PluginHost second_gate(env);
        second_gate.load_all();
        CHECK_EQ(second_gate.plugins().size(), size_t(1));
        CHECK_EQ(second_gate.pending_approvals().size(), size_t(2));
        // Approve the remaining two through the manifest-id keyed allowlist directly.
        const auto approve_by_manifest = [&env, &ext](const std::string& name) {
            const auto dll = env.plugins_dir() / name / (name + ext);
            std::string hex;
            if (shell::Win32ShellFileOperation::compute_file_sha256(core::PathUtils::to_utf8(dll), hex)) {
                env.settings().approved_plugin_hashes[name] = hex;
            }
        };
        approve_by_manifest("sample-preview");
        approve_by_manifest("template");
    }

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

void test_thumbnail_async_queue_and_icon_sets() {
    using namespace expstrap;
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_thumb_async_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    const core::RgbaColor accent{0xE8, 0x6C, 0x00, 0xFF};

    // §3.5: All 6 vector icon sets render deterministic bitmaps; px size is clamped to [16, 64].
    const std::string kIconSets[] = {"system", "fluent", "minimal-outline", "minimal-filled", "duotone", "flat-solid"};
    for (const auto& set : kIconSets) {
        const auto file_bmp = shell::ThumbnailCache::render_styled_icon(set, ".txt", false, 18, accent);
        CHECK_EQ(file_bmp.width, 18);
        CHECK_EQ(file_bmp.height, 18);
        bool any_alpha = false;
        for (size_t i = 3; i < file_bmp.bgra_pixels.size(); i += 4) {
            if (file_bmp.bgra_pixels[i] != 0) { any_alpha = true; break; }
        }
        CHECK_TRUE(any_alpha);
        const auto big_bmp = shell::ThumbnailCache::render_styled_icon(set, "", true, 512, accent); // clamped to 64
        CHECK_EQ(big_bmp.width, 64);
        CHECK_EQ(big_bmp.height, 64);
        const auto small_bmp = shell::ThumbnailCache::render_styled_icon(set, ".md", false, 4, accent); // clamped to 16
        CHECK_EQ(small_bmp.width, 16);
    }

    // Vector icon sets are served from RAM synchronously (<0.05 ms), never via the async worker.
    shell::ThumbnailCache tcache(tmp / "thumbcache");
    shell::RgbaIconBitmap ico;
    CHECK_TRUE(tcache.get_icon_fast_or_async("C:\\Docs\\readme.txt", false, false, "fluent", accent, ico));
    CHECK_EQ(ico.width, 18);
    const uint64_t completed_after_vector = tcache.completed_async_count();
    CHECK_TRUE(tcache.get_icon_fast_or_async("C:\\Docs", true, false, "duotone", accent, ico));
    CHECK_EQ(ico.width, 18);
    CHECK_EQ(tcache.completed_async_count(), completed_after_vector); // no worker jobs consumed

    // §1.2: "system" shell icons enqueue into the priority queue and complete off the UI thread.
    std::atomic<int> ready_pings{0};
    tcache.set_ready_callback([&ready_pings]() { ready_pings.fetch_add(1); });
    const uint64_t ep0 = tcache.current_viewport_epoch();
    CHECK_EQ(tcache.advance_viewport_epoch(), ep0 + 1);

    shell::RgbaIconBitmap placeholder;
    const uint64_t completed0 = tcache.completed_async_count();
    CHECK_TRUE(tcache.get_icon_fast_or_async("C:\\Apps\\expstrap.exe", false, false, "system", accent, placeholder)); // instant styled placeholder
    for (int i = 0; i < 300 && tcache.completed_async_count() == completed0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_TRUE(tcache.completed_async_count() > completed0);
    CHECK_TRUE(ready_pings.load() >= 1);

    // try_get_or_request_thumbnail_async: unknown image is a cache miss (returns false, enqueues) and never blocks.
    shell::RgbaIconBitmap th;
    const bool cache_hit = tcache.try_get_or_request_thumbnail_async(
        "C:\\Media\\nonexistent_photo_12345.png", 96, th, shell::ThumbnailPriority::Visible, false);
    CHECK_TRUE(!cache_hit);

    std::filesystem::remove_all(tmp, ec);
}

void test_three_tier_search_uses_local_index() {
    using namespace expstrap;
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_search_tier_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "sub", ec);
    {
        std::ofstream(tmp / "alpha_report.txt") << "alpha body";
        std::ofstream(tmp / "sub" / "beta_notes.md") << "beta body";
        std::ofstream(tmp / core::PathUtils::from_utf8("gamma_\xD0\xB4\xD0\xB0\xD0\xBD\xD0\xBD\xD1\x8B\xD0\xB5.txt")) << "cyrillic";
    }

    core::LocalSearchIndex idx;
    const size_t indexed = idx.index_directory(tmp, true);
    CHECK_TRUE(indexed >= size_t(3));

    const std::atomic<bool> cancel{false};
    core::SearchTier tier = core::SearchTier::LiveWalk;
    double elapsed_ms = 0.0;
    const auto parsed = core::SearchQuery::parse("alpha");
    const auto results = shell::ShellEnumerator::search_three_tier(
        tmp.string(), true, parsed, cancel, false, false, &idx, 100, &tier, &elapsed_ms);
    CHECK_TRUE(tier == core::SearchTier::LocalIndex);
    CHECK_TRUE(elapsed_ms < 50.0);
    CHECK_TRUE(results.size() >= size_t(1));

    // Unicode case-folded query hits the Cyrillic file name.
    const auto cyr = shell::ShellEnumerator::search_three_tier(
        tmp.string(), true, core::SearchQuery::parse("\xD0\xB4\xD0\xB0\xD0\xBD\xD0\xBD"), cancel, false, false, &idx, 100, &tier, &elapsed_ms);
    CHECK_TRUE(tier == core::SearchTier::LocalIndex);
    CHECK_TRUE(cyr.size() >= size_t(1));

    CHECK_TRUE(std::string(core::LocalSearchIndex::tier_badge_label(core::SearchTier::LocalIndex)).size() > 0);
    CHECK_TRUE(std::string(core::LocalSearchIndex::tier_badge_label(core::SearchTier::Everything)).size() > 0);

    std::filesystem::remove_all(tmp, ec);
}

void test_fast_first_paint_menu_and_tag_submenu() {
    using namespace expstrap;
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_fast_menu_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp, ec);

    services::PortableEnvironment env(tmp);
    env.initialize();

    core::MenuTargetContext ctx;
    ctx.kind = core::MenuSelectionKind::SingleFile;
    ctx.current_dir = tmp.string();
    ctx.selected_paths = {(tmp / "file.txt").string()};
    ctx.selected_all_files = true;

    shell::ShellContextMenuExtractor extractor;
    const auto built = extractor.build_fast_first_paint_menu(ctx, env.context_menu(), true);
    std::cout << "[Perf] Fast first-paint menu built in " << built.extraction_time_ms << " ms\n";
    CHECK_TRUE(built.extraction_time_ms < 5.0);
    CHECK_TRUE(built.items.size() >= size_t(8));

    // §2.1: Preview-in-Info-Panel + Multi-Rename built-ins must be present on file selections.
    bool found_qv = false, found_mr = false, found_tag = false;
    for (const auto& mi : built.items) {
        if (mi.id == "std:quick_view") found_qv = true;
        else if (mi.id == "std:multi_rename") found_mr = true;
        else if (mi.id == "std:tag_submenu") {
            found_tag = true;
            // §4.10: 6 color labels + clear action
            CHECK_EQ(mi.children.size(), size_t(7));
            bool found_red = false, found_orange = false, found_yellow = false, found_green = false,
                 found_blue = false, found_purple = false, found_clear = false;
            for (const auto& c : mi.children) {
                if (c.id == "std:tag:red") found_red = true;
                else if (c.id == "std:tag:orange") found_orange = true;
                else if (c.id == "std:tag:yellow") found_yellow = true;
                else if (c.id == "std:tag:green") found_green = true;
                else if (c.id == "std:tag:blue") found_blue = true;
                else if (c.id == "std:tag:purple") found_purple = true;
                else if (c.id == "std:tag:clear") found_clear = true;
            }
            CHECK_TRUE(found_red && found_orange && found_yellow && found_green && found_blue && found_purple && found_clear);
        }
    }
    CHECK_TRUE(found_qv);
    CHECK_TRUE(found_mr);
    CHECK_TRUE(found_tag);

    std::filesystem::remove_all(tmp, ec);
}

void test_file_picker_interceptor_helpers() {
    using namespace expstrap;
    // §5 EXPERIMENTAL file-dialog interception: pure helpers are unit-tested even though the WinEventHook is Windows-only.
    CHECK_EQ(static_cast<int>(shell::parse_file_dialog_scope("open-and-save")), static_cast<int>(shell::FileDialogScope::OpenAndSave));
    CHECK_EQ(static_cast<int>(shell::parse_file_dialog_scope("open-only")), static_cast<int>(shell::FileDialogScope::OpenOnly));
    CHECK_EQ(static_cast<int>(shell::parse_file_dialog_scope("save-only")), static_cast<int>(shell::FileDialogScope::SaveOnly));
    CHECK_EQ(static_cast<int>(shell::parse_file_dialog_scope("garbage")), static_cast<int>(shell::FileDialogScope::OpenAndSave));
    CHECK_TRUE(shell::file_dialog_kind_in_scope(shell::FileDialogKind::Open, shell::FileDialogScope::OpenAndSave));
    CHECK_TRUE(shell::file_dialog_kind_in_scope(shell::FileDialogKind::Save, shell::FileDialogScope::OpenAndSave));
    CHECK_TRUE(shell::file_dialog_kind_in_scope(shell::FileDialogKind::Open, shell::FileDialogScope::OpenOnly));
    CHECK_TRUE(!shell::file_dialog_kind_in_scope(shell::FileDialogKind::Save, shell::FileDialogScope::OpenOnly));
    CHECK_TRUE(shell::file_dialog_kind_in_scope(shell::FileDialogKind::Save, shell::FileDialogScope::SaveOnly));
    CHECK_TRUE(!shell::file_dialog_kind_in_scope(shell::FileDialogKind::Open, shell::FileDialogScope::SaveOnly));

    const auto exts = shell::parse_filter_extensions("PNG images (*.png;*.jpg;*.webp)");
    CHECK_EQ(exts.size(), size_t(3));
    CHECK_EQ(exts[0], ".png");
    CHECK_EQ(exts[1], ".jpg");
    CHECK_EQ(exts[2], ".webp");
    CHECK_TRUE(shell::parse_filter_extensions("All Files (*.*)").empty());
    CHECK_TRUE(shell::parse_filter_extensions("*.*").empty());
    const auto mixed = shell::parse_filter_extensions("Documents (*.txt;*.md;*.RTF)");
    CHECK_EQ(mixed.size(), size_t(3));
    CHECK_EQ(mixed[2], ".rtf");

    CHECK_TRUE(shell::matches_any_glob("photo.PNG", {".png"}));
    CHECK_TRUE(shell::matches_any_glob("photo.png", {".png", ".jpg"}));
    CHECK_TRUE(!shell::matches_any_glob("notes.txt", {".png", ".jpg"}));
    CHECK_TRUE(shell::matches_any_glob("anything.bin", {})); // empty filter = match all
    CHECK_TRUE(shell::glob_component_matches("a.jpg", "*.j?g"));
    CHECK_TRUE(!shell::glob_component_matches("a.jpeg", "*.j?g"));

    CHECK_EQ(static_cast<int>(shell::classify_dialog_button_caption("&Open")), static_cast<int>(shell::FileDialogKind::Open));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_button_caption("Open &Upload")), static_cast<int>(shell::FileDialogKind::Open));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_button_caption("&Save")), static_cast<int>(shell::FileDialogKind::Save));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_button_caption("Сохранить")), static_cast<int>(shell::FileDialogKind::Save));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_button_caption("відкрити")), static_cast<int>(shell::FileDialogKind::Open));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_filter_text("PNG images (*.png)")), static_cast<int>(shell::FileDialogKind::None));
    // Modern dialogs (no reachable IDOK): classification falls back to the dialog title
    CHECK_EQ(static_cast<int>(shell::classify_dialog_kind("Save As", "", "All files (*.*)")), static_cast<int>(shell::FileDialogKind::Save));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_kind("Save As — Notepad", "", "Text documents (*.txt)")), static_cast<int>(shell::FileDialogKind::Save));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_kind("Open", "", "All files (*.*)")), static_cast<int>(shell::FileDialogKind::Open));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_kind("Відкрити", "", "")), static_cast<int>(shell::FileDialogKind::Open));
    // Classic dialogs: OK button caption wins over the title
    CHECK_EQ(static_cast<int>(shell::classify_dialog_kind("Save As", "&Open", "")), static_cast<int>(shell::FileDialogKind::Open));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_kind("Open", "&Save", "")), static_cast<int>(shell::FileDialogKind::Save));
    // Title silent, filter smells like save => Save; otherwise Open default
    CHECK_EQ(static_cast<int>(shell::classify_dialog_kind("", "", "Save as (*.txt)")), static_cast<int>(shell::FileDialogKind::Save));
    CHECK_EQ(static_cast<int>(shell::classify_dialog_kind("", "", "PNG images (*.png)")), static_cast<int>(shell::FileDialogKind::Open));

    shell::FilePickerInterceptor::PickerLaunch launch;
    launch.kind = shell::FileDialogKind::Save;
    launch.parent_hwnd = "12345";
    launch.origin_x = 100; launch.origin_y = 200; launch.width = 640; launch.height = 480;
    launch.filter_text = "PNG \\\"quoted\\\" (*.png)";
    launch.default_name = "report.png";
    launch.title = "Save As";
    launch.initial_dir = "C:\\Users\\test\\Pictures";
    const std::wstring cmd = shell::FilePickerInterceptor::build_picker_command_line(launch, L"C:\\Apps\\expstrap\\expstrap.exe");
    std::string cmd8;
    for (wchar_t ch : cmd) cmd8.push_back(ch < 128 ? static_cast<char>(ch) : '?');
    CHECK_TRUE(cmd8.find("--picker-mode") != std::string::npos);
    CHECK_TRUE(cmd8.find("--mode=save") != std::string::npos);
    CHECK_TRUE(cmd8.find("--parent-hwnd=12345") != std::string::npos);
    CHECK_TRUE(cmd8.find("--origin=100,200,640,480") != std::string::npos);
    CHECK_TRUE(cmd8.find("--default-name=\"report.png\"") != std::string::npos);
    CHECK_TRUE(cmd8.find("--title=\"Save As\"") != std::string::npos);
    CHECK_TRUE(cmd8.find("\\\"quoted\\\"") == std::string::npos); // raw quotes in values must be degraded

    // AppSettings round-trip for the new experimental keys.
    core::AppSettings settings;
    settings.replace_file_dialogs = true;
    settings.file_dialog_scope = "open-only";
    const std::string dumped = settings.to_json_string();
    core::AppSettings restored;
    std::string err;
    CHECK_TRUE(core::AppSettings::from_json_string(dumped, restored, &err));
    CHECK_TRUE(restored.replace_file_dialogs);
    CHECK_EQ(restored.file_dialog_scope, "open-only");
    const core::AppSettings defaults;
    CHECK_TRUE(!defaults.replace_file_dialogs);
    CHECK_EQ(defaults.file_dialog_scope, "open-and-save");
}

void test_hresult_humanizer_and_ops_log() {
    using namespace expstrap;
    const std::string access_denied = shell::Win32ShellFileOperation::describe_hresult_human(static_cast<long>(0x80070005));
    bool mentions_access = access_denied.find("Access denied") != std::string::npos;
    CHECK_TRUE(mentions_access);
    const std::string locked = shell::Win32ShellFileOperation::describe_hresult_human(static_cast<long>(0x80070020));
    CHECK_TRUE(locked.find("locked") != std::string::npos);
    const std::string no_space = shell::Win32ShellFileOperation::describe_hresult_human(static_cast<long>(0x80070070));
    CHECK_TRUE(no_space.find("disk space") != std::string::npos);
    const std::string generic = shell::Win32ShellFileOperation::describe_hresult_human(static_cast<long>(0x12345678));
    CHECK_TRUE(generic.find("0x12345678") != std::string::npos);

    // §4.7: every file operation (even the POSIX fallback) is recorded in the ops log.
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_ops_log_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "dst", ec);
    const auto src = tmp / "src_file.txt";
    { std::ofstream(src, std::ios::binary) << "expstrap ops log probe"; }

    core::RotatingLogger logger(tmp / "logs" / "ops.log", 4 * 1024 * 1024, 3, true);
    shell::Win32ShellFileOperation ops(nullptr);
    ops.set_ops_logger(&logger);
    ops.set_use_windows_dialogs(false); // §1.6: POSIX/fallback path — FOF_NO_UI semantics never request native dialogs
    const auto res = ops.copy_items({core::PathUtils::to_utf8(src)}, core::PathUtils::to_utf8(tmp / "dst"),
                                     core::ConflictResolution::Overwrite, nullptr);
    CHECK_TRUE(res.success);

    const auto ops_log = tmp / "logs" / "ops.log";
    std::string log_text;
    {
        std::ifstream ifs(ops_log, std::ios::binary);
        log_text.assign(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
    }
    CHECK_TRUE(log_text.find("copy") != std::string::npos);

    std::filesystem::remove_all(tmp, ec);
}

} // namespace

int main() {
    test_registry_verbs_and_mnemonics();
    test_portable_env_plugins_and_menu_speed();
    test_10k_directory_enumeration_speed();
    test_dynamic_sample_plugins_loading();
    test_thumbnail_async_queue_and_icon_sets();
    test_three_tier_search_uses_local_index();
    test_fast_first_paint_menu_and_tag_submenu();
    test_hresult_humanizer_and_ops_log();
    test_file_picker_interceptor_helpers();

    std::cout << "Expstrap.Shell.Tests: " << g_passed << " assertions passed, "
              << g_failures << " failed.\n";
    return g_failures == 0 ? 0 : 1;
}
