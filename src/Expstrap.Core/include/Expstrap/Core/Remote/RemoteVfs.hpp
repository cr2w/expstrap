#pragma once
/// @file RemoteVfs.hpp
/// @brief SFTP (`sftp://user@host:22/path`) and Android/Camera MTP (`mtp://<device>/DCIM/...`)
///        virtual folder subsystem (§3.3).
///        - Connection profiles persisted in `expstrap/data/settings.json` (key-file, ssh-agent, or password).
///        - Background session pool for SFTP (`sftp` / OpenSSH batch transport + injectable `IRemoteTransport`
///          for deterministic unit testing and offline simulation).
///        - Windows Portable Devices (`IPortableDeviceManager` / `IPortableDeviceContent` WPD COM) enumeration,
///          object hierarchy browsing, copy-out stream download, and delete for connected Android MTP devices.

#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/Json.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace expstrap::core::remote {

struct SftpProfile {
    std::string id;
    std::string label;
    std::string host = "localhost";
    uint16_t    port = 22;
    std::string username;
    std::string key_file_path;
    bool        use_ssh_agent = true;
    std::string initial_remote_path = "/";

    std::string to_uri(std::string_view override_path = {}) const;
    JsonValue to_json() const;
    static SftpProfile from_json(const JsonValue& j);
};

struct MtpDeviceSummary {
    std::string device_id;      // PnP device ID or friendly alias
    std::string friendly_name;  // e.g. "Pixel 8 Pro"
    std::string manufacturer;   // e.g. "Google"
    std::string mount_uri;      // e.g. "mtp://Pixel 8 Pro"
};

struct ParsedRemoteUri {
    bool is_sftp = false;
    bool is_mtp  = false;
    std::string user;
    std::string host;
    uint16_t    port = 22;
    std::string device_name;
    std::string remote_path; // normalized forward-slash path, e.g. "/var/log" or "/Internal shared storage/DCIM"
};

/// @summary Pluggable SFTP backend interface (OpenSSH / Win32 OpenSSH `sftp.exe` pool in production, mockable in unit tests).
class ISftpBackend {
public:
    virtual ~ISftpBackend() = default;
    virtual bool list_dir(
        const ParsedRemoteUri& uri,
        const SftpProfile* matching_profile,
        std::vector<FileEntry>& out_entries,
        std::string* error_out) = 0;

    virtual bool download_file(
        const ParsedRemoteUri& uri,
        const SftpProfile* matching_profile,
        const std::filesystem::path& local_dest,
        std::string* error_out) = 0;

    virtual bool rename_remote(
        const ParsedRemoteUri& uri,
        std::string_view new_leaf_name,
        const SftpProfile* matching_profile,
        std::string* error_out) = 0;
};

/// @summary Pluggable MTP backend interface (Win32 WPD `IPortableDeviceManager` COM in production, mockable in unit tests).
class IMtpBackend {
public:
    virtual ~IMtpBackend() = default;
    virtual std::vector<MtpDeviceSummary> enumerate_devices() = 0;
    virtual bool list_dir(
        const ParsedRemoteUri& uri,
        std::vector<FileEntry>& out_entries,
        std::string* error_out) = 0;
    virtual bool copy_out_file(
        const ParsedRemoteUri& uri,
        const std::filesystem::path& local_dest,
        std::string* error_out) = 0;
    virtual bool delete_object(
        const ParsedRemoteUri& uri,
        std::string* error_out) = 0;
};

class RemoteVirtualFs {
public:
    RemoteVirtualFs();

    static bool is_remote_uri(std::string_view uri) noexcept;
    static ParsedRemoteUri parse_uri(std::string_view uri);
    static std::string parent_remote_uri(std::string_view uri);

    void set_sftp_backend(std::shared_ptr<ISftpBackend> backend);
    void set_mtp_backend(std::shared_ptr<IMtpBackend> backend);

    std::vector<MtpDeviceSummary> list_mtp_devices();

    std::vector<FileEntry> list_directory(
        std::string_view uri,
        const std::vector<SftpProfile>& saved_profiles,
        std::string* status_or_error_out = nullptr);

    bool copy_out_to_local(
        std::string_view remote_file_uri,
        const std::filesystem::path& local_destination_file,
        const std::vector<SftpProfile>& saved_profiles,
        std::string* error_out = nullptr);

    bool rename_remote_item(
        std::string_view remote_file_uri,
        std::string_view new_leaf_name,
        const std::vector<SftpProfile>& saved_profiles,
        std::string* error_out = nullptr);

    bool delete_mtp_item(
        std::string_view mtp_uri,
        std::string* error_out = nullptr);

private:
    std::shared_ptr<ISftpBackend> sftp_;
    std::shared_ptr<IMtpBackend>  mtp_;
};

} // namespace expstrap::core::remote
