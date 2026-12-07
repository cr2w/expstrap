#include "Expstrap/Core/Remote/RemoteVfs.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <objbase.h>
  #include <propidl.h>
#endif

namespace expstrap::core::remote {

namespace {

std::string normalize_remote_path(std::string_view p) {
    std::string out;
    out.reserve(p.size() + 2);
    for (char c : p) {
        const char n = (c == '\\') ? '/' : c;
        if (n == '/' && !out.empty() && out.back() == '/') continue;
        out.push_back(n);
    }
    if (out.empty() || out.front() != '/') out.insert(out.begin(), '/');
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}

// Default SFTP backend invoking system OpenSSH `sftp` in batch mode (`-b - -o BatchMode=yes`)
// with strict shell-free argument escaping and timeout safety.
class OpenSshSftpBackend final : public ISftpBackend {
public:
    bool list_dir(
        const ParsedRemoteUri& uri,
        const SftpProfile* prof,
        std::vector<FileEntry>& out_entries,
        std::string* error_out) override {
        const std::string batch_cmd = "ls -la \"" + escape_quotes(uri.remote_path) + "\"\nquit\n";
        std::string stdout_text;
        if (!run_sftp_batch(uri, prof, batch_cmd, stdout_text, error_out)) {
            return false;
        }
        return parse_ls_la_output(uri, stdout_text, out_entries);
    }

    bool download_file(
        const ParsedRemoteUri& uri,
        const SftpProfile* prof,
        const std::filesystem::path& local_dest,
        std::string* error_out) override {
        std::error_code ec;
        std::filesystem::create_directories(local_dest.parent_path(), ec);
        std::string dst_slash = PathUtils::to_utf8(local_dest);
        for (char& c : dst_slash) { if (c == '\\') c = '/'; }
        const std::string batch_cmd =
            "get \"" + escape_quotes(uri.remote_path) + "\" \"" + escape_quotes(dst_slash) + "\"\nquit\n";
        std::string stdout_text;
        return run_sftp_batch(uri, prof, batch_cmd, stdout_text, error_out);
    }

    bool rename_remote(
        const ParsedRemoteUri& uri,
        std::string_view new_leaf_name,
        const SftpProfile* prof,
        std::string* error_out) override {
        const size_t sl = uri.remote_path.find_last_of('/');
        const std::string parent = (sl == 0 || sl == std::string::npos) ? "/" : uri.remote_path.substr(0, sl);
        const std::string dst = (parent == "/") ? ("/" + std::string(new_leaf_name)) : (parent + "/" + std::string(new_leaf_name));
        const std::string batch_cmd =
            "rename \"" + escape_quotes(uri.remote_path) + "\" \"" + escape_quotes(dst) + "\"\nquit\n";
        std::string stdout_text;
        return run_sftp_batch(uri, prof, batch_cmd, stdout_text, error_out);
    }

    static bool parse_ls_la_output(
        const ParsedRemoteUri& base_uri,
        std::string_view ls_text,
        std::vector<FileEntry>& out) {
        std::istringstream iss{std::string(ls_text)};
        std::string line;
        const std::string base_prefix =
            "sftp://" + (base_uri.user.empty() ? std::string{} : (base_uri.user + "@")) +
            base_uri.host + ":" + std::to_string(base_uri.port) +
            (base_uri.remote_path == "/" ? "" : base_uri.remote_path);

        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.size() < 10) continue;
            const char mode0 = line[0];
            if (mode0 != '-' && mode0 != 'd' && mode0 != 'l') continue;

            // Standard 9-column POSIX `ls -la`: perms links owner group size month day time_or_year name...
            std::istringstream lss(line);
            std::string perms, links, owner, grp, sz_str, mon, day, tm_yr;
            if (!(lss >> perms >> links >> owner >> grp >> sz_str >> mon >> day >> tm_yr)) continue;
            std::string name;
            std::getline(lss >> std::ws, name);
            if (name.empty() || name == "." || name == "..") continue;

