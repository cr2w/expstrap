/// @file CoreTests.cpp
/// @brief Comprehensive unit tests for `Expstrap.Core`:
///        - Path normalization, `\\?\` long-path handling, `%ENV%`, `shell:`, `::{CLSID}`, breadcrumbs, autocomplete
///        - Context menu JSON schema, placeholder expansion, glob/target matching
///        - Theme JSON schema + all 13 built-in themes round-trip
///        - File operation coordinator + mock backend + undo/redo stack
///        - Virtualized list viewport math (10,000+ items), natural sort, search query syntax, fuzzy palette
///        - SHA-256 test vectors & built-in ZIP compress/extract round-trip

#include "Expstrap/Core/ContextMenuSchema.hpp"
#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/Json.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/PreviewDetector.hpp"
#include "Expstrap/Core/ThemeSchema.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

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

using namespace expstrap::core;

class MockFileOperationBackend final : public IFileOperationBackend {
public:
    std::vector<std::string> log;

    FileOpResult copy_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution,
        FileOpProgressCallback progress) override {
        FileOpResult r;
        for (size_t i = 0; i < sources.size(); ++i) {
            if (progress && !progress({"Copy", sources[i], i, sources.size(), 0, 0, false})) {
                r.success = false;
                r.aborted = true;
                return r;
            }
            const std::string dst = PathUtils::normalize_windows_path(
                std::string(destination_dir) + "\\" + PathUtils::file_name(sources[i]));
            log.push_back("copy:" + sources[i] + "->" + dst);
            r.produced_paths.push_back(dst);
        }
        return r;
    }

    FileOpResult move_items(
        const std::vector<std::string>& sources,
        std::string_view destination_dir,
        ConflictResolution,
        FileOpProgressCallback) override {
        FileOpResult r;
        for (const auto& s : sources) {
            const std::string dst = PathUtils::normalize_windows_path(
                std::string(destination_dir) + "\\" + PathUtils::file_name(s));
            log.push_back("move:" + s + "->" + dst);
            r.produced_paths.push_back(dst);
        }
        return r;
    }

    FileOpResult delete_items(
        const std::vector<std::string>& targets,
        bool recycle_bin,
        FileOpProgressCallback) override {
        for (const auto& t : targets) {
            log.push_back(std::string(recycle_bin ? "recycle:" : "perm_del:") + t);
        }
        return {};
    }

    FileOpResult rename_item(std::string_view target_path, std::string_view new_leaf_name) override {
        FileOpResult r;
        const std::string parent = PathUtils::parent_path(target_path);
        const std::string dst = PathUtils::normalize_windows_path(parent + "\\" + std::string(new_leaf_name));
        log.push_back("rename:" + std::string(target_path) + "->" + dst);
        r.produced_paths.push_back(dst);
        return r;
    }

    FileOpResult create_folder(std::string_view folder_path) override {
        log.push_back("mkdir:" + std::string(folder_path));
        return {true, false, {}, {std::string(folder_path)}};
    }

    FileOpResult create_empty_file(std::string_view file_path) override {
        log.push_back("touch:" + std::string(file_path));
        return {true, false, {}, {std::string(file_path)}};
    }
};

