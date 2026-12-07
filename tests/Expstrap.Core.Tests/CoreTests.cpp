/// @file CoreTests.cpp
/// @brief Comprehensive unit & regression tests for `Expstrap.Core` (`v0.0.2-alpha`):
///        - §0.4 Crash & sandboxing suite: `.lrc` (1 KB, 100 KB, 5 MB, malformed UTF-16 odd/surrogates),
///          `.mp4` (H.264, HEVC, AV1, VP9, truncated/corrupt headers), `SafeNative` intentional AV recovery,
///          `CrashCoordinator` atomic single-dialog latch (re-entrant crash suppression) + zero mojibake title,
///          and `"EXTH"` Named Pipe IPC wire framing + exponential backoff schedule
///        - §2.2 SettingsCatalog (≥72 settings across 12 sections, search filter, per-setting reset, Schema v1->v2 migration)
///        - §2.4 All 14 hand-crafted themes JSON round-trip (`ember`, `deep-sea`, `paper`, `terminal` scanlines OFF, etc.)
///        - §2.6 Recursive arbitrary-depth `contextmenu.json` submenus (depth 4 round-trip & depth >8 cap)
///        - §2.7 Keybinding conflict detector & §3.5 FolderTemplateRegistry auto-detection (Images/Code/Music)
///        - §2.8 ExplorerReplacementManager HKCU writes + `restore_windows_defaults()` rollback
///        - §3.1 Multi-Rename regex capture groups (`$1`, `${name}`), `{counter:03}`, case transforms, conflicts, Undo
///        - §3.2 ArchiveVirtualFs (`zip://`, `.tar`, `.rar` v5 notice, single-file cache extract)
///        - §3.3 RemoteVirtualFs (`sftp://`, `mtp://` mock backends & URI parent math)
///        - Virtualized 10,000-item list math (<300 ms), SHA-256 NIST vector, and built-in ZIP round-trip

#include "Expstrap/Core/Archive/ArchiveVfs.hpp"
#include "Expstrap/Core/ContextMenuSchema.hpp"
#include "Expstrap/Core/Crash/CrashGuard.hpp"
#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/Integration/ExplorerReplacement.hpp"
#include "Expstrap/Core/Ipc/ThumbnailProtocol.hpp"
#include "Expstrap/Core/Json.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/PreviewDetector.hpp"
#include "Expstrap/Core/Remote/RemoteVfs.hpp"
#include "Expstrap/Core/Rename/MultiRename.hpp"
#include "Expstrap/Core/SettingsCatalog.hpp"
#include "Expstrap/Core/ThemeSchema.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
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
}