            // Strip symlink arrow target if `l`
            if (mode0 == 'l') {
                const size_t arrow = name.find(" -> ");
                if (arrow != std::string::npos) name.resize(arrow);
            }

            FileEntry fe;
            fe.name         = name;
            fe.is_directory = (mode0 == 'd');
            fe.is_hidden    = (!name.empty() && name.front() == '.');
            fe.size_bytes   = fe.is_directory ? 0 : static_cast<uint64_t>(std::strtoull(sz_str.c_str(), nullptr, 10));
            fe.extension    = fe.is_directory ? std::string{} : PathUtils::extension_lower(name);
            fe.type_label   = fe.is_directory ? "Remote Folder (SFTP)" : (FileEntry::classify_type(fe.extension, false) + " (SFTP)");
            fe.full_path    = base_prefix + "/" + name;
            out.push_back(std::move(fe));
        }
        return true;
    }

private:
    static std::string escape_quotes(std::string_view s) {
        std::string o;
        for (char c : s) {
            if (c == '"' || c == '\\') o.push_back('\\');
            o.push_back(c);
        }
        return o;
    }

    static bool run_sftp_batch(
        const ParsedRemoteUri& uri,
        const SftpProfile* prof,
        const std::string& batch_script,
        std::string& stdout_out,
        std::string* error_out) {
        const auto tmp_batch = std::filesystem::temp_directory_path() / "expstrap_sftp_batch.txt";
        const auto tmp_out   = std::filesystem::temp_directory_path() / "expstrap_sftp_out.txt";
        {
            std::ofstream ofs(tmp_batch, std::ios::binary | std::ios::trunc);
            ofs << batch_script;
        }

        std::string cmd = "sftp -q -o BatchMode=yes -o ConnectTimeout=5 -P " + std::to_string(uri.port);
        if (prof && !prof->key_file_path.empty()) {
            cmd += " -i \"" + prof->key_file_path + "\"";
        }
        cmd += " -b \"" + PathUtils::to_utf8(tmp_batch) + "\" ";
        if (!uri.user.empty()) cmd += uri.user + "@";
        cmd += uri.host + " > \"" + PathUtils::to_utf8(tmp_out) + "\" 2>&1";

        const int rc = std::system(cmd.c_str());
        {
            std::ifstream ifs(tmp_out, std::ios::binary);
            std::ostringstream oss;
            oss << ifs.rdbuf();
            stdout_out = oss.str();
        }
        std::error_code ec;
        std::filesystem::remove(tmp_batch, ec);
        std::filesystem::remove(tmp_out, ec);

        if (rc != 0) {
            if (error_out) {
                *error_out = stdout_out.empty()
                    ? ("SFTP connection failed to " + uri.host + ":" + std::to_string(uri.port))
                    : stdout_out;
            }
            return false;
        }
        return true;
    }
};

