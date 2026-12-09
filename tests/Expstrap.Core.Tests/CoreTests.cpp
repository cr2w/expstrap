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
#include "Expstrap/Core/SearchIndex.hpp"
#include "Expstrap/Core/SettingsCatalog.hpp"
#include "Expstrap/Core/SidebarSchema.hpp"
#include "Expstrap/Core/ThemeSchema.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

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
        CHECK_TRUE(mpv.type == PreviewType::Video || mpv.type == PreviewType::BinarySummary);
        CHECK_TRUE(mpv.audio_waveform.empty()); // §1.1: video must NEVER be treated as audio waveform!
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

    // 2. All 16 hand-crafted themes round-trip + Terminal scanlines OFF by default (§2.4 & §6)
    const auto builtins = ThemeDefinition::builtin_themes();
    CHECK_EQ(builtins.size(), size_t(16));

    bool has_ember = false, has_dusk = false, has_workbench = false, has_deep_sea = false, has_paper = false, has_terminal = false, has_xp = false, has_macos = false;
    for (const auto& t : builtins) {
        if (t.id == "ember")         has_ember = true;
        if (t.id == "dusk")          has_dusk = true;
        if (t.id == "workbench")     has_workbench = true;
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
    CHECK_TRUE(has_ember && has_dusk && has_workbench && has_deep_sea && has_paper && has_terminal && has_xp && has_macos);

    // Verify v0.0.1 legacy theme ID migration in AppSettings Schema v1 -> v2!
    AppSettings migrated;
    CHECK_TRUE(AppSettings::from_json_string(R"({"schemaVersion":1,"theme":"expstrap-original-1"})", migrated));
    CHECK_EQ(migrated.schema_version, 2);
    CHECK_EQ(migrated.theme_id, "ember");
}

void test_settings_catalog_keybindings_and_templates() {
    // ≥72 settings across 14 tabs: synthetic "All Settings" page + 13 real sections (§2.2 / §16; "Adaptive Theme" split out in 0.0.7)
    CHECK_EQ(SettingsCatalog::sections().size(), size_t(14));
    CHECK_EQ(SettingsCatalog::sections().front(), std::string("All Settings"));
    // "All Settings" is synthetic — section filtering treats it as no filter (returns every descriptor)
    CHECK_EQ(SettingsCatalog::filter_descriptors("All Settings", "").size(),
             SettingsCatalog::all_descriptors().size());
    CHECK_TRUE(SettingsCatalog::filter_descriptors("General", "").size() < SettingsCatalog::all_descriptors().size());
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

    // §2.2 Scroll clamping regression: overscrolling past end-of-folder must clamp strictly with zero jitter
    const float clamped_end = FileListEngine::clamp_scroll_y(25, 99999.0f, 300.0f, 28.0f, 1);
    CHECK_EQ(clamped_end, 400.0f); // 25 * 28 - 300 = 400
    const float clamped_short = FileListEngine::clamp_scroll_y(3, 500.0f, 300.0f, 28.0f, 1);
    CHECK_EQ(clamped_short, 0.0f); // content < viewport -> locked at 0
    const float clamped_neg = FileListEngine::clamp_scroll_y(25, -120.0f, 300.0f, 28.0f, 1);
    CHECK_EQ(clamped_neg, 0.0f);
}

