#pragma once
/// @file UpdateChecker.hpp
/// @brief GitHub Releases update check (§3): async fetch of `releases/latest`, version compare,
///        in-app portable-zip download, and a self-updater script that swaps the exe on exit.
///        Windows-only (WinHTTP). Failure-soft everywhere: network/JSON/IO errors are reported, never thrown.

#include "Expstrap/Core/Json.hpp"
#include "WinUtils.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(_WIN32)
  #include <windows.h>
  #include <winhttp.h>
  #include <shellapi.h>
#endif

namespace expstrap::shell {

constexpr const char* kRepoSlug       = "shipri/expstrap";
constexpr const char* kReleasesLatest = "https://api.github.com/repos/shipri/expstrap/releases/latest";
constexpr const char* kReleasesList   = "https://api.github.com/repos/shipri/expstrap/releases?per_page=20";
constexpr const char* kReleasesPage   = "https://github.com/shipri/expstrap/releases/latest";

struct ReleaseAsset {
    std::string name;
    std::string url;
    int64_t     size = 0;
};

struct ReleaseInfo {
    bool        fetched = false;
    std::string error;            // set when fetched == false
    std::string tag;              // "v0.0.6"
    std::string version;          // "0.0.6"
    std::string name;             // release title
    std::string html_url;
    std::string notes;            // first ~400 chars of release body
    bool        is_prerelease = false;   // "prerelease" flag from the GitHub release object
    std::vector<ReleaseAsset> assets;
};

/// Compare two dotted versions ("0.0.5" vs "0.0.6"). Returns negative/0/positive.
inline int compare_versions(std::string_view a, std::string_view b) {
    // Ignore pre-release suffixes ("0.0.6-unstable" == "0.0.6", "0.0.7-rc.1" == "0.0.7") — good enough
    // for "is the newest release newer than the running build", which is all this updater needs.
    a = a.substr(0, a.find('-'));
    b = b.substr(0, b.find('-'));
    auto next = [](std::string_view& v) -> long long {
        size_t i = v.find('.');
        const std::string part = std::string(v.substr(0, i));
        v = (i == std::string_view::npos) ? std::string_view{} : v.substr(i + 1);
        try { return std::stoll(part.empty() ? "0" : part); } catch (...) { return 0; }
    };
    std::string_view sa = a, sb = b;
    while (!sa.empty() || !sb.empty()) {
        const long long x = sa.empty() ? 0 : next(sa);
        const long long y = sb.empty() ? 0 : next(sb);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

/// Pick the portable asset matching `arch_token` ("win-x64" / "win-arm64"); falls back to any win zip.
inline const ReleaseAsset* choose_portable_asset(const ReleaseInfo& info, std::string_view arch_token) {
    const ReleaseAsset* fallback = nullptr;
    for (const auto& a : info.assets) {
        const bool is_zip = a.name.size() > 4 && a.name.compare(a.name.size() - 4, 4, ".zip") == 0;
        if (!is_zip || a.name.find("-src") != std::string::npos) continue;
        if (a.name.find(arch_token) != std::string::npos) return &a;
        if (!fallback) fallback = &a;
    }
    return fallback;
}

#if defined(_WIN32)

namespace detail {

inline std::wstring utf8_to_wide_local(std::string_view s) {
    if (s.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

/// Blocking HTTPS GET returning the response body (or empty string on failure + error_out).
inline std::string winhttp_get(std::string_view url, std::string& error_out, std::string_view user_agent) {
    std::wstring whost, path;
    {
        // Minimal URL split: https://host/path
        const std::string u(url);
        const size_t scheme = u.find("://");
        const size_t path_start = scheme == std::string::npos ? std::string::npos : u.find('/', scheme + 3);
        const std::string host = scheme == std::string::npos ? u : u.substr(scheme + 3, path_start == std::string::npos ? std::string::npos : path_start - (scheme + 3));
        path = utf8_to_wide_local(path_start == std::string::npos ? "/" : u.substr(path_start));
        whost = utf8_to_wide_local(host);
    }

    const std::wstring wua = utf8_to_wide_local(user_agent);
    HINTERNET hSession = WinHttpOpen(wua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { error_out = "WinHttpOpen failed"; return {}; }
    WinHttpSetTimeouts(hSession, 5000, 5000, 8000, 15000);

    HINTERNET hConnect = WinHttpConnect(hSession, whost.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); error_out = "WinHttpConnect failed"; return {}; }

    // Allow redirects (github.com → codeload / objects.githubusercontent.com)
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); error_out = "WinHttpOpenRequest failed"; return {}; }
    WinHttpAddRequestHeaders(hRequest, L"Accept: application/vnd.github+json\r\n", (ULONG)-1, WINHTTP_ADDREQ_FLAG_ADD);

    std::string body;
    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, nullptr)) {
        error_out = "GitHub request failed (offline or blocked)";
    } else {
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (status >= 400) {
            error_out = "GitHub returned HTTP " + std::to_string(status);
        } else {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                std::vector<char> buf(avail);
                DWORD read = 0;
                if (!WinHttpReadData(hRequest, buf.data(), avail, &read) || read == 0) break;
                body.append(buf.data(), read);
                if (body.size() > 4 * 1024 * 1024) break; // release notes are small; cap defensively
            }
        }
    }
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return body;
}

/// Streaming HTTPS GET straight into `dest_path`; reports [0,1] progress (content-length permitting).
inline bool winhttp_download(std::string_view url, const std::filesystem::path& dest_path,
                             const std::function<void(float)>& progress, std::string& error_out,
                             int64_t expected_size) {
    std::wstring whost, path;
    {
        const std::string u(url);
        const size_t scheme = u.find("://");
        const size_t path_start = scheme == std::string::npos ? std::string::npos : u.find('/', scheme + 3);
        const std::string host = scheme == std::string::npos ? u
            : u.substr(scheme + 3, path_start == std::string::npos ? std::string::npos : path_start - (scheme + 3));
        path = utf8_to_wide_local(path_start == std::string::npos ? "/" : u.substr(path_start));
        whost = utf8_to_wide_local(host);
    }
    const std::wstring wua = utf8_to_wide_local("expstrap-update-download");
    HINTERNET hSession = WinHttpOpen(wua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { error_out = "WinHttpOpen failed"; return false; }
    WinHttpSetTimeouts(hSession, 5000, 5000, 15000, 60000);
    HINTERNET hConnect = WinHttpConnect(hSession, whost.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); error_out = "WinHttpConnect failed"; return false; }
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); error_out = "WinHttpOpenRequest failed"; return false; }

    bool ok = false;
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (status >= 400) {
            error_out = "GitHub returned HTTP " + std::to_string(status);
        } else {
            wchar_t len_buf[32]{};
            DWORD len_size = sizeof(len_buf);
            int64_t total = -1;
            if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len_buf, &len_size, WINHTTP_NO_HEADER_INDEX)) {
                try { total = std::stoll(len_buf); } catch (...) { total = -1; }
            }
            if (total <= 0) total = expected_size;
            std::error_code ec;
            std::filesystem::create_directories(dest_path.parent_path(), ec);
            std::ofstream ofs(dest_path, std::ios::binary | std::ios::trunc);
            if (!ofs) {
                error_out = "Cannot write " + dest_path.string();
            } else {
                int64_t done = 0;
                DWORD avail = 0;
                bool write_ok = true;
                while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
                    std::vector<char> buf(avail);
                    DWORD read = 0;
                    if (!WinHttpReadData(hRequest, buf.data(), avail, &read) || read == 0) break;
                    ofs.write(buf.data(), static_cast<std::streamsize>(read));
                    done += read;
                    if (progress && total > 0) progress(static_cast<float>(done) / static_cast<float>(total));
                }
                ofs.flush();
                write_ok = static_cast<bool>(ofs) && done > 0;
                if (!write_ok) error_out = "Failed writing " + dest_path.string();
                ok = write_ok;
                if (ok && progress) progress(1.0f);
            }
        }
    } else {
        error_out = "Download failed (offline or blocked)";
    }
    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

} // namespace detail

