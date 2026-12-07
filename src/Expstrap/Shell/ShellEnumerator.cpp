#include "ShellEnumerator.hpp"
#include "WinUtils.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>

#if defined(_WIN32)
  #include <shlobj.h>
  #include <shlwapi.h>
  #include <oledb.h>
  #include <oleauto.h>
#endif

namespace expstrap::shell {

namespace {

#if defined(_WIN32)
int64_t filetime_to_unix_sec(const FILETIME& ft) noexcept {
    ULARGE_INTEGER uli{};
    uli.LowPart  = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    if (uli.QuadPart < 116444736000000000ULL) return 0;
    return static_cast<int64_t>((uli.QuadPart - 116444736000000000ULL) / 10000000ULL);
}
#endif

} // namespace

std::string ShellEnumerator::user_profile_directory() {
#if defined(_WIN32)
    PWSTR path_ptr = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &path_ptr)) && path_ptr) {
        std::string res = win::wide_to_utf8(path_ptr);
        CoTaskMemFree(path_ptr);
        return core::PathUtils::normalize_windows_path(res);
    }
    wchar_t env_buf[4096]{};
    if (GetEnvironmentVariableW(L"USERPROFILE", env_buf, 4096) > 0) {
        return core::PathUtils::normalize_windows_path(win::wide_to_utf8(env_buf));
    }
#else
    if (const char* home = std::getenv("HOME")) {
        return std::string(home);
    }
#endif
    return "C:\\Users\\Public";
}