void test_path_utils() {
    CHECK_EQ(PathUtils::normalize_windows_path("c:/Users/Alice/./Documents/../Downloads/"), "C:\\Users\\Alice\\Downloads");
    CHECK_EQ(PathUtils::normalize_windows_path("  \"D:\\Projects\\expstrap\\src\\..\"  "), "D:\\Projects\\expstrap");
    CHECK_EQ(PathUtils::normalize_windows_path("\\\\nas01\\media\\movies\\..\\music"), "\\\\nas01\\media\\music");
    CHECK_EQ(PathUtils::to_extended_long_path("C:\\Deep\\Folder"), "\\\\?\\C:\\Deep\\Folder");
    CHECK_EQ(PathUtils::to_extended_long_path("\\\\nas01\\share\\file.txt"), "\\\\?\\UNC\\nas01\\share\\file.txt");
    CHECK_EQ(PathUtils::strip_extended_prefix("\\\\?\\UNC\\nas01\\share\\file.txt"), "\\\\nas01\\share\\file.txt");

    auto env_fn = [](std::string_view key) -> std::string {
        if (key == "APPDATA") return "C:\\Users\\Alice\\AppData\\Roaming";
        if (key == "WINDIR") return "C:\\Windows";
        return {};
    };
    CHECK_EQ(
        PathUtils::resolve_address_input("%APPDATA%/expstrap", "C:\\Users\\Alice", env_fn),
        "C:\\Users\\Alice\\AppData\\Roaming\\expstrap");
    CHECK_EQ(
        PathUtils::resolve_address_input("shell:Downloads", "C:\\Users\\Alice", env_fn),
        "C:\\Users\\Alice\\Downloads");
    CHECK_EQ(
        PathUtils::resolve_address_input("::{645FF040-5081-101B-9F08-00AA002F954E}", "C:\\Users\\Alice", env_fn),
        "shell:RecycleBinFolder");

    const auto crumbs = PathUtils::split_breadcrumbs("C:\\Users\\Alice\\Projects");
    CHECK_EQ(crumbs.size(), size_t(4));
    CHECK_EQ(crumbs[0].full_path, "C:\\");
    CHECK_EQ(crumbs[3].label, "Projects");
    CHECK_EQ(crumbs[3].full_path, "C:\\Users\\Alice\\Projects");

    const auto ac = PathUtils::suggest_completions(
        "C:\\Users\\Al",
        {"C:\\Users\\Alice", "C:\\Users\\Admin"},
        {"C:\\Users\\Alan\\Workspace"},
        5);
    CHECK_EQ(ac.size(), size_t(2));
    CHECK_EQ(ac[0], "C:\\Users\\Alice");
    CHECK_EQ(ac[1], "C:\\Users\\Alan\\Workspace");
}

void test_context_menu_schema() {
    const auto seeded = ContextMenuConfig::seeded_defaults();
    CHECK_TRUE(seeded.items.size() >= 6);

    const std::string json_str = seeded.to_json_string(2);
    ContextMenuConfig parsed;
    std::string err;
    CHECK_TRUE(ContextMenuConfig::from_json_string(json_str, parsed, &err));
    CHECK_EQ(parsed.items.size(), seeded.items.size());

    MenuTargetContext ctx;
    ctx.kind = MenuSelectionKind::SingleFile;
    ctx.current_dir = "C:\\Code\\expstrap";
    ctx.selected_paths = {"C:\\Code\\expstrap\\build.ps1"};
    ctx.selected_all_files = true;

    CustomMenuItem ps_item;
    ps_item.id = "run_ps";
    ps_item.label = "Run PowerShell Script";
    ps_item.command = "pwsh.exe";
    ps_item.args = "-File \"{path}\" -Name {name} -Ext {ext} -Count {selectionCount}";
    ps_item.working_dir = "{dir}";
    ps_item.match = "*.ps1;*.cs";

    CHECK_TRUE(ps_item.matches(ctx));
    const auto inv = ContextMenuConfig::prepare_invocation(ps_item, ctx);
    CHECK_EQ(inv.executable, "pwsh.exe");
    CHECK_EQ(inv.working_directory, "C:\\Code\\expstrap");
    CHECK_EQ(inv.arguments, "-File \"C:\\Code\\expstrap\\build.ps1\" -Name build.ps1 -Ext .ps1 -Count 1");
}