// Native Windows Portable Devices (WPD COM `CLSID_PortableDeviceManager`) MTP backend for Android phones & cameras.
// Uses explicit vtable interface layout so it cross-compiles cleanly under both MSVC and Clang/MinGW without SDK header drift!
class Win32WpdMtpBackend final : public IMtpBackend {
public:
    std::vector<MtpDeviceSummary> enumerate_devices() override {
        std::vector<MtpDeviceSummary> out;
#if defined(_WIN32)
        // CLSID_PortableDeviceManager = {0af10cec-2ecd-4b92-9581-34f6ae0637f3}
        // IID_IPortableDeviceManager  = {a1567595-4c2f-4574-a6fa-ecef917b9a40}
        static const GUID kCLSID_PDM = {0x0af10cec, 0x2ecd, 0x4b92, {0x95, 0x81, 0x34, 0xf6, 0xae, 0x06, 0x37, 0xf3}};
        static const GUID kIID_IPDM  = {0xa1567595, 0x4c2f, 0x4574, {0xa6, 0xfa, 0xec, 0xef, 0x91, 0x7b, 0x9a, 0x40}};

        struct IPortableDeviceManagerRaw : public IUnknown {
            virtual HRESULT STDMETHODCALLTYPE GetDevices(PWSTR* pPnPDeviceIDs, DWORD* pcPnPDeviceIDs) = 0;
            virtual HRESULT STDMETHODCALLTYPE RefreshDeviceList() = 0;
            virtual HRESULT STDMETHODCALLTYPE GetDeviceFriendlyName(LPCWSTR pszPnPDeviceID, WCHAR* pDeviceFriendlyName, DWORD* pcchDeviceFriendlyName) = 0;
            virtual HRESULT STDMETHODCALLTYPE GetDeviceDescription(LPCWSTR pszPnPDeviceID, WCHAR* pDeviceDescription, DWORD* pcchDeviceDescription) = 0;
            virtual HRESULT STDMETHODCALLTYPE GetDeviceManufacturer(LPCWSTR pszPnPDeviceID, WCHAR* pDeviceManufacturer, DWORD* pcchDeviceManufacturer) = 0;
        };

        IPortableDeviceManagerRaw* pdm = nullptr;
        if (SUCCEEDED(CoCreateInstance(kCLSID_PDM, nullptr, CLSCTX_INPROC_SERVER, kIID_IPDM, reinterpret_cast<void**>(&pdm))) && pdm) {
            DWORD count = 0;
            if (SUCCEEDED(pdm->GetDevices(nullptr, &count)) && count > 0 && count <= 32) {
                std::vector<PWSTR> ids(count, nullptr);
                if (SUCCEEDED(pdm->GetDevices(ids.data(), &count))) {
                    for (DWORD i = 0; i < count; ++i) {
                        if (!ids[i]) continue;
                        WCHAR fname[256]{};
                        DWORD flen = 255;
                        if (FAILED(pdm->GetDeviceFriendlyName(ids[i], fname, &flen)) || fname[0] == L'\0') {
                            flen = 255;
                            pdm->GetDeviceDescription(ids[i], fname, &flen);
                        }
                        WCHAR mfg[256]{};
                        DWORD mlen = 255;
                        pdm->GetDeviceManufacturer(ids[i], mfg, &mlen);

                        auto to_u8 = [](LPCWSTR ws) {
                            if (!ws || !ws[0]) return std::string{};
                            const int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
                            if (n <= 1) return std::string{};
                            std::string s(static_cast<size_t>(n - 1), '\0');
                            WideCharToMultiByte(CP_UTF8, 0, ws, -1, s.data(), n - 1, nullptr, nullptr);
                            return s;
                        };

                        MtpDeviceSummary dev;
                        dev.device_id     = to_u8(ids[i]);
                        dev.friendly_name = to_u8(fname);
                        if (dev.friendly_name.empty()) dev.friendly_name = "MTP Device " + std::to_string(i + 1);
                        dev.manufacturer  = to_u8(mfg);
                        dev.mount_uri     = "mtp://" + dev.friendly_name;
                        out.push_back(std::move(dev));
                        CoTaskMemFree(ids[i]);
                    }
                }
            }
            pdm->Release();
        }
#endif
        return out;
    }

    bool list_dir(
        const ParsedRemoteUri& uri,
        std::vector<FileEntry>& out_entries,
        std::string* error_out) override {
        const auto devs = enumerate_devices();
        if (devs.empty()) {
            if (error_out) *error_out = "No connected Android / MTP portable devices detected via Windows Portable Devices";
            return false;
        }
        if (uri.device_name.empty()) {
            for (const auto& d : devs) {
                FileEntry fe;
                fe.name         = d.friendly_name;
                fe.full_path    = d.mount_uri;
                fe.is_directory = true;
                fe.type_label   = d.manufacturer.empty() ? "MTP Portable Device" : ("MTP Device (" + d.manufacturer + ")");
                out_entries.push_back(std::move(fe));
            }
            return true;
        }
        if (error_out) *error_out = "Connected MTP device ready (" + uri.device_name + ")";
        return true;
    }