#endif // _WIN32

namespace detail {
/// Fill `info` from one GitHub release JSON object. Returns false when the object is unusable.
inline bool parse_release_object(const core::JsonValue& obj, ReleaseInfo& info) {
    if (!obj.is_object()) return false;
    info.tag           = obj.get_string("tag_name");
    info.name          = obj.get_string("name");
    info.html_url      = obj.get_string("html_url");
    info.notes         = obj.get_string("body");
    info.is_prerelease = obj.get_bool("prerelease", false);
    if (info.notes.size() > 500) info.notes.resize(500);
    info.version       = info.tag;
    if (!info.version.empty() && (info.version.front() == 'v' || info.version.front() == 'V')) {
        info.version.erase(info.version.begin());
    }
    const core::JsonValue& assets = obj.get("assets");
    if (assets.is_array()) {
        for (const auto& a : assets.as_array()) {
            ReleaseAsset ra;
            ra.name = a.get_string("name");
            ra.url  = a.get_string("browser_download_url");
            ra.size = a.get_int64("size", 0);
            if (!ra.name.empty() && !ra.url.empty()) info.assets.push_back(std::move(ra));
        }
    }
    return !info.tag.empty();
}
} // namespace detail

/// Fetch the newest GitHub release for this repository (blocking; call from a worker thread).
/// `channel`: "stable" (default) reads `releases/latest` — GitHub's Latest, never a pre-release.
///            "prerelease" reads the full release list and returns the newest non-draft release,
///            which may be a pre-release (or a Latest stable build if that is newer).
inline ReleaseInfo fetch_latest_release(std::string_view current_version, std::string_view channel = "stable") {
    ReleaseInfo info;
#if !defined(_WIN32)
    (void)current_version; (void)channel;
    info.error = "Update checks are only available on Windows builds.";
    return info;
#else
    std::string err;
    if (channel == "prerelease") {
        const std::string body = detail::winhttp_get(kReleasesList, err, "expstrap-update-check");
        if (!err.empty()) { info.error = err; return info; }
        core::JsonValue root;
        std::string jerr;
        if (!core::JsonValue::parse(body, root, &jerr) || !root.is_array()) {
            info.error = "Could not parse GitHub response";
            return info;
        }
        // GitHub returns releases newest-first; the first non-draft entry wins (may be a pre-release).
        for (const auto& entry : root.as_array()) {
            if (entry.get_bool("draft", false)) continue;
            ReleaseInfo cand;
            if (detail::parse_release_object(entry, cand)) {
                info = std::move(cand);
                info.fetched = true;
                return info;
            }
        }
        info.error = "No published releases found";
        return info;
    }
    const std::string body = detail::winhttp_get(kReleasesLatest, err, "expstrap-update-check");
    if (!err.empty()) { info.error = err; return info; }
    core::JsonValue root;
    std::string jerr;
    if (!core::JsonValue::parse(body, root, &jerr) || !root.is_object()) {
        info.error = "Could not parse GitHub response";
        return info;
    }
    if (!detail::parse_release_object(root, info)) { info.error = "GitHub response had no tag_name"; return info; }
    info.fetched = true;
    return info;
#endif
}