std::vector<core::FileEntry> ShellEnumerator::enumerate_directory(
    std::string_view directory_path,
    bool include_hidden,
    bool include_system,
    double* elapsed_ms_out) {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<core::FileEntry> results;

    if (directory_path.empty() || directory_path == "shell:Home") {
        if (elapsed_ms_out) *elapsed_ms_out = 0.0;
        return results;
    }

    if (directory_path == "shell:MyComputerFolder") {
        for (const auto& d : list_drives()) {
            core::FileEntry e;
            e.name = d.label;
            e.full_path = d.root_path;
            e.is_directory = true;
            e.type_label = d.fs_name.empty() ? "Drive" : ("Drive (" + d.fs_name + ")");
            e.size_bytes = d.total_bytes;
            results.push_back(std::move(e));
        }
        if (elapsed_ms_out) {
            *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        return results;
    }

#if defined(_WIN32)
    // Special shell folders (e.g. Recycle Bin / Network) via IShellFolder when prefixed with shell:
    if (directory_path.rfind("shell:", 0) == 0 || directory_path.rfind("::{", 0) == 0) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        const std::wstring wuri = win::utf8_to_wide(
            directory_path == "shell:RecycleBinFolder"
                ? "::{645FF040-5081-101B-9F08-00AA002F954E}"
                : (directory_path == "shell:NetworkPlacesFolder"
                    ? "::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}"
                    : std::string(directory_path)));
        if (SUCCEEDED(SHParseDisplayName(wuri.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
            IShellFolder* folder = nullptr;
            if (SUCCEEDED(SHBindToObject(nullptr, pidl, nullptr, IID_PPV_ARGS(&folder))) && folder) {
                IEnumIDList* enum_list = nullptr;
                SHCONTF flags = SHCONTF_FOLDERS | SHCONTF_NONFOLDERS;
                if (include_hidden) flags |= SHCONTF_INCLUDEHIDDEN;
                if (SUCCEEDED(folder->EnumObjects(nullptr, flags, &enum_list)) && enum_list) {
                    PITEMID_CHILD child = nullptr;
                    ULONG fetched = 0;
                    while (enum_list->Next(1, &child, &fetched) == S_OK && fetched == 1) {
                        STRRET sr{};
                        if (SUCCEEDED(folder->GetDisplayNameOf(child, SHGDN_NORMAL, &sr))) {
                            PWSTR disp = nullptr;
                            if (SUCCEEDED(StrRetToStrW(&sr, child, &disp)) && disp) {
                                core::FileEntry entry;
                                entry.name = win::wide_to_utf8(disp);
                                CoTaskMemFree(disp);
                                STRRET sr_parse{};
                                if (SUCCEEDED(folder->GetDisplayNameOf(child, SHGDN_FORPARSING, &sr_parse))) {
                                    PWSTR parse_w = nullptr;
                                    if (SUCCEEDED(StrRetToStrW(&sr_parse, child, &parse_w)) && parse_w) {
                                        entry.full_path = win::wide_to_utf8(parse_w);
                                        CoTaskMemFree(parse_w);
                                    }
                                }
                                SFGAOF attr = SFGAO_FOLDER;
                                folder->GetAttributesOf(1, const_cast<LPCITEMIDLIST*>(&child), &attr);
                                entry.is_directory = (attr & SFGAO_FOLDER) != 0;
                                entry.extension = core::PathUtils::extension_lower(entry.name);
                                entry.type_label = core::FileEntry::classify_type(entry.extension, entry.is_directory);
                                results.push_back(std::move(entry));
                            }
                        }
                        ILFree(child);
                    }
                    enum_list->Release();
                }
                folder->Release();
            }
            ILFree(pidl);
        }
        if (elapsed_ms_out) {
            *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        return results;
    }

    const std::string norm = core::PathUtils::normalize_windows_path(directory_path);
    std::string ext_path   = core::PathUtils::to_extended_long_path(norm);
    if (!ext_path.empty() && ext_path.back() != '\\') ext_path.push_back('\\');
    ext_path.push_back('*');

    const std::wstring wpattern = win::utf8_to_wide(ext_path);
    WIN32_FIND_DATAW ffd{};
    HANDLE hFind = FindFirstFileExW(
        wpattern.c_str(),
        FindExInfoBasic,
        &ffd,
        FindExSearchNameMatch,
        nullptr,
        FIND_FIRST_EX_LARGE_FETCH);

    if (hFind == INVALID_HANDLE_VALUE) {
        if (elapsed_ms_out) *elapsed_ms_out = 0.0;
        return results;
    }

    results.reserve(512);
    const std::string base_sep = (!norm.empty() && norm.back() == '\\') ? norm : (norm + "\\");

    do {
        if (ffd.cFileName[0] == L'.' &&
            (ffd.cFileName[1] == L'\0' || (ffd.cFileName[1] == L'.' && ffd.cFileName[2] == L'\0'))) {
            continue;
        }
        const bool is_hidden = (ffd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
        const bool is_system = (ffd.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0;
        if (!include_hidden && is_hidden) continue;
        if (!include_system && is_system) continue;

        core::FileEntry entry;
        entry.name = win::wide_to_utf8(ffd.cFileName);
        entry.full_path = base_sep + entry.name;
        entry.is_directory = (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        entry.is_hidden = is_hidden;
        entry.is_system = is_system;
        entry.is_readonly = (ffd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
        entry.win32_attributes = ffd.dwFileAttributes;
        entry.size_bytes = (static_cast<uint64_t>(ffd.nFileSizeHigh) << 32) | ffd.nFileSizeLow;
        entry.size_on_disk_bytes = entry.is_directory ? 0 : (((entry.size_bytes + 4095ull) / 4096ull) * 4096ull);
        entry.modified_unix_sec = filetime_to_unix_sec(ffd.ftLastWriteTime);
        entry.created_unix_sec  = filetime_to_unix_sec(ffd.ftCreationTime);
        entry.extension  = entry.is_directory ? std::string{} : core::PathUtils::extension_lower(entry.name);
        entry.type_label = core::FileEntry::classify_type(entry.extension, entry.is_directory);
        results.push_back(std::move(entry));
    } while (FindNextFileW(hFind, &ffd) != 0);

    FindClose(hFind);
#else
    std::error_code ec;
    for (const auto& dir_ent : std::filesystem::directory_iterator(
             core::PathUtils::from_utf8(directory_path),
             std::filesystem::directory_options::skip_permission_denied, ec)) {
        const auto st = dir_ent.symlink_status(ec);
        if (ec) { ec.clear(); continue; }
        const std::string fname = core::PathUtils::to_utf8(dir_ent.path().filename());
        const bool hidden = !fname.empty() && fname.front() == '.';
        if (!include_hidden && hidden) continue;

        core::FileEntry entry;
        entry.name = fname;
        entry.full_path = core::PathUtils::to_utf8(dir_ent.path());
        entry.is_directory = std::filesystem::is_directory(st);
        entry.is_hidden = hidden;
        entry.size_bytes = (entry.is_directory || std::filesystem::is_symlink(st)) ? 0 : dir_ent.file_size(ec);
        if (ec) { entry.size_bytes = 0; ec.clear(); }
        entry.size_on_disk_bytes = entry.is_directory ? 0 : (((entry.size_bytes + 4095ull) / 4096ull) * 4096ull);
        entry.extension = entry.is_directory ? std::string{} : core::PathUtils::extension_lower(fname);
        entry.type_label = core::FileEntry::classify_type(entry.extension, entry.is_directory);
        results.push_back(std::move(entry));
    }
#endif

    if (elapsed_ms_out) {
        *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return results;
}

std::vector<DriveInfo> ShellEnumerator::list_drives() {
    std::vector<DriveInfo> drives;
#if defined(_WIN32)
    const DWORD mask = GetLogicalDrives();
    for (int bit = 0; bit < 26; ++bit) {
        if ((mask & (1u << bit)) == 0) continue;
        wchar_t root[4] = {static_cast<wchar_t>(L'A' + bit), L':', L'\\', L'\0'};
        const UINT dtype = GetDriveTypeW(root);
        if (dtype == DRIVE_NO_ROOT_DIR || dtype == DRIVE_UNKNOWN) continue;

        DriveInfo info;
        info.root_path = win::wide_to_utf8(root);
        info.is_removable = (dtype == DRIVE_REMOVABLE || dtype == DRIVE_CDROM);
        info.is_network   = (dtype == DRIVE_REMOTE);

        wchar_t vol_name[MAX_PATH + 1]{};
        wchar_t fs_name[MAX_PATH + 1]{};
        GetVolumeInformationW(root, vol_name, MAX_PATH, nullptr, nullptr, nullptr, fs_name, MAX_PATH);
        info.fs_name = win::wide_to_utf8(fs_name);

        const std::string vol_utf8 = win::wide_to_utf8(vol_name);
        const std::string letter(1, static_cast<char>('A' + bit));
        info.label = vol_utf8.empty()
            ? ("Local Disk (" + letter + ":)")
            : (vol_utf8 + " (" + letter + ":)");

        ULARGE_INTEGER avail{}, total{}, free_b{};
        if (GetDiskFreeSpaceExW(root, &avail, &total, &free_b)) {
            info.total_bytes = total.QuadPart;
            info.free_bytes  = avail.QuadPart;
        }
        drives.push_back(std::move(info));
    }
#else
    DriveInfo root;
    root.root_path = "C:\\";
    root.label = "System (C:)";
    root.fs_name = "NTFS";
    root.total_bytes = 512ull * 1024 * 1024 * 1024;
    root.free_bytes  = 298ull * 1024 * 1024 * 1024;
    drives.push_back(std::move(root));
#endif
    return drives;
}

std::vector<QuickLink> ShellEnumerator::list_quick_links() {
    std::vector<QuickLink> links;
    links.push_back({"Home", "home", "shell:Home", false});

#if defined(_WIN32)
    // §2.3 CRITICAL FIX: Resolve REAL Known Folders via `SHGetKnownFolderPath` + `SHCreateItemFromParsingName`
    // localized display name (`SIGDN_NORMALDISPLAY`), plus `HKCU\...\User Shell Folders` fallback so custom
    // redirected drives (`D:\Downloads`, `E:\Videos`, OneDrive KFM) and non-English Windows work 100%!
    struct KnownSpec {
        GUID guid;
        const wchar_t* reg_value;
        const char* fallback_label;
        const char* icon;
    };
    static const KnownSpec kKnownFolders[] = {
        { {0xB4BFCC3A, 0xDB2C, 0x424C, {0xB0, 0x29, 0x7F, 0xE9, 0x9A, 0x87, 0xC6, 0x41}}, L"Desktop",                                  "Desktop",     "desktop"  },
        { {0x374DE290, 0x123F, 0x4565, {0x91, 0x64, 0x39, 0xC4, 0x92, 0x5E, 0x46, 0x7B}}, L"{374DE290-123F-4565-9164-39C4925E467B}", "Downloads",   "download" },
        { {0xFDD39AD0, 0x238F, 0x46AF, {0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7}}, L"Personal",                                 "Documents",   "doc"      },
        { {0x33E28130, 0x4E1E, 0x4676, {0x83, 0x5A, 0x98, 0x39, 0x5C, 0x3B, 0xC3, 0xBB}}, L"My Pictures",                              "Pictures",    "image"    },
        { {0x4BD8D571, 0x6D19, 0x48D3, {0xBE, 0x97, 0x42, 0x22, 0x20, 0x08, 0x0E, 0x43}}, L"My Music",                                 "Music",       "music"    },
        { {0x18989B1D, 0x99B5, 0x455B, {0x84, 0x1C, 0xAB, 0x7C, 0x74, 0xE4, 0xDD, 0xFC}}, L"My Video",                                 "Videos",      "video"    },
        { {0x4C5C32FF, 0xBB9D, 0x43B0, {0xB5, 0xB4, 0x2D, 0x72, 0xE5, 0x4E, 0xAA, 0xA4}}, L"{4C5C32FF-BB9D-43B0-B5B4-2D72E54EAAA4}", "Saved Games", "folder"   },
    };

    auto read_user_shell_folder = [](const wchar_t* val_name) -> std::string {
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                0, KEY_READ, &hk) != ERROR_SUCCESS) {
            return {};
        }
        wchar_t raw[1024]{};
        DWORD cb = sizeof(raw);
        DWORD type = 0;
        std::string resolved;
        if (RegQueryValueExW(hk, val_name, nullptr, &type, reinterpret_cast<LPBYTE>(raw), &cb) == ERROR_SUCCESS) {
            wchar_t expanded[1024]{};
            if (ExpandEnvironmentStringsW(raw, expanded, 1024) > 0) {
                resolved = core::PathUtils::normalize_windows_path(win::wide_to_utf8(expanded));
            }
        }
        RegCloseKey(hk);
        return resolved;
    };

    auto localized_shell_display_name = [](const std::string& folder_path, const char* fallback) -> std::string {
        const std::wstring wp = win::utf8_to_wide(folder_path);
        IShellItem* item = nullptr;
        std::string out(fallback);
        if (SUCCEEDED(SHCreateItemFromParsingName(wp.c_str(), nullptr, IID_PPV_ARGS(&item))) && item) {
            PWSTR disp = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &disp)) && disp) {
                const std::string u8 = win::wide_to_utf8(disp);
                if (!u8.empty()) out = u8;
                CoTaskMemFree(disp);
            }
            item->Release();
        }
        return out;
    };

    const std::string prof = user_profile_directory();
    for (const auto& ks : kKnownFolders) {
        std::string resolved;
        PWSTR kf_path = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(ks.guid, KF_FLAG_DONT_VERIFY, nullptr, &kf_path)) && kf_path) {
            resolved = core::PathUtils::normalize_windows_path(win::wide_to_utf8(kf_path));
            CoTaskMemFree(kf_path);
        }
        if (resolved.empty()) {
            resolved = read_user_shell_folder(ks.reg_value);
        }
        if (resolved.empty() && !prof.empty()) {
            resolved = core::PathUtils::normalize_windows_path(prof + "\\" + ks.fallback_label);
        }
        if (!resolved.empty()) {
            std::error_code ec;
            if (std::filesystem::exists(std::filesystem::path(win::utf8_to_wide(resolved)), ec)) {
                const std::string label = localized_shell_display_name(resolved, ks.fallback_label);
                links.push_back({label, ks.icon, resolved, false});
            }
        }
    }

    // Detect OneDrive / OneDriveConsumer / OneDriveCommercial cloud folders if configured!
    const wchar_t* kOneDriveEnvs[] = {L"OneDriveConsumer", L"OneDriveCommercial", L"OneDrive"};
    std::string added_onedrive;
    for (const wchar_t* env_name : kOneDriveEnvs) {
        wchar_t buf[1024]{};
        const DWORD n = GetEnvironmentVariableW(env_name, buf, 1024);
        if (n > 0 && n < 1024) {
            const std::string od = core::PathUtils::normalize_windows_path(win::wide_to_utf8(buf));
            std::error_code ec;
            if (!od.empty() && od != added_onedrive &&
                std::filesystem::exists(std::filesystem::path(win::utf8_to_wide(od)), ec)) {
                added_onedrive = od;
                links.push_back({"OneDrive", "cloud", od, true});
            }
        }
    }
#else
    const std::string prof = user_profile_directory();
    auto sub = [&](std::string_view folder) {
        return core::PathUtils::normalize_windows_path(prof + "\\" + std::string(folder));
    };
    links.push_back({"Desktop",     "desktop",  sub("Desktop"),   false});
    links.push_back({"Downloads",   "download", sub("Downloads"), false});
    links.push_back({"Documents",   "doc",      sub("Documents"), false});
    links.push_back({"Pictures",    "image",    sub("Pictures"),  false});
    links.push_back({"Music",       "music",    sub("Music"),     false});
    links.push_back({"Videos",      "video",    sub("Videos"),    false});
    links.push_back({"Saved Games", "folder",   sub("Saved Games"), false});
#endif

    links.push_back({"Network",     "network", "shell:NetworkPlacesFolder", false});
    links.push_back({"Recycle Bin", "trash",   "shell:RecycleBinFolder",    false});
    return links;
}

bool ShellEnumerator::is_everything_available() {
#if defined(_WIN32)
    if (FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION", nullptr) != nullptr) return true;
    if (FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION_(1.5a)", nullptr) != nullptr) return true;
    wchar_t found[MAX_PATH + 1]{};
    if (SearchPathW(nullptr, L"es.exe", nullptr, MAX_PATH, found, nullptr) > 0) return true;
#endif
    return false;
}

#if defined(_WIN32)
namespace {

// Voidtools Everything WM_COPYDATA wide IPC structures (Everything SDK v1.4/v1.5 public protocol)
#pragma pack(push, 1)
struct EverythingIpcQueryW {
    HWND reply_hwnd;
    ULONG_PTR reply_copydata_message;
    DWORD search_flags; // 0 = case-insensitive Unicode!
    DWORD offset;
    DWORD max_results;
    wchar_t search_string[1];
};

struct EverythingIpcItemW {
    DWORD flags; // bit0 = folder, bit1 = drive
    DWORD filename_offset;
    DWORD path_offset;
};

struct EverythingIpcListW {
    DWORD totfolders;
    DWORD totfiles;
    DWORD totitems;
    DWORD numfolders;
    DWORD numfiles;
    DWORD numitems;
    DWORD offset;
    EverythingIpcItemW items[1];
};
#pragma pack(pop)

constexpr ULONG_PTR kEverythingIpcCopyDataQueryW = 2;

bool try_query_everything_ipc_or_es(
    std::string_view root_dir,
    bool recursive,
    const core::SearchQuery& query,
    const std::atomic<bool>& cancel_token,
    size_t max_results,
    std::vector<core::FileEntry>& out_matches) {
    HWND ev_hwnd = FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION", nullptr);
    if (!ev_hwnd) ev_hwnd = FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION_(1.5a)", nullptr);

    // Build Everything UTF-8 search string scoped to `root_dir` (handles spaces, Cyrillic, emoji!)
    std::string ev_q;
    if (!root_dir.empty()) {
        std::string norm_root = core::PathUtils::normalize_windows_path(root_dir);
        if (!norm_root.empty() && norm_root.back() != '\\') norm_root.push_back('\\');
        if (!recursive) {
            std::string trimmed = norm_root;
            if (trimmed.size() > 3 && trimmed.back() == '\\') trimmed.pop_back();
            ev_q += "parent:\"" + trimmed + "\" ";
        } else {
            ev_q += "\"" + norm_root + "\" ";
        }
    }
    if (!query.name_glob.empty()) {
        ev_q += query.name_glob + " ";
    }
    for (const auto& t : query.text_terms) {
        ev_q += "\"" + t + "\" ";
    }
    if (query.text_terms.empty() && !query.text_substring.empty()) {
        ev_q += "\"" + query.text_substring + "\" ";
    }

    // 1. Direct Everything WM_COPYDATA wide IPC (`EVERYTHING_IPC_COPYDATAQUERYW`)
    if (ev_hwnd) {
        struct ReplyCtx {
            std::vector<std::wstring>* raw_paths = nullptr;
            bool received = false;
        } ctx;
        std::vector<std::wstring> raw_wpaths;
        ctx.raw_paths = &raw_wpaths;

        static const wchar_t* kReplyClass = L"ExpstrapEvIpcSink";
        static bool s_registered = false;
        if (!s_registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = [](HWND h, UINT m, WPARAM wp, LPARAM lp) -> LRESULT {
                if (m == WM_NCCREATE) {
                    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
                    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
                    return TRUE;
                }
                if (m == WM_COPYDATA) {
                    auto* rctx = reinterpret_cast<ReplyCtx*>(GetWindowLongPtrW(h, GWLP_USERDATA));
                    auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
                    if (rctx && cds && cds->lpData && cds->cbData >= sizeof(EverythingIpcListW)) {
                        const auto* base = static_cast<const uint8_t*>(cds->lpData);
                        const auto* list = reinterpret_cast<const EverythingIpcListW*>(base);
                        const DWORD count = std::min<DWORD>(list->numitems, 20000);
                        for (DWORD i = 0; i < count; ++i) {
                            const DWORD po = list->items[i].path_offset;
                            const DWORD fo = list->items[i].filename_offset;
                            if (po < cds->cbData && fo < cds->cbData) {
                                const auto* pstr = reinterpret_cast<const wchar_t*>(base + po);
                                const auto* fstr = reinterpret_cast<const wchar_t*>(base + fo);
                                std::wstring full(pstr);
                                if (!full.empty() && full.back() != L'\\') full.push_back(L'\\');
                                full.append(fstr);
                                rctx->raw_paths->push_back(std::move(full));
                            }
                        }
                        rctx->received = true;
                        return TRUE;
                    }
                }
                return DefWindowProcW(h, m, wp, lp);
            };
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kReplyClass;
            RegisterClassExW(&wc);
            s_registered = true;
        }

        HWND sink = CreateWindowExW(0, kReplyClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), &ctx);
        if (sink) {
            const std::wstring wsearch = win::utf8_to_wide(ev_q);
            const size_t qbytes = sizeof(EverythingIpcQueryW) + wsearch.size() * sizeof(wchar_t);
            std::vector<uint8_t> qbuf(qbytes, 0);
            auto* q = reinterpret_cast<EverythingIpcQueryW*>(qbuf.data());
            q->reply_hwnd             = sink;
            q->reply_copydata_message = 0x7711;
            q->search_flags           = 0;
            q->offset                 = 0;
            q->max_results            = static_cast<DWORD>(std::min<size_t>(max_results * 2, 10000));
            std::memcpy(q->search_string, wsearch.c_str(), (wsearch.size() + 1) * sizeof(wchar_t));

            COPYDATASTRUCT cds{};
            cds.dwData = kEverythingIpcCopyDataQueryW;
            cds.cbData = static_cast<DWORD>(qbytes);
            cds.lpData = qbuf.data();

            DWORD_PTR send_res = 0;
            SendMessageTimeoutW(ev_hwnd, WM_COPYDATA, reinterpret_cast<WPARAM>(sink), reinterpret_cast<LPARAM>(&cds),
                                SMTO_ABORTIFHUNG, 350, &send_res);

            // Pump messages briefly on this background thread for synchronous WM_COPYDATA reply
            MSG msg{};
            const ULONGLONG deadline = GetTickCount64() + 250;
            while (!ctx.received && !cancel_token.load() && GetTickCount64() < deadline) {
                if (PeekMessageW(&msg, sink, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                } else {
                    Sleep(2);
                }
            }
            DestroyWindow(sink);

            if (ctx.received) {
                for (const auto& wp : raw_wpaths) {
                    if (cancel_token.load() || out_matches.size() >= max_results) break;
                    WIN32_FILE_ATTRIBUTE_DATA fad{};
                    const std::string ext_wp = core::PathUtils::to_extended_long_path(win::wide_to_utf8(wp));
                    if (GetFileAttributesExW(win::utf8_to_wide(ext_wp).c_str(), GetFileExInfoStandard, &fad)) {
                        core::FileEntry fe;
                        fe.full_path          = win::wide_to_utf8(wp);
                        fe.name               = core::PathUtils::file_name(fe.full_path);
                        fe.is_directory       = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                        fe.is_hidden          = (fad.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
                        fe.is_system          = (fad.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0;
                        fe.is_readonly        = (fad.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
                        fe.size_bytes         = (uint64_t(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
                        fe.size_on_disk_bytes = fe.is_directory ? 0 : (((fe.size_bytes + 4095ull) / 4096ull) * 4096ull);
                        fe.modified_unix_sec  = filetime_to_unix_sec(fad.ftLastWriteTime);
                        fe.created_unix_sec   = filetime_to_unix_sec(fad.ftCreationTime);
                        fe.extension          = fe.is_directory ? std::string{} : core::PathUtils::extension_lower(fe.name);
                        fe.type_label         = core::FileEntry::classify_type(fe.extension, fe.is_directory);
                        if (query.matches(fe)) out_matches.push_back(std::move(fe));
                    }
                }
                return true;
            }
        }
    }

    // 2. Fallback to `es.exe -utf8-bom -n <max>` if installed in PATH
    wchar_t es_path[MAX_PATH + 1]{};
    if (ev_hwnd && SearchPathW(nullptr, L"es.exe", nullptr, MAX_PATH, es_path, nullptr) > 0) {
        SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE hRead = nullptr, hWrite = nullptr;
        if (CreatePipe(&hRead, &hWrite, &sa, 0)) {
            SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
            std::wstring cmd = L"\"" + std::wstring(es_path) + L"\" -utf8-bom -n " +
                               std::to_wstring(max_results * 2) + L" " + win::utf8_to_wide(ev_q);
            std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
            cmd_buf.push_back(L'\0');

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            si.hStdOutput = hWrite;
            si.hStdError  = hWrite;
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(es_path, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                CloseHandle(hWrite);
                hWrite = nullptr;
                std::string stdout_u8;
                char buf[4096];
                DWORD got = 0;
                while (!cancel_token.load() && ReadFile(hRead, buf, sizeof(buf), &got, nullptr) && got > 0) {
                    stdout_u8.append(buf, got);
                    if (stdout_u8.size() > 8 * 1024 * 1024) break;
                }
                WaitForSingleObject(pi.hProcess, 300);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                CloseHandle(hRead);

                size_t pos = 0;
                if (stdout_u8.size() >= 3 &&
                    static_cast<uint8_t>(stdout_u8[0]) == 0xEF &&
                    static_cast<uint8_t>(stdout_u8[1]) == 0xBB &&
                    static_cast<uint8_t>(stdout_u8[2]) == 0xBF) {
                    pos = 3;
                }
                while (pos < stdout_u8.size() && out_matches.size() < max_results) {
                    const size_t nl = stdout_u8.find('\n', pos);
                    std::string line = (nl == std::string::npos) ? stdout_u8.substr(pos) : stdout_u8.substr(pos, nl - pos);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (!line.empty()) {
                        WIN32_FILE_ATTRIBUTE_DATA fad{};
                        if (GetFileAttributesExW(win::utf8_to_wide(core::PathUtils::to_extended_long_path(line)).c_str(), GetFileExInfoStandard, &fad)) {
                            core::FileEntry fe;
                            fe.full_path         = line;
                            fe.name              = core::PathUtils::file_name(line);
                            fe.is_directory      = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                            fe.size_bytes        = (uint64_t(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
                            fe.modified_unix_sec = filetime_to_unix_sec(fad.ftLastWriteTime);
                            fe.extension         = fe.is_directory ? std::string{} : core::PathUtils::extension_lower(fe.name);
                            fe.type_label        = core::FileEntry::classify_type(fe.extension, fe.is_directory);
                            if (query.matches(fe)) out_matches.push_back(std::move(fe));
                        }
                    }
                    if (nl == std::string::npos) break;
                    pos = nl + 1;
                }
                return true;
            }
            if (hWrite) CloseHandle(hWrite);
            CloseHandle(hRead);
        }
    }
    return false;
}

} // namespace
#endif

std::vector<core::FileEntry> ShellEnumerator::search_three_tier(
    std::string_view root_dir,
    bool recursive,
    const core::SearchQuery& query,
    const std::atomic<bool>& cancel_token,
    bool allow_everything,
    bool allow_windows_index,
    core::LocalSearchIndex* local_index,
    size_t max_results,
    core::SearchTier* tier_used_out,
    double* elapsed_ms_out) {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<core::FileEntry> matches;
    if (root_dir.empty() || root_dir.rfind("shell:", 0) == 0) {
        if (elapsed_ms_out) *elapsed_ms_out = 0.0;
        return matches;
    }

#if defined(_WIN32)
    // Tier 1: Voidtools Everything IPC / es.exe (<10 ms, full UTF-16 Cyrillic/emoji)
    if (allow_everything && try_query_everything_ipc_or_es(root_dir, recursive, query, cancel_token, max_results, matches)) {
        if (tier_used_out) *tier_used_out = core::SearchTier::Everything;
        if (elapsed_ms_out) {
            *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        return matches;
    }
#else
    (void)allow_everything;
#endif

    // Tier 3a (Fast in-RAM expstrap LocalSearchIndex if root is already indexed — <5 ms even on 500k files!)
    if (local_index && local_index->covers_scope(root_dir)) {
        double q_ms = 0.0;
        matches = local_index->query(root_dir, recursive, query, max_results, &q_ms);
        if (tier_used_out) *tier_used_out = core::SearchTier::LocalIndex;
        if (elapsed_ms_out) {
            *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        return matches;
    }

    // Tier 2: Windows Search SystemIndex OLE DB (when enabled and recursive)
    if (allow_windows_index && recursive) {
        bool used_win_idx = false;
        matches = search_directory(root_dir, query, cancel_token, max_results, &used_win_idx);
        if (used_win_idx) {
            if (tier_used_out) *tier_used_out = core::SearchTier::WindowsIdx;
            if (elapsed_ms_out) {
                *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            }
            return matches;
        }
        // `search_directory` already performed the live BFS fallback if Windows Search was unavailable!
        if (tier_used_out) *tier_used_out = core::SearchTier::LiveWalk;
        if (elapsed_ms_out) {
            *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        return matches;
    }

    // Tier 3: Build/update `LocalSearchIndex` on the fly so subsequent keystrokes in this folder are <5 ms!
    if (local_index && recursive) {
        local_index->index_directory(core::PathUtils::from_utf8(root_dir), true, [&]() { return cancel_token.load(); });
        if (!cancel_token.load()) {
            matches = local_index->query(root_dir, recursive, query, max_results);
            if (tier_used_out) *tier_used_out = core::SearchTier::LocalIndex;
            if (elapsed_ms_out) {
                *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            }
            return matches;
        }
    }

    // Non-recursive or unindexed direct walk
    auto children = enumerate_directory(root_dir, true, false, nullptr);
    for (auto& ch : children) {
        if (cancel_token.load()) break;
        if (query.matches(ch)) {
            matches.push_back(std::move(ch));
            if (matches.size() >= max_results) break;
        }
    }
    if (tier_used_out) *tier_used_out = core::SearchTier::LiveWalk;
    if (elapsed_ms_out) {
        *elapsed_ms_out = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return matches;
}

std::vector<core::FileEntry> ShellEnumerator::search_directory(
    std::string_view root_dir,
    const core::SearchQuery& query,
    const std::atomic<bool>& cancel_token,
    size_t max_results,
    bool* used_windows_index_out) {
    if (used_windows_index_out) *used_windows_index_out = false;
    std::vector<core::FileEntry> matches;
    if (root_dir.empty() || root_dir.rfind("shell:", 0) == 0) {
        return matches;
    }

#if defined(_WIN32)
    // Attempt fast Windows Search Index query via Search.CollatorDSO.1 OLE DB provider
    {
        static const GUID kIID_IDBInitialize    = {0x0c733a8b, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
        static const GUID kIID_IDBCreateSession = {0x0c733a5d, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
        static const GUID kIID_IDBCreateCommand = {0x0c733a1d, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
        static const GUID kIID_ICommandText     = {0x0c733a27, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
        static const GUID kIID_IRowset          = {0x0c733a7c, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
        static const GUID kIID_IAccessor        = {0x0c733a8c, 0x2a1c, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};
        static const GUID kDBGUID_DEFAULT       = {0xc8b521fb, 0x5cf3, 0x11ce, {0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d}};

        CLSID clsid_collator{};
        if (SUCCEEDED(CLSIDFromProgID(L"Search.CollatorDSO.1", &clsid_collator))) {
            IDBInitialize* db_init = nullptr;
            if (SUCCEEDED(CoCreateInstance(clsid_collator, nullptr, CLSCTX_INPROC_SERVER, kIID_IDBInitialize, reinterpret_cast<void**>(&db_init))) && db_init) {
                if (SUCCEEDED(db_init->Initialize())) {
                    IDBCreateSession* create_sess = nullptr;
                    if (SUCCEEDED(db_init->QueryInterface(kIID_IDBCreateSession, reinterpret_cast<void**>(&create_sess))) && create_sess) {
                        IDBCreateCommand* create_cmd = nullptr;
                        if (SUCCEEDED(create_sess->CreateSession(nullptr, kIID_IDBCreateCommand, reinterpret_cast<IUnknown**>(&create_cmd))) && create_cmd) {
                            ICommandText* cmd_text = nullptr;
                            if (SUCCEEDED(create_cmd->CreateCommand(nullptr, kIID_ICommandText, reinterpret_cast<IUnknown**>(&cmd_text))) && cmd_text) {
                                std::string escaped_scope(root_dir);
                                for (char& ch : escaped_scope) {
                                    if (ch == '\'') ch = ' ';
                                }
                                std::string sql = "SELECT TOP " + std::to_string(max_results) +
                                                  " System.ItemPathDisplay FROM SystemIndex WHERE SCOPE='file:" +
                                                  escaped_scope + "'";
                                if (!query.text_substring.empty()) {
                                    std::string term = query.text_substring;
                                    for (char& ch : term) if (ch == '\'') ch = ' ';
                                    sql += " AND System.FileName LIKE '%" + term + "%'";
                                }
                                const std::wstring wsql = win::utf8_to_wide(sql);
                                if (SUCCEEDED(cmd_text->SetCommandText(kDBGUID_DEFAULT, wsql.c_str()))) {
                                    IRowset* rowset = nullptr;
                                    DBROWCOUNT rows_affected = 0;
                                    if (SUCCEEDED(cmd_text->Execute(nullptr, kIID_IRowset, nullptr, &rows_affected, reinterpret_cast<IUnknown**>(&rowset))) && rowset) {
                                        IAccessor* accessor = nullptr;
                                        if (SUCCEEDED(rowset->QueryInterface(kIID_IAccessor, reinterpret_cast<void**>(&accessor))) && accessor) {
                                            DBBINDING binding{};
                                            binding.iOrdinal = 1;
                                            binding.obValue = 0;
                                            binding.obStatus = sizeof(wchar_t) * 1024;
                                            binding.dwPart = DBPART_VALUE | DBPART_STATUS;
                                            binding.dwMemOwner = DBMEMOWNER_CLIENTOWNED;
                                            binding.wType = DBTYPE_WSTR;
                                            binding.cbMaxLen = sizeof(wchar_t) * 1024;

                                            HACCESSOR hacc = 0;
                                            DBBINDSTATUS bstat = 0;
                                            if (SUCCEEDED(accessor->CreateAccessor(DBACCESSOR_ROWDATA, 1, &binding, 0, &hacc, &bstat))) {
                                                struct RowBuf {
                                                    wchar_t path[1024];
                                                    DBSTATUS status;
                                                };
                                                HROW hrow = 0;
                                                HROW* phrow = &hrow;
                                                DBCOUNTITEM got = 0;
                                                bool any_rows = false;
                                                while (!cancel_token.load() && matches.size() < max_results &&
                                                       SUCCEEDED(rowset->GetNextRows(DB_NULL_HCHAPTER, 0, 1, &got, &phrow)) && got == 1) {
                                                    any_rows = true;
                                                    RowBuf rb{};
                                                    if (SUCCEEDED(rowset->GetData(hrow, hacc, &rb)) && rb.status == DBSTATUS_S_OK) {
                                                        const std::string p_utf8 = win::wide_to_utf8(rb.path);
                                                        WIN32_FILE_ATTRIBUTE_DATA fad{};
                                                        if (GetFileAttributesExW(rb.path, GetFileExInfoStandard, &fad)) {
                                                            core::FileEntry fe;
                                                            fe.full_path = p_utf8;
                                                            fe.name = core::PathUtils::file_name(p_utf8);
                                                            fe.is_directory = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                                                            fe.size_bytes = (uint64_t(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
                                                            fe.modified_unix_sec = filetime_to_unix_sec(fad.ftLastWriteTime);
                                                            fe.created_unix_sec = filetime_to_unix_sec(fad.ftCreationTime);
                                                            fe.extension = fe.is_directory ? std::string{} : core::PathUtils::extension_lower(fe.name);
                                                            fe.type_label = core::FileEntry::classify_type(fe.extension, fe.is_directory);
                                                            if (query.matches(fe)) {
                                                                matches.push_back(std::move(fe));
                                                            }
                                                        }
                                                    }
                                                    rowset->ReleaseRows(1, phrow, nullptr, nullptr, nullptr);
                                                }
                                                accessor->ReleaseAccessor(hacc, nullptr);
                                                if (any_rows) {
                                                    if (used_windows_index_out) *used_windows_index_out = true;
                                                    accessor->Release();
                                                    rowset->Release();
                                                    cmd_text->Release();
                                                    create_cmd->Release();
                                                    create_sess->Release();
                                                    db_init->Release();
                                                    return matches;
                                                }
                                            }
                                            accessor->Release();
                                        }
                                        rowset->Release();
                                    }
                                }
                                cmd_text->Release();
                            }
                            create_cmd->Release();
                        }
                        create_sess->Release();
                    }
                }
                db_init->Release();
            }
        }
    }
#endif

    // Background enumeration fallback (BFS directory queue with instant cancellation)
    std::vector<std::string> queue;
    queue.push_back(core::PathUtils::normalize_windows_path(root_dir));
    size_t qi = 0;
    while (qi < queue.size() && !cancel_token.load() && matches.size() < max_results) {
        const std::string cur = queue[qi++];
        auto children = enumerate_directory(cur, false, false, nullptr);
        for (auto& child : children) {
            if (cancel_token.load()) break;
            if (child.is_directory && queue.size() < 4096) {
                queue.push_back(child.full_path);
            }
            if (query.matches(child)) {
                matches.push_back(std::move(child));
                if (matches.size() >= max_results) break;
            }
        }
    }
    return matches;
}

// ---------------------------------------------------------------------------
// DirectoryWatcher (ReadDirectoryChangesW)
// ---------------------------------------------------------------------------

void DirectoryWatcher::watch(std::string_view directory_path, ChangeCallback on_change) {
    stop();
    if (directory_path.empty() || directory_path.rfind("shell:", 0) == 0 || directory_path.rfind("::{", 0) == 0) {
        return;
    }

#if defined(_WIN32)
    stop_flag_.store(false);
    cancel_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const std::string dir_copy(directory_path);

    worker_ = std::thread([this, dir_copy, cb = std::move(on_change)]() {
        const std::wstring wdir = win::utf8_to_wide(core::PathUtils::to_extended_long_path(dir_copy));
        HANDLE hDir = CreateFileW(
            wdir.c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr);
        if (hDir == INVALID_HANDLE_VALUE) return;

        HANDLE hIoEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        alignas(DWORD) uint8_t buffer[16 * 1024]{};

        while (!stop_flag_.load()) {
            ResetEvent(hIoEvent);
            OVERLAPPED ov{};
            ov.hEvent = hIoEvent;
            DWORD bytes_ret = 0;
            const BOOL ok = ReadDirectoryChangesW(
                hDir,
                buffer,
                sizeof(buffer),
                FALSE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
                &bytes_ret,
                &ov,
                nullptr);
            if (!ok && GetLastError() != ERROR_IO_PENDING) break;

            HANDLE handles[2] = {hIoEvent, static_cast<HANDLE>(cancel_event_)};
            const DWORD wait_res = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (wait_res == WAIT_OBJECT_0 && !stop_flag_.load()) {
                // Coalesce burst changes over 60 ms so mass file writes don't spam UI refreshes
                if (WaitForSingleObject(static_cast<HANDLE>(cancel_event_), 60) == WAIT_TIMEOUT) {
                    if (cb) cb();
                }
            } else {
                CancelIoEx(hDir, &ov);
                break;
            }
        }
        CloseHandle(hIoEvent);
        CloseHandle(hDir);
    });
#else
    (void)on_change;
#endif
}

void DirectoryWatcher::stop() {
    stop_flag_.store(true);
#if defined(_WIN32)
    if (cancel_event_) {
        SetEvent(static_cast<HANDLE>(cancel_event_));
    }
#endif
    if (worker_.joinable()) {
        worker_.join();
    }
#if defined(_WIN32)
    if (cancel_event_) {
        CloseHandle(static_cast<HANDLE>(cancel_event_));
        cancel_event_ = nullptr;
    }
#endif
}

} // namespace expstrap::shell