void test_theme_schema() {
    const auto builtins = ThemeDefinition::builtin_themes();
    CHECK_EQ(builtins.size(), size_t(13));

    bool has_default = false, has_amoled = false, has_xp = false, has_crt = false, has_ember = false;
    for (const auto& t : builtins) {
        if (t.id == "default") has_default = true;
        if (t.id == "amoled")  has_amoled  = true;
        if (t.id == "windows-xp") has_xp   = true;
        if (t.id == "crt-terminal") has_crt = true;
        if (t.id == "expstrap-original-1") has_ember = true;

        ThemeDefinition roundtrip;
        std::string err;
        CHECK_TRUE(ThemeDefinition::from_json_string(t.to_json_string(2), roundtrip, &err));
        CHECK_EQ(roundtrip.id, t.id);
        CHECK_EQ(roundtrip.colors.accent.to_hex(), t.colors.accent.to_hex());
    }
    CHECK_TRUE(has_default && has_amoled && has_xp && has_crt && has_ember);

    // Reject malformed hex color
    ThemeDefinition bad;
    std::string err;
    CHECK_TRUE(!ThemeDefinition::from_json_string(R"({"id":"bad","name":"Bad","colors":{"accent":"#ZZZZZZ"}})", bad, &err));
}

void test_file_ops_with_mocks() {
    MockFileOperationBackend mock;
    FileOperationCoordinator coord(mock);

    auto copy_res = coord.copy_items({"C:\\Src\\report.pdf"}, "D:\\Backup");
    CHECK_TRUE(copy_res.success);
    CHECK_TRUE(coord.can_undo());

    auto undo_res = coord.undo();
    CHECK_TRUE(undo_res.success);
    CHECK_TRUE(coord.can_redo());
    CHECK_EQ(mock.log.back(), "recycle:D:\\Backup\\report.pdf");

    auto redo_res = coord.redo();
    CHECK_TRUE(redo_res.success);
    CHECK_EQ(mock.log.back(), "copy:C:\\Src\\report.pdf->D:\\Backup\\report.pdf");

    auto ren_res = coord.rename_item("D:\\Backup\\report.pdf", "final.pdf");
    CHECK_TRUE(ren_res.success);
    coord.undo();
    CHECK_EQ(mock.log.back(), "rename:D:\\Backup\\final.pdf->D:\\Backup\\report.pdf");
}

void test_virtualization_and_search_and_perf() {
    // Benchmark sorting + virtualized slicing on 10,000 items (must be well under 300 ms)
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<FileEntry> ten_k;
    ten_k.reserve(10000);
    for (int i = 0; i < 10000; ++i) {
        FileEntry e;
        e.name = "asset_" + std::to_string(10000 - i) + ((i % 3 == 0) ? ".png" : ".txt");
        e.full_path = "C:\\Massive\\" + e.name;
        e.extension = PathUtils::extension_lower(e.name);
        e.is_directory = (i % 25 == 0);
        e.size_bytes = static_cast<uint64_t>(i) * 1536ull;
        e.modified_unix_sec = 1700000000ll + i;
        ten_k.push_back(std::move(e));
    }
    FileListEngine::sort_entries(ten_k, {"name", true, true});
    const auto slice = FileListEngine::compute_virtual_slice(ten_k.size(), 2800.0f, 700.0f, 28.0f, 1);
    const double elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();

    CHECK_TRUE(elapsed_ms < 300.0);
    CHECK_EQ(slice.first_index, size_t(100));
    CHECK_TRUE(slice.end_index <= size_t(130));
    CHECK_TRUE(ten_k.front().is_directory); // folders_first verified

    // Search query parser (`*.png size:>1mb`)
    const auto sq = SearchQuery::parse("*.png size:>1mb", 1700010000ll);
    int matched = 0;
    for (const auto& item : ten_k) {
        if (sq.matches(item)) ++matched;
    }
    CHECK_TRUE(matched > 0 && matched < 4000);

    // Fuzzy command palette
    const std::vector<CommandItem> cmds = {
        {"theme:amoled", "Apply Theme: AMOLED Black", "Theme", ""},
        {"view:dual",    "Toggle Dual-Pane Split View", "View", "F3"}
    };
    const auto ranked = FuzzyMatcher::filter_and_rank("amld", cmds);
    CHECK_EQ(ranked.size(), size_t(1));
    CHECK_EQ(ranked[0].item.id, "theme:amoled");
}

void test_sha256_and_zip() {
    // NIST SHA-256 vector for "abc"
    CHECK_EQ(
        Sha256::hash_string_hex("abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_zip_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "src" / "nested", ec);

    {
        std::ofstream(tmp / "src" / "hello.txt", std::ios::binary) << "expstrap zip payload 12345";
        std::ofstream(tmp / "src" / "nested" / "notes.md", std::ios::binary) << "# Heading\nBody line\n";
    }

    const auto zip_file = tmp / "archive.zip";
    std::string err;
    CHECK_TRUE(ZipArchive::compress_to_zip({tmp / "src"}, zip_file, &err));
    CHECK_TRUE(std::filesystem::exists(zip_file));

    const auto out_dir = tmp / "extracted";
    CHECK_TRUE(ZipArchive::extract_zip(zip_file, out_dir, &err));
    CHECK_TRUE(std::filesystem::exists(out_dir / "src" / "hello.txt"));
    CHECK_TRUE(std::filesystem::exists(out_dir / "src" / "nested" / "notes.md"));

    const auto prev = PreviewInspector::inspect_path(out_dir / "src" / "nested" / "notes.md");
    CHECK_TRUE(prev.type == PreviewType::Text);

    std::filesystem::remove_all(tmp, ec);
}

} // namespace

int main() {
    test_path_utils();
    test_context_menu_schema();
    test_theme_schema();
    test_file_ops_with_mocks();
    test_virtualization_and_search_and_perf();
    test_sha256_and_zip();

    std::cout << "Expstrap.Core.Tests: " << g_passed << " assertions passed, "
              << g_failures << " failed.\n";
    return g_failures == 0 ? 0 : 1;
}