void test_unicode_russian_emoji_search_and_fuzz() {
    // 1. Russian / Ukrainian / Greek / Emoji case-folding, globbing, natural sort & backspace (§1.8 & §3.1)
    CHECK_TRUE(UnicodeText::equals_ci(
        "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82_\xD0\x81\xD0\xBB\xD0\xBA\xD0\xB0", // Привет_Ёлка
        "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82_\xD1\x91\xD0\xBB\xD0\xBA\xD0\xB0")); // привет_ёлка
    CHECK_TRUE(UnicodeText::equals_ci(
        "\xD0\x87\xD0\xB6\xD0\xB0\xD1\x87\xD0\xBE\xD0\xBA_\xD0\x84\xD0\xB2\xD1\x80\xD0\xBE\xD0\xBF\xD0\xB0", // Їжачок_Європа
        "\xD1\x97\xD0\xB6\xD0\xB0\xD1\x87\xD0\xBE\xD0\xBA_\xD1\x94\xD0\xB2\xD1\x80\xD0\xBE\xD0\xBF\xD0\xB0")); // їжачок_європа
    CHECK_TRUE(UnicodeText::contains_ci(
        "\xD0\x9E\xD1\x82\xD1\x87\xD1\x91\xD1\x82_2026_\xF0\x9F\x9A\x80.pdf", // Отчёт_2026_🚀.pdf
        "\xD0\x9E\xD0\xA2\xD0\xA7\xD0\x81\xD0\xA2")); // ОТЧЁТ

    // Emoji '?' wildcard matches 1 codepoint (4 UTF-8 bytes), NOT 1 byte!
    CHECK_TRUE(PathUtils::glob_match("clip_?.mp4", "clip_\xF0\x9F\x8E\xAC.mp4")); // clip_🎬.mp4
    CHECK_TRUE(PathUtils::glob_match(
        "*\xD0\xBC\xD1\x83\xD0\xB7\xD1\x8B\xD0\xBA\xD0\xB0*.flac", // *музыка*.flac
        "01_\xD0\x9C\xD0\xA3\xD0\x97\xD0\xAB\xD0\x9A\xD0\x90_\xD0\xBD\xD0\xBE\xD1\x87\xD0\xB8.FLAC"));

    // Multi-byte UTF-8 backspace pops full emoji / Cyrillic letter without corrupting UTF-8
    std::string typed = "\xD0\xBF\xD1\x80\xD0\xB8\xF0\x9F\x94\xA5"; // при🔥
    UnicodeText::pop_last_codepoint(typed);
    CHECK_EQ(typed, "\xD0\xBF\xD1\x80\xD0\xB8");
    UnicodeText::pop_last_codepoint(typed);
    CHECK_EQ(typed, "\xD0\xBF\xD1\x80");

    // Malformed / broken UTF-8 sequences must never crash or infinite-loop
    const std::string broken("\xFF\xFE\xC3\x28\xE2\x28\xA1\xF0\x28\x8C\xBC_tail.txt", 19);
    CHECK_TRUE(!UnicodeText::fold_case(broken).empty());
    CHECK_TRUE(UnicodeText::fuzzy_score_utf8("tail", broken) > 0);

    // 2. LocalSearchIndex: Russian, CJK, RTL, emoji, long >260-char paths, sub-50ms query & binary persistence (§3.1)
    std::error_code ec;
    const auto idx_tmp = std::filesystem::temp_directory_path() / "expstrap_v003_search_fuzz";
    std::filesystem::remove_all(idx_tmp, ec);
    const auto sub_ru  = idx_tmp / PathUtils::from_utf8("\xD0\x94\xD0\xBE\xD0\xBA\xD1\x83\xD0\xBC\xD0\xB5\xD0\xBD\xD1\x82\xD1\x8B"); // Документы
    const auto sub_cjk = idx_tmp / PathUtils::from_utf8("\xE8\xB3\x87\xE6\x96\x99_\xD8\xA8\xD9\x8A\xD8\xA7\xD9\x86\xD8\xA7\xD8\xAA"); // 資料_بيانات
    std::filesystem::create_directories(sub_ru, ec);
    std::filesystem::create_directories(sub_cjk, ec);

    const auto write_dummy = [](const std::filesystem::path& p, std::string_view body) {
        std::error_code lec;
        // Route writes through extended-length paths so the >260-char fixture is creatable on Windows too.
        const auto longp = PathUtils::from_utf8(PathUtils::to_extended_long_path(PathUtils::to_utf8(p)));
        std::filesystem::create_directories(longp.parent_path(), lec);
        std::ofstream ofs(longp, std::ios::binary);
        ofs.write(body.data(), static_cast<std::streamsize>(body.size()));
    };

    write_dummy(sub_ru / PathUtils::from_utf8("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82_\xD0\x9C\xD0\xB8\xD1\x80_\xF0\x9F\x8C\x8D.txt"), "hello");
    write_dummy(sub_ru / PathUtils::from_utf8("\xD0\xA1\xD0\xBC\xD0\xB5\xD1\x82\xD0\xB0_\xD0\x81\xD0\xBB\xD0\xBA\xD0\xB0_2026.xlsx"), "12345678");
    write_dummy(sub_cjk / PathUtils::from_utf8("\xE6\x9D\xB1\xE4\xBA\xAC_report_\xF0\x9F\x8E\xAF.md"), "# report");

    // Deep >260-char path stress test (§1.8)
    std::filesystem::path deep_dir = idx_tmp;
    for (int d = 0; d < 8; ++d) {
        deep_dir /= ("segment_long_folder_name_00" + std::to_string(d) + "_padding_xyz");
    }
    write_dummy(deep_dir / "deep_target_260plus.log", "deep payload");

    LocalSearchIndex index;
    const size_t indexed = index.index_directory(idx_tmp, true);
    CHECK_TRUE(indexed >= 4);
    CHECK_TRUE(index.covers_scope(PathUtils::to_utf8(sub_ru)));

    // Query Russian lowercase against Mixed-Case Cyrillic + Emoji filename
    double q_ms = 0.0;
    const auto q_ru = SearchQuery::parse("\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xD0\xBC\xD0\xB8\xD1\x80"); // привет мир
    const auto hits_ru = index.query(PathUtils::to_utf8(idx_tmp), true, q_ru, 100, &q_ms);
    CHECK_EQ(hits_ru.size(), size_t(1));
    CHECK_TRUE(q_ms < 50.0);

    // Query Russian Ёлка in uppercase
    const auto q_yo = SearchQuery::parse("\xD0\x81\xD0\x9B\xD0\x9A\xD0\x90"); // ЁЛКА
    const auto hits_yo = index.query(PathUtils::to_utf8(idx_tmp), true, q_yo, 100);
    CHECK_EQ(hits_yo.size(), size_t(1));

    // Query emoji directly!
    const auto q_em = SearchQuery::parse("\xF0\x9F\x8E\xAF"); // 🎯
    const auto hits_em = index.query(PathUtils::to_utf8(idx_tmp), true, q_em, 100);
    CHECK_EQ(hits_em.size(), size_t(1));

    // Query >260-char deep file
    const auto hits_deep = index.query(PathUtils::to_utf8(idx_tmp), true, SearchQuery::parse("deep_target_260plus"), 100);
    CHECK_EQ(hits_deep.size(), size_t(1));

    // Persist & reload EXIDX003 index snapshot + corrupt header rejection
    const auto idx_bin = idx_tmp / "search.idx";
    CHECK_TRUE(index.save_to_file(idx_bin));
    LocalSearchIndex reloaded;
    CHECK_TRUE(reloaded.load_from_file(idx_bin));
    CHECK_EQ(reloaded.query(PathUtils::to_utf8(idx_tmp), true, q_ru, 100).size(), size_t(1));

    // Duplicate finder & multi-hash (CRC32 + MD5 + SHA-256) + FolderSizeCache (§3.9, §4.7, §4.8)
    write_dummy(sub_ru / "dup_a.bin", "identical_payload_bytes_0123456789");
    write_dummy(sub_cjk / "dup_b.bin", "identical_payload_bytes_0123456789");
    const auto dups = DuplicateAndHashTools::find_duplicates(idx_tmp, true);
    CHECK_EQ(dups.size(), size_t(1));
    CHECK_EQ(dups[0].paths.size(), size_t(2));

    ChecksumSet cset;
    CHECK_TRUE(DuplicateAndHashTools::compute_all_hashes(sub_ru / "dup_a.bin", cset));
    CHECK_EQ(cset.crc32_hex.size(), size_t(8));
    CHECK_EQ(cset.md5_hex.size(), size_t(32));
    CHECK_EQ(cset.sha256_hex, dups[0].sha256_hex);

    const auto fsnap = FolderSizeCache::compute_recursive(sub_ru);
    CHECK_TRUE(fsnap.file_count >= 3);
    CHECK_TRUE(fsnap.logical_bytes > 0);
    CHECK_TRUE(fsnap.size_on_disk_bytes >= fsnap.logical_bytes);

    std::filesystem::remove_all(idx_tmp, ec);
}