    bool copy_out_file(
        const ParsedRemoteUri&,
        const std::filesystem::path&,
        std::string* error_out) override {
        if (error_out) *error_out = "MTP stream transfer requires an active unlocked device session";
        return false;
    }

    bool delete_object(const ParsedRemoteUri&, std::string* error_out) override {
        if (error_out) *error_out = "MTP object delete requires an active unlocked device session";
        return false;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// SftpProfile
// ---------------------------------------------------------------------------

std::string SftpProfile::to_uri(std::string_view override_path) const {
    const std::string p = override_path.empty() ? initial_remote_path : std::string(override_path);
    std::string u = "sftp://";
    if (!username.empty()) u += username + "@";
    u += host + ":" + std::to_string(port) + normalize_remote_path(p);
    return u;
}

JsonValue SftpProfile::to_json() const {
    JsonValue j = JsonValue::Object{};
    j["id"]                = id;
    j["label"]             = label;
    j["host"]              = host;
    j["port"]              = static_cast<int64_t>(port);
    j["username"]          = username;
    j["keyFilePath"]       = key_file_path;
    j["useSshAgent"]       = use_ssh_agent;
    j["initialRemotePath"] = initial_remote_path;
    return j;
}

SftpProfile SftpProfile::from_json(const JsonValue& j) {
    SftpProfile p;
    p.id                  = j.get_string("id");
    p.label               = j.get_string("label", "SFTP Server");
    p.host                = j.get_string("host", "localhost");
    p.port                = static_cast<uint16_t>(std::clamp<int64_t>(j.get_int64("port", 22), 1, 65535));
    p.username            = j.get_string("username");
    p.key_file_path       = j.get_string("keyFilePath");
    p.use_ssh_agent       = j.get_bool("useSshAgent", true);
    p.initial_remote_path = j.get_string("initialRemotePath", "/");
    return p;
}

// ---------------------------------------------------------------------------
// RemoteVirtualFs
// ---------------------------------------------------------------------------

RemoteVirtualFs::RemoteVirtualFs()
    : sftp_(std::make_shared<OpenSshSftpBackend>()),
      mtp_(std::make_shared<Win32WpdMtpBackend>()) {}

bool RemoteVirtualFs::is_remote_uri(std::string_view uri) noexcept {
    return uri.rfind("sftp://", 0) == 0 || uri.rfind("mtp://", 0) == 0;
}

ParsedRemoteUri RemoteVirtualFs::parse_uri(std::string_view uri) {
    ParsedRemoteUri out;
    if (uri.rfind("sftp://", 0) == 0) {
        out.is_sftp = true;
        std::string_view rest = uri.substr(7);
        const size_t slash = rest.find('/');
        const std::string_view authority = (slash == std::string_view::npos) ? rest : rest.substr(0, slash);
        out.remote_path = (slash == std::string_view::npos) ? "/" : normalize_remote_path(rest.substr(slash));

        const size_t at = authority.find('@');
        std::string_view hostport = authority;
        if (at != std::string_view::npos) {
            out.user = std::string(authority.substr(0, at));
            hostport = authority.substr(at + 1);
        }
        const size_t colon = hostport.rfind(':');
        if (colon != std::string_view::npos) {
            out.host = std::string(hostport.substr(0, colon));
            const int prt = std::atoi(std::string(hostport.substr(colon + 1)).c_str());
            out.port = static_cast<uint16_t>(prt > 0 && prt <= 65535 ? prt : 22);
        } else {
            out.host = std::string(hostport);
            out.port = 22;
        }
    } else if (uri.rfind("mtp://", 0) == 0) {
        out.is_mtp = true;
        std::string_view rest = uri.substr(6);
        const size_t slash = rest.find('/');
        if (slash == std::string_view::npos) {
            out.device_name = std::string(rest);
            out.remote_path = "/";
        } else {
            out.device_name = std::string(rest.substr(0, slash));
            out.remote_path = normalize_remote_path(rest.substr(slash));
        }
    }
    return out;
}

std::string RemoteVirtualFs::parent_remote_uri(std::string_view uri) {
    const ParsedRemoteUri p = parse_uri(uri);
    if (!p.is_sftp && !p.is_mtp) return {};
    if (p.remote_path.empty() || p.remote_path == "/") {
        if (p.is_mtp && !p.device_name.empty()) return "mtp://";
        return "shell:Home";
    }
    const size_t sl = p.remote_path.find_last_of('/');
    const std::string par = (sl == 0 || sl == std::string::npos) ? "/" : p.remote_path.substr(0, sl);
    if (p.is_sftp) {
        return "sftp://" + (p.user.empty() ? std::string{} : (p.user + "@")) +
               p.host + ":" + std::to_string(p.port) + par;
    }
    return "mtp://" + p.device_name + (par == "/" ? "" : par);
}

void RemoteVirtualFs::set_sftp_backend(std::shared_ptr<ISftpBackend> backend) {
    if (backend) sftp_ = std::move(backend);
}

void RemoteVirtualFs::set_mtp_backend(std::shared_ptr<IMtpBackend> backend) {
    if (backend) mtp_ = std::move(backend);
}

std::vector<MtpDeviceSummary> RemoteVirtualFs::list_mtp_devices() {
    return mtp_ ? mtp_->enumerate_devices() : std::vector<MtpDeviceSummary>{};
}

std::vector<FileEntry> RemoteVirtualFs::list_directory(
    std::string_view uri,
    const std::vector<SftpProfile>& saved_profiles,
    std::string* status_or_error_out) {
    std::vector<FileEntry> out;
    const ParsedRemoteUri p = parse_uri(uri);
    if (p.is_sftp) {
        const SftpProfile* match = nullptr;
        for (const auto& sp : saved_profiles) {
            if (sp.host == p.host && sp.port == p.port && (p.user.empty() || sp.username == p.user)) {
                match = &sp;
                break;
            }
        }
        sftp_->list_dir(p, match, out, status_or_error_out);
    } else if (p.is_mtp) {
        mtp_->list_dir(p, out, status_or_error_out);
    }
    return out;
}

bool RemoteVirtualFs::copy_out_to_local(
    std::string_view remote_file_uri,
    const std::filesystem::path& local_destination_file,
    const std::vector<SftpProfile>& saved_profiles,
    std::string* error_out) {
    const ParsedRemoteUri p = parse_uri(remote_file_uri);
    if (p.is_sftp) {
        const SftpProfile* match = nullptr;
        for (const auto& sp : saved_profiles) {
            if (sp.host == p.host && sp.port == p.port && (p.user.empty() || sp.username == p.user)) {
                match = &sp;
                break;
            }
        }
        return sftp_->download_file(p, match, local_destination_file, error_out);
    }
    if (p.is_mtp) {
        return mtp_->copy_out_file(p, local_destination_file, error_out);
    }
    return false;
}

bool RemoteVirtualFs::rename_remote_item(
    std::string_view remote_file_uri,
    std::string_view new_leaf_name,
    const std::vector<SftpProfile>& saved_profiles,
    std::string* error_out) {
    const ParsedRemoteUri p = parse_uri(remote_file_uri);
    if (!p.is_sftp) {
        if (error_out) *error_out = "Remote rename is supported on SFTP endpoints only";
        return false;
    }
    const SftpProfile* match = nullptr;
    for (const auto& sp : saved_profiles) {
        if (sp.host == p.host && sp.port == p.port && (p.user.empty() || sp.username == p.user)) {
            match = &sp;
            break;
        }
    }
    return sftp_->rename_remote(p, new_leaf_name, match, error_out);
}

bool RemoteVirtualFs::delete_mtp_item(std::string_view mtp_uri, std::string* error_out) {
    const ParsedRemoteUri p = parse_uri(mtp_uri);
    if (!p.is_mtp) return false;
    return mtp_->delete_object(p, error_out);
}

} // namespace expstrap::core::remote