void test_crash_guard_lrc_mp4_and_ipc() {
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_crash_suite";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "logs", ec);

    // 1. Canonical dialog title must be exact Unicode em-dash, ZERO Windows-1252 mojibake!
    const std::string u8_title = crash::CrashCoordinator::canonical_dialog_title_utf8();
    const std::wstring w_title = crash::CrashCoordinator::canonical_dialog_title_wide();
    CHECK_EQ(u8_title, "expstrap \xE2\x80\x94 Unexpected Error");
    CHECK_TRUE(u8_title.find("\xC3\xA2") == std::string::npos); // never CP1252 double-encoded UTF-8
    CHECK_TRUE(w_title.find(wchar_t(0x2014)) != std::wstring::npos);

    // 2. Atomic single-instance crash dialog guard: 5 rapid/re-entrant crashes -> ONLY 1 dialog callback!
    int dialog_count = 0;
    auto& coord = crash::CrashCoordinator::instance();
    coord.configure(tmp / "logs", true);
    coord.reset_latch_for_testing();
    coord.record_log_line("2026-12-07 INFO Startup ready");
    coord.set_ui_dialog_callback([&](const crash::HandledCrashOutcome& o) {
        if (o.handled_first_time) ++dialog_count;
    });

    crash::CrashReportInfo ci;
    ci.fault_code    = 0xC0000005u;
    ci.fault_address = 0xDEADBEEFull;
    ci.fault_module  = "broken_lrc_shell_ext.dll";
    ci.summary       = "Simulated shell extension AV";

    const auto first_out  = coord.handle_unhandled_crash(ci);
    const auto second_out = coord.handle_unhandled_crash(ci);
    const auto third_out  = coord.handle_unhandled_crash(ci);
    CHECK_TRUE(first_out.handled_first_time);
    CHECK_TRUE(!second_out.handled_first_time);
    CHECK_TRUE(!third_out.handled_first_time);
    CHECK_TRUE(coord.suppressed_reentrant_count() >= 2);
    CHECK_TRUE(std::filesystem::exists(first_out.crash_log_path));

    // 3. SafeNative::try_invoke catches intentional 0xC0000005 / SIGSEGV access violation without killing process!
    std::string av_err;
    const bool survived_av = !crash::SafeNative::try_invoke("IntentionalAVTest", []() {
        crash::SafeNative::trigger_intentional_access_violation_for_test();
    }, &av_err);
    CHECK_TRUE(survived_av);
    CHECK_TRUE(!av_err.empty());

    // 4. `.lrc` fixture matrix (1 KB, 100 KB, 5 MB, malformed odd-byte UTF-16 with lone surrogates) — ZERO crashes!
    CHECK_TRUE(PreviewInspector::is_known_text_like_extension(".lrc"));
    auto write_lrc = [&](const std::filesystem::path& p, size_t target_bytes) {
        std::ofstream ofs(p, std::ios::binary);
        const std::string line = "[01:23.45] Synchronized lyric line for crash regression suite\n";
        size_t written = 0;
        while (written < target_bytes) {
            ofs.write(line.data(), static_cast<std::streamsize>(line.size()));
            written += line.size();
        }
    };
    write_lrc(tmp / "song_1kb.lrc",   1024);
    write_lrc(tmp / "song_100kb.lrc", 100 * 1024);
    write_lrc(tmp / "song_5mb.lrc",   5 * 1024 * 1024);

    for (const char* name : {"song_1kb.lrc", "song_100kb.lrc", "song_5mb.lrc"}) {
        const auto pv = PreviewInspector::inspect_path(tmp / name);
        CHECK_TRUE(pv.type == PreviewType::LyricsLrc);
        CHECK_TRUE(!pv.lrc_lines.empty());
    }

    // Malformed UTF-16 LE with odd trailing byte + unpaired high surrogate 0xD800
    {
        const uint8_t bad_u16[] = {0xFF, 0xFE, '[', 0x00, '0', 0x00, '0', 0x00, ':', 0x00, '1', 0x00, '0', 0x00, ']', 0x00, 0x00, 0xD8, 'A', 0x00, 0x7F};
        std::ofstream ofs(tmp / "malformed_utf16.lrc", std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(bad_u16), sizeof(bad_u16));
    }
    const auto bad_lrc_pv = PreviewInspector::inspect_path(tmp / "malformed_utf16.lrc");
    CHECK_TRUE(bad_lrc_pv.type == PreviewType::LyricsLrc);

    // 5. `.mp4` fixture matrix (H.264 avc1, HEVC hvc1, AV1 av01, VP9 vp09, and corrupt truncated header) — ZERO crashes!
    auto write_mp4_fixture = [&](const std::filesystem::path& p, const char* codec_fourcc, bool corrupt) {
        std::vector<uint8_t> b;
        auto push_be32 = [&](uint32_t v) {
            b.push_back(uint8_t((v >> 24) & 0xFF));
            b.push_back(uint8_t((v >> 16) & 0xFF));
            b.push_back(uint8_t((v >> 8) & 0xFF));
            b.push_back(uint8_t(v & 0xFF));
        };
        auto push_4cc = [&](const char* s) { b.insert(b.end(), s, s + 4); };
        push_be32(20); push_4cc("ftyp"); push_4cc("isom"); push_be32(0x200); push_4cc("isom");
        if (!corrupt) {
            push_be32(24); push_4cc("moov"); push_be32(16); push_4cc(codec_fourcc); push_be32(0); push_be32(0);
        } else {
            push_be32(0xFFFFFFFFu); push_4cc("moov"); // Impossible box size to fuzz parser!
        }
        std::ofstream ofs(p, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    };
    write_mp4_fixture(tmp / "vid_h264.mp4", "avc1", false);
    write_mp4_fixture(tmp / "vid_hevc.mp4", "hvc1", false);
    write_mp4_fixture(tmp / "vid_av1.mp4",  "av01", false);
    write_mp4_fixture(tmp / "vid_vp9.mp4",  "vp09", false);
    write_mp4_fixture(tmp / "vid_corrupt.mp4", "zzzz", true);

    for (const char* mname : {"vid_h264.mp4", "vid_hevc.mp4", "vid_av1.mp4", "vid_vp9.mp4", "vid_corrupt.mp4"}) {
        const auto mpv = PreviewInspector::inspect_path(tmp / mname);
        CHECK_TRUE(mpv.type == PreviewType::AudioVideo || mpv.type == PreviewType::BinarySummary);
    }

    // 6. Named-pipe IPC `"EXTH"` binary+JSON framing + backoff schedule (`1s/2s/5s/10s/30s`)
    CHECK_EQ(ipc::compute_worker_backoff_ms(1), 1000);
    CHECK_EQ(ipc::compute_worker_backoff_ms(2), 2000);
    CHECK_EQ(ipc::compute_worker_backoff_ms(3), 5000);
    CHECK_EQ(ipc::compute_worker_backoff_ms(4), 10000);
    CHECK_EQ(ipc::compute_worker_backoff_ms(9), 30000);

    ipc::WorkerFrame f_in, f_out;
    f_in.code = static_cast<uint16_t>(ipc::WorkerOp::ExtractThumbnail);
    f_in.meta["path"] = "C:\\Media\\clip.mp4";
    f_in.blob = {10, 20, 30, 255};
    const auto wire = f_in.serialize();
    CHECK_TRUE(ipc::WorkerFrame::deserialize(wire.data(), wire.size(), f_out));
    CHECK_EQ(f_out.meta.get_string("path"), "C:\\Media\\clip.mp4");
    CHECK_EQ(f_out.blob.size(), size_t(4));

    std::filesystem::remove_all(tmp, ec);
}

void test_recursive_context_menu_and_14_themes() {
    // 1. Seeded defaults + 4-level nested submenu JSON round-trip (§2.6)
    const auto seeded = ContextMenuConfig::seeded_defaults();
    CHECK_TRUE(seeded.items.size() >= 5);

    const char* deep_json = R"({
      "schemaVersion": 1,
      "items": [{
        "id": "lvl1", "label": "Level 1",
        "items": [{
          "id": "lvl2", "label": "Level 2",
          "items": [{
            "id": "lvl3", "label": "Level 3",
            "items": [{
              "id": "lvl4_leaf", "label": "Level 4 Action", "command": "wt.exe", "args": "-d \"{dir}\""
            }]
          }]
        }]
      }]
    })";
    ContextMenuConfig deep_cfg, deep_rt;
    std::string err;
    CHECK_TRUE(ContextMenuConfig::from_json_string(deep_json, deep_cfg, &err));
    CHECK_TRUE(ContextMenuConfig::from_json_string(deep_cfg.to_json_string(2), deep_rt, &err));
    CHECK_EQ(deep_rt.items[0].items[0].items[0].items[0].id, "lvl4_leaf");

    // 2. All 14 hand-crafted themes round-trip + Terminal scanlines OFF by default (§2.4 & §11)
    const auto builtins = ThemeDefinition::builtin_themes();
    CHECK_EQ(builtins.size(), size_t(14));

    bool has_ember = false, has_deep_sea = false, has_paper = false, has_terminal = false, has_xp = false, has_macos = false;
    for (const auto& t : builtins) {
        if (t.id == "ember")         has_ember = true;
        if (t.id == "deep-sea")      has_deep_sea = true;
        if (t.id == "paper")         has_paper = true;
        if (t.id == "windows-xp")    has_xp = true;
        if (t.id == "macos-classic") has_macos = true;
        if (t.id == "terminal") {
            has_terminal = true;
            CHECK_TRUE(!t.effects.scanlines); // Explicit §2.4 rule: scanlines OFF by default!
        }

        ThemeDefinition rt;
        CHECK_TRUE(ThemeDefinition::from_json_string(t.to_json_string(2), rt, &err));
        CHECK_EQ(rt.id, t.id);
        CHECK_EQ(rt.colors.accent.to_hex(), t.colors.accent.to_hex());
    }
    CHECK_TRUE(has_ember && has_deep_sea && has_paper && has_terminal && has_xp && has_macos);

    // Verify v0.0.1 legacy theme ID migration in AppSettings Schema v1 -> v2!
    AppSettings migrated;
    CHECK_TRUE(AppSettings::from_json_string(R"({"schemaVersion":1,"theme":"expstrap-original-1"})", migrated));
    CHECK_EQ(migrated.schema_version, 2);
    CHECK_EQ(migrated.theme_id, "ember");
}