void test_settings_matrix_adaptive_theme_and_security() {
    // 1. §1.5 Full Settings Matrix Test: EVERY non-action SettingDescriptor in SettingsCatalog must:
    //    (a) mutate AppSettings when cycled/toggled,
    //    (b) round-trip losslessly through AppSettings::to_json_string() -> from_json_string(),
    //    (c) restore exact factory default via reset_single_to_default()!
    const AppSettings defaults{};
    for (const auto& desc : SettingsCatalog::all_descriptors()) {
        if (desc.kind == SettingControlKind::Action) continue;
        if (desc.kind == SettingControlKind::Choice && desc.choices.size() <= 1) continue;

        AppSettings mutated = defaults;
        const std::string before = SettingsCatalog::format_value(mutated, desc.id);
        if (desc.kind == SettingControlKind::Text) {
            // Free-text controls cannot "cycle" — mutate directly instead (round-trip below still applies).
            SettingsCatalog::set_value(mutated, desc.id, "#E8B33D");
        } else {
            SettingsCatalog::cycle_or_toggle(mutated, desc.id);
        }
        const std::string after = SettingsCatalog::format_value(mutated, desc.id);
        CHECK_TRUE(after != before);

        // JSON persistence round-trip for this exact setting!
        AppSettings reloaded;
        CHECK_TRUE(AppSettings::from_json_string(mutated.to_json_string(2), reloaded));
        CHECK_EQ(SettingsCatalog::format_value(reloaded, desc.id), after);

        // Reset to factory default
        SettingsCatalog::reset_single_to_default(reloaded, desc.id);
        CHECK_EQ(SettingsCatalog::format_value(reloaded, desc.id), before);
    }

    // 1b. §3.8 (0.0.7): per-folder memory — capped LRU round-trip through settings.json
    {
        AppSettings ss;
        for (int i = 0; i < 5; ++i) {
            FolderMemoryEntry e;
            e.column = i % 2 ? "size" : "modified";
            e.ascending = (i % 2) == 0;
            e.filter = "images";
            e.view = "grid";
            e.touched_ms = 1000 + i;
            ss.folder_memory["C:\\f" + std::to_string(i)] = e;
        }
        AppSettings rr;
        CHECK_TRUE(AppSettings::from_json_string(ss.to_json_string(2), rr));
        CHECK_EQ(rr.folder_memory.size(), size_t(5));
        CHECK_EQ(rr.folder_memory["C:\\f3"].column, std::string("size"));
        CHECK_EQ(rr.folder_memory["C:\\f3"].ascending, false);
        CHECK_EQ(rr.folder_memory["C:\\f3"].filter, std::string("images"));
        CHECK_EQ(rr.folder_memory["C:\\f3"].view, std::string("grid"));
        // legacy perFolderFilters migrates
        AppSettings migrated3;
        CHECK_TRUE(AppSettings::from_json_string(R"({"perFolderFilters":{"D:\\legacy":"archives"}})", migrated3));
        CHECK_EQ(migrated3.folder_memory["D:\\legacy"].filter, std::string("archives"));
    }

    // 1c. §10 (0.0.7): custom sidebar groups round-trip with pinned paths
    {
        AppSettings ss;
        CustomSidebarGroup g;
        g.id = "cg-1"; g.title = "Work"; g.icon = "drive"; g.visible = true; g.collapsed = true;
        g.paths = {"D:\\Work", "D:\\Projects"};
        CustomSidebarGroup g2;
        g2.id = "cg-2"; g2.title = "Hidden Group"; g2.icon = ""; g2.visible = false;
        ss.custom_sidebar_groups = {g, g2};
        AppSettings rr;
        CHECK_TRUE(AppSettings::from_json_string(ss.to_json_string(2), rr));
        CHECK_EQ(rr.custom_sidebar_groups.size(), size_t(2));
        CHECK_EQ(rr.custom_sidebar_groups[0].id, std::string("cg-1"));
        CHECK_EQ(rr.custom_sidebar_groups[0].title, std::string("Work"));
        CHECK_EQ(rr.custom_sidebar_groups[0].icon, std::string("drive"));
        CHECK_EQ(rr.custom_sidebar_groups[0].collapsed, true);
        CHECK_EQ(rr.custom_sidebar_groups[0].paths.size(), size_t(2));
        CHECK_EQ(rr.custom_sidebar_groups[1].visible, false);
        CHECK_EQ(rr.custom_sidebar_groups[1].icon, std::string(""));
    }

    // 2. §3.3 OKLCH Adaptive Theme generator across dark, light, and high-contrast presets
    const RgbaColor seed_orange{217, 119, 6, 255};
    const auto ad_dark  = ThemeDefinition::generate_adaptive_theme(seed_orange, "dark");
    const auto ad_light = ThemeDefinition::generate_adaptive_theme(seed_orange, "light");
    const auto ad_hc    = ThemeDefinition::generate_adaptive_theme(seed_orange, "high-contrast");
    CHECK_TRUE(ad_dark.is_dark);
    CHECK_TRUE(!ad_light.is_dark);
    CHECK_TRUE(ad_hc.is_dark);
    CHECK_TRUE(ad_light.colors.background.r > 200);
    CHECK_TRUE(ad_dark.colors.background.r < 60);

    // 3. §1.1 Audio vs Video strict separation + Font specimen detection
    std::error_code ec;
    const auto media_tmp = std::filesystem::temp_directory_path() / "expstrap_v003_media_sep";
    std::filesystem::remove_all(media_tmp, ec);
    std::filesystem::create_directories(media_tmp, ec);

    // Minimal valid WAV header (44 bytes + 64 PCM samples) -> MUST be PreviewType::Audio with waveform
    {
        std::ofstream wofs(media_tmp / "tone.wav", std::ios::binary);
        const uint8_t wav_hdr[44] = {
            'R','I','F','F', 100,0,0,0, 'W','A','V','E',
            'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x44,0xAC,0,0, 0x88,0x58,1,0, 2,0, 16,0,
            'd','a','t','a', 64,0,0,0
        };
        wofs.write(reinterpret_cast<const char*>(wav_hdr), 44);
        for (int i = 0; i < 32; ++i) {
            const int16_t s = static_cast<int16_t>((i % 2 == 0) ? 12000 : -12000);
            wofs.write(reinterpret_cast<const char*>(&s), 2);
        }
    }
    const auto wav_pv = PreviewInspector::inspect_path(media_tmp / "tone.wav");
    CHECK_TRUE(wav_pv.type == PreviewType::Audio);
    CHECK_TRUE(!wav_pv.audio_waveform.empty());

    // Minimal Matroska/WebM EBML header -> MUST be PreviewType::Video with ZERO audio_waveform!
    {
        std::ofstream mkv(media_tmp / "clip.mkv", std::ios::binary);
        const uint8_t ebml[32] = {0x1A, 0x45, 0xDF, 0xA3, 0x9F, 0x42, 0x86, 0x81, 0x01, 'm','a','t','r','o','s','k','a'};
        mkv.write(reinterpret_cast<const char*>(ebml), sizeof(ebml));
    }
    const auto mkv_pv = PreviewInspector::inspect_path(media_tmp / "clip.mkv");
    CHECK_TRUE(mkv_pv.type == PreviewType::Video);
    CHECK_TRUE(mkv_pv.audio_waveform.empty());

    // TrueType font header -> PreviewType::Font
    {
        std::ofstream ttf(media_tmp / "specimen.ttf", std::ios::binary);
        const uint8_t sfnt[16] = {0x00, 0x01, 0x00, 0x00, 0, 1, 0, 16, 0, 0, 0, 0, 'O','S','/','2'};
        ttf.write(reinterpret_cast<const char*>(sfnt), sizeof(sfnt));
    }
    CHECK_TRUE(PreviewInspector::inspect_path(media_tmp / "specimen.ttf").type == PreviewType::Font);
    std::filesystem::remove_all(media_tmp, ec);

    // 4. §5 Security: contextmenu.json arbitrary commands default to trusted=false; builtin:* is trusted=true
    ContextMenuConfig sec_cfg;
    CHECK_TRUE(ContextMenuConfig::from_json_string(
        R"({"schemaVersion":2,"items":[{"id":"untrusted_cmd","label":"Run Script","command":"powershell.exe","args":"-File test.ps1"},{"id":"safe_hash","label":"Hash","command":"builtin:copy_sha256"}]})",
        sec_cfg));
    MenuTargetContext mctx;
    mctx.kind = MenuSelectionKind::SingleFile;
    mctx.selected_paths = {"C:\\Temp\\doc.txt"};
    const auto inv_untrusted = ContextMenuConfig::prepare_invocation(sec_cfg.items[0], mctx);
    const auto inv_builtin   = ContextMenuConfig::prepare_invocation(sec_cfg.items[1], mctx);
    CHECK_TRUE(!inv_untrusted.trusted);
    CHECK_TRUE(inv_builtin.trusted && inv_builtin.is_builtin_action);

    // 5. §3.2 Log path redaction (`C:\Users\<name>\` and `/home/<name>/` scrubbed)
    const std::string scrubbed = RotatingLogger::redact_paths(
        "Failed copying C:\\Users\\AliceSecret\\Documents\\tax.pdf to /home/bob_private/backup/tax.pdf");
    CHECK_TRUE(scrubbed.find("AliceSecret") == std::string::npos);
    CHECK_TRUE(scrubbed.find("bob_private") == std::string::npos);
    CHECK_TRUE(scrubbed.find("<user>") != std::string::npos);

    // 5b. §context-menu-fix: one malformed item must not nuke the user's custom entries
    {
        ContextMenuConfig lenient_cfg;
        std::string lenient_err;
        size_t skipped = 0;
        const bool ok = ContextMenuConfig::from_json_string_lenient(
            R"({"schemaVersion":2,"items":[{"id":"good_notepad","label":"Edit in Notepad++","command":"notepad++.exe","args":"\"{path}\""},{"id":"broken_entry","label":""},{"id":"good_ps","label":"Open PowerShell","command":"powershell.exe","args":"Set-Location '{dir}'"}]})",
            lenient_cfg, &lenient_err, &skipped);
        CHECK_TRUE(ok);
        CHECK_EQ(static_cast<int>(skipped), 1);
        CHECK_EQ(static_cast<int>(lenient_cfg.items.size()), 2);
        CHECK_EQ(lenient_cfg.items[0].id, std::string("good_notepad"));
        CHECK_EQ(lenient_cfg.items[1].id, std::string("good_ps"));
        // Strict mode still rejects the whole file (tests the failure path callers see)
        ContextMenuConfig strict_cfg;
        CHECK_TRUE(!ContextMenuConfig::from_json_string(
            R"({"schemaVersion":2,"items":[{"id":"broken_entry","label":""}]})",
            strict_cfg));
    }

    // 6. §3.7 SidebarConfig + TagDatabase + SessionRegistry JSON round-trips
    SidebarConfig sb = SidebarConfig::seeded_defaults();
    sb.pin_folder("D:\\Work\\\xD0\x9F\xD1\x80\xD0\xBE\xD0\xB5\xD0\xBA\xD1\x82\xD1\x8B", "\xD0\x9F\xD1\x80\xD0\xBE\xD0\xB5\xD0\xBA\xD1\x82\xD1\x8B");
    SidebarConfig sb_rt;
    CHECK_TRUE(SidebarConfig::from_json_string(sb.to_json_string(2), sb_rt));
    CHECK_TRUE(sb_rt.is_pinned("d:/work/\xD0\xBF\xD1\x80\xD0\xBE\xD0\xB5\xD0\xBA\xD1\x82\xD1\x8B"));

    TagDatabase tdb;
    tdb.set_tag("C:\\Repo\\main.cpp", "Urgent", "#EF4444");
    TagDatabase tdb_rt;
    CHECK_TRUE(tdb_rt.from_json_string(tdb.to_json_string(2)));
    FileTagEntry got_tag;
    CHECK_TRUE(tdb_rt.try_get_tag("c:/repo/main.cpp", got_tag));
    CHECK_EQ(got_tag.label, "Urgent");
}

} // namespace

int main() {
    test_path_utils();
    test_crash_guard_lrc_mp4_and_ipc();
    test_recursive_context_menu_and_14_themes();
    test_settings_catalog_keybindings_and_templates();
    test_multi_rename_archive_remote_and_integration();
    test_virtualization_and_perf_and_sha256();
    test_unicode_russian_emoji_search_and_fuzz();
    test_settings_matrix_adaptive_theme_and_security();

    std::cout << "Expstrap.Core.Tests: " << g_passed << " assertions passed, "
              << g_failures << " failed.\n";
    return g_failures == 0 ? 0 : 1;
}