/// Download `url` to `dest_path`, reporting progress as a fraction [0,1] (blocking; call on a worker thread).
/// Returns true on success.
inline bool download_file(std::string_view url, const std::filesystem::path& dest_path,
                          const std::function<void(float)>& progress, std::string& error_out,
                          int64_t expected_size = -1) {
#if !defined(_WIN32)
    (void)url; (void)dest_path; (void)progress; (void)expected_size;
    error_out = "Downloads are only available on Windows builds.";
    return false;
#else
    return detail::winhttp_download(url, dest_path, progress, error_out, expected_size);
#endif
}

/// Write and launch a self-updater that swaps expstrap.exe (+ thumbsvc/fdt payload) once this
/// process exits, then relaunches. Returns false + error_out when the script couldn't be staged.
inline bool launch_self_updater(const std::filesystem::path& downloaded_zip, std::string& error_out) {
#if !defined(_WIN32)
    (void)downloaded_zip;
    error_out = "Self-update is only available on Windows builds.";
    return false;
#else
    wchar_t exe_buf[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_buf, static_cast<DWORD>(std::size(exe_buf)));
    if (len == 0) { error_out = "GetModuleFileNameW failed"; return false; }
    const std::filesystem::path exe_path(std::wstring_view(exe_buf, len));
    const std::filesystem::path exe_dir = exe_path.parent_path();
    const std::filesystem::path work_dir = downloaded_zip.parent_path();

    const std::string wid = [] {
        std::ostringstream oss;
        oss << reinterpret_cast<uintptr_t>(GetCurrentProcess());
        return oss.str();
    }();
    const std::filesystem::path script = work_dir / ("expstrap-update-" + wid + ".cmd");

    // PowerShell expands the zip, we copy the payload over the running install once it exits.
    const std::string zb = downloaded_zip.string();
    const std::string ed = exe_dir.string();
    std::ostringstream cmd;
    // §13 (v0.0.6): leave no update residue behind — zip, extracted payload, and this script are
    // all deleted after the swap succeeds (the script still self-deletes last).
    cmd << "@echo off\r\n"
        << "setlocal\r\n"
        << "set \"ZIP=" << zb << "\"\r\n"
        << "set \"EXTRACT=" << (work_dir / "extract").string() << "\"\r\n"
        << "set \"EXEDIR=" << ed << "\"\r\n"
        << "ping -n 2 127.0.0.1 >nul\r\n"
        << "powershell -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -Force -LiteralPath $env:ZIP -DestinationPath $env:EXTRACT\"\r\n"
        << "for /r \"%EXTRACT%\" %%f in (expstrap.exe expstrap-thumbsvc.exe expstrap-fdt.dll) do copy /y \"%%f\" \"%EXEDIR%\\%%~nxf\" >nul\r\n"
        << "if not exist \"%EXEDIR%\\expstrap.exe\" (echo Update failed: payload not found & pause & endlocal & exit /b 1)\r\n"
        << "rmdir /s /q \"%EXTRACT%\" >nul 2>&1\r\n"
        << "del /q \"%ZIP%\" >nul 2>&1\r\n"
        << "start \"\" \"%EXEDIR%\\expstrap.exe\"\r\n"
        << "endlocal\r\n"
        << "del \"%~f0\"\r\n";
    {
        std::ofstream ofs(script, std::ios::binary | std::ios::trunc);
        if (!ofs) { error_out = "Cannot stage updater script"; return false; }
        ofs << cmd.str();
    }
    const std::wstring wscript = detail::utf8_to_wide_local(script.string());
    const HINSTANCE rc = ShellExecuteW(nullptr, L"open", wscript.c_str(), nullptr, nullptr, SW_HIDE);
    if (reinterpret_cast<uintptr_t>(rc) <= 32) { error_out = "Failed to launch updater"; return false; }
    return true;
#endif
}

} // namespace expstrap::shell