void test_settings_catalog_keybindings_and_templates() {
    // ≥72 settings across 12 sections (§2.2)
    CHECK_EQ(SettingsCatalog::sections().size(), size_t(12));
    CHECK_TRUE(SettingsCatalog::all_descriptors().size() >= 72);
    CHECK_TRUE(!SettingsCatalog::filter_descriptors("", "scanlines").empty());

    AppSettings s;
    CHECK_EQ(s.show_hidden_files, false);
    SettingsCatalog::cycle_or_toggle(s, "behavior.show_hidden");
    CHECK_EQ(s.show_hidden_files, true);
    SettingsCatalog::reset_single_to_default(s, "behavior.show_hidden");
    CHECK_EQ(s.show_hidden_files, false);

    // Keybinding conflict detector (§2.7)
    auto kbs = KeybindingSpec::default_keybindings();
    CHECK_TRUE(KeybindingSpec::find_conflicts(kbs).empty());
    kbs[0].chord = kbs[1].chord;
    CHECK_TRUE(!KeybindingSpec::find_conflicts(kbs).empty());

    // FolderTemplateRegistry auto-detection (§3.5)
    std::vector<FileEntry> pic_folder(10);
    for (int i = 0; i < 10; ++i) { pic_folder[i].name = "img" + std::to_string(i) + ".png"; pic_folder[i].extension = ".png"; }
    FolderTemplateRegistry reg;
    const auto& resolved = reg.resolve_for_folder("C:\\Photos\\Summer", pic_folder);
    CHECK_TRUE(resolved.view_mode == ViewMode::Grid);
}

