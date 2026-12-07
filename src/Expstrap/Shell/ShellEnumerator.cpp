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
        entry.modified_unix_sec = filetime_to_unix_sec(ffd.ftLastWriteTime);
        entry.created_unix_sec  = filetime_to_unix_sec(ffd.ftCreationTime);
        entry.extension  = entry.is_directory ? std::string{} : core::PathUtils::extension_lower(entry.name);
        entry.type_label = core::FileEntry::classify_type(entry.extension, entry.is_directory);
        results.push_back(std::move(entry));
    } while (FindNextFileW(hFind, &ffd) != 0);

    FindClose(hFind);
#else
    std::error_code ec;
    for (const auto& dir_ent : std::filesystem::directory_iterator(std::filesystem::path(directory_path), ec)) {
        const std::string fname = dir_ent.path().filename().string();
        const bool hidden = !fname.empty() && fname.front() == '.';
        if (!include_hidden && hidden) continue;

        core::FileEntry entry;
        entry.name = fname;
        entry.full_path = dir_ent.path().string();
        entry.is_directory = dir_ent.is_directory(ec);
        entry.is_hidden = hidden;
        entry.size_bytes = entry.is_directory ? 0 : dir_ent.file_size(ec);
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
    const std::string prof = user_profile_directory();
    auto sub = [&](std::string_view folder) {
        return core::PathUtils::normalize_windows_path(prof + "\\" + std::string(folder));
    };
    return {
        {"Home",        "home",     "shell:Home"},
        {"Desktop",     "desktop",  sub("Desktop")},
        {"Downloads",   "download", sub("Downloads")},
        {"Documents",   "doc",      sub("Documents")},
        {"Pictures",    "image",    sub("Pictures")},
        {"Music",       "music",    sub("Music")},
        {"Videos",      "video",    sub("Videos")},
        {"Network",     "network",  "shell:NetworkPlacesFolder"},
        {"Recycle Bin", "trash",    "shell:RecycleBinFolder"},
    };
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