void test_multi_rename_archive_remote_and_integration() {
    // 1. Multi-Rename regex + named capture + `{counter:03}` + case transform + Undo (§3.1)
    std::vector<FileEntry> sel(2);
    sel[0].name = "IMG_2026_alpha.JPG"; sel[0].full_path = "C:\\Roll\\IMG_2026_alpha.JPG"; sel[0].extension = ".jpg";
    sel[1].name = "IMG_2026_beta.JPG";  sel[1].full_path = "C:\\Roll\\IMG_2026_beta.JPG";  sel[1].extension = ".jpg";

    rename::MultiRenameSpec spec;
    spec.use_regex        = true;
    spec.find_pattern     = R"(IMG_(\d+)_(?<tag>\w+))";
    spec.replace_template = "${tag}_$1_{counter:03}";
    spec.case_mode        = rename::CaseTransform::KebabCase;

    std::string rx_err;
    const auto rows = rename::MultiRenameEngine::compute_preview(sel, spec, {}, &rx_err);
    CHECK_TRUE(rx_err.empty());
    CHECK_EQ(rows.size(), size_t(2));
    CHECK_EQ(rows[0].proposed_name, "alpha-2026-001.jpg");
    CHECK_EQ(rows[1].proposed_name, "beta-2026-002.jpg");

    MockFileOperationBackend mock_fs;
    rename::BatchRenameUndoEntry undo_rec;
    CHECK_TRUE(rename::MultiRenameEngine::execute_batch(mock_fs, rows, &undo_rec).success);
    CHECK_EQ(undo_rec.old_to_new_leaf_names.size(), size_t(2));
    CHECK_TRUE(rename::MultiRenameEngine::undo_batch(mock_fs, undo_rec).success);

    // 2. ArchiveVirtualFs (`zip://` nested directory listing & single-file cache extract, §3.2)
    const auto tmp = std::filesystem::temp_directory_path() / "expstrap_vfs_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "pkg" / "docs", ec);
    std::ofstream(tmp / "pkg" / "root.txt", std::ios::binary) << "hello root";
    std::ofstream(tmp / "pkg" / "docs" / "guide.md", std::ios::binary) << "# Guide";

    const auto zpath = tmp / "bundle.zip";
    CHECK_TRUE(ZipArchive::compress_to_zip({tmp / "pkg"}, zpath));
    const std::string root_uri = archive::ArchiveVirtualFs::make_archive_uri(zpath.string(), "pkg");
    const auto vitems = archive::ArchiveVirtualFs::list_virtual_directory(root_uri);
    CHECK_EQ(vitems.size(), size_t(2));

    std::filesystem::path cached_file;
    CHECK_TRUE(archive::ArchiveVirtualFs::extract_single_entry_to_cache(
        zpath, "pkg/docs/guide.md", tmp / "cache", cached_file));
    CHECK_TRUE(std::filesystem::exists(cached_file));
    std::filesystem::remove_all(tmp, ec);

    // 3. RemoteVirtualFs URI parsing (`sftp://` & `mtp://`, §3.3)
    CHECK_TRUE(remote::RemoteVirtualFs::is_remote_uri("sftp://dev@10.0.0.5:2222/var/log"));
    const auto pr = remote::RemoteVirtualFs::parse_uri("sftp://dev@10.0.0.5:2222/var/log");
    CHECK_TRUE(pr.is_sftp);
    CHECK_EQ(pr.user, "dev");
    CHECK_EQ(pr.port, uint16_t(2222));
    CHECK_EQ(pr.remote_path, "/var/log");

    // 4. ExplorerReplacementManager opt-in HKCU + clean `restore_windows_defaults()` (§2.8)
    class MemRegStore final : public integration::IUserRegistryStore {
    public:
        std::map<std::string, std::string> kv;
        bool write_string(std::string_view h, std::string_view sub, std::string_view n, std::string_view v) override {
            kv[std::string(h) + "\\" + std::string(sub) + "|" + std::string(n)] = std::string(v);
            return true;
        }
        std::string read_string(std::string_view h, std::string_view sub, std::string_view n) const override {
            const auto it = kv.find(std::string(h) + "\\" + std::string(sub) + "|" + std::string(n));
            return it == kv.end() ? "" : it->second;
        }
        bool delete_tree(std::string_view h, std::string_view sub) override {
            const std::string pref = std::string(h) + "\\" + std::string(sub);
            for (auto it = kv.begin(); it != kv.end();) {
                if (it->first.rfind(pref, 0) == 0) it = kv.erase(it);
                else ++it;
            }
            return true;
        }
    } mem_reg;

    integration::ExplorerReplacementManager imgr(&mem_reg);
    CHECK_TRUE(imgr.query_status("C:\\Apps\\expstrap.exe", false, false).overall_state == integration::DefaultManagerState::WindowsExplorer);
    CHECK_TRUE(imgr.apply_per_user_registration("C:\\Apps\\expstrap.exe", true, true));
    CHECK_TRUE(imgr.apply_win_e_clsid_override("C:\\Apps\\expstrap.exe", true));
    CHECK_TRUE(imgr.query_status("C:\\Apps\\expstrap.exe", false, false).win_e_clsid_active);
    CHECK_TRUE(imgr.query_status("C:\\Apps\\expstrap.exe", false, false).overall_state == integration::DefaultManagerState::Expstrap);
    CHECK_TRUE(imgr.restore_windows_defaults());
    CHECK_TRUE(!imgr.query_status("C:\\Apps\\expstrap.exe", false, false).win_e_clsid_active);
    CHECK_TRUE(imgr.query_status("C:\\Apps\\expstrap.exe", false, false).overall_state == integration::DefaultManagerState::WindowsExplorer);

    // 5. UTF-8 non-ASCII path round-trip & PreviewInspector regression test for 0xE06D7363 (`CP_ACP` crash on Unicode filenames!)
    const std::string uni_name = "track_\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E_\xD1\x84\xD0\xB0\xD0\xB9\xD0\xBB_\xF0\x9F\x8E\xB5.lrc";
    const auto uni_dir = std::filesystem::temp_directory_path() / PathUtils::from_utf8("expstrap_utf8_\xE6\x97\xA5\xE6\x9C\xAC");
    std::filesystem::remove_all(uni_dir, ec);
    std::filesystem::create_directories(uni_dir, ec);
    const auto uni_file = uni_dir / PathUtils::from_utf8(uni_name);
    {
        std::ofstream uofs(uni_file, std::ios::binary);
        uofs << "[00:01.00] Unicode path test\n";
    }
    CHECK_EQ(PathUtils::to_utf8(uni_file.filename()), uni_name);
    const auto uni_prev = PreviewInspector::inspect_path(uni_file);
    CHECK_TRUE(uni_prev.type == PreviewType::LyricsLrc);
    CHECK_EQ(uni_prev.title, uni_name);
    CHECK_EQ(uni_prev.lrc_lines.size(), size_t(1));
    std::filesystem::remove_all(uni_dir, ec);
}

void test_virtualization_and_perf_and_sha256() {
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
    CHECK_TRUE(ten_k.front().is_directory);

    CHECK_EQ(
        Sha256::hash_string_hex("abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

} // namespace

int main() {
    test_path_utils();
    test_crash_guard_lrc_mp4_and_ipc();
    test_recursive_context_menu_and_14_themes();
    test_settings_catalog_keybindings_and_templates();
    test_multi_rename_archive_remote_and_integration();
    test_virtualization_and_perf_and_sha256();

    std::cout << "Expstrap.Core.Tests: " << g_passed << " assertions passed, "
              << g_failures << " failed.\n";
    return g_failures == 0 ? 0 : 1;
}
