#pragma once
/// @file WinUtils.hpp
/// @brief UTF-8 <-> UTF-16 conversion and portable executable directory helpers.

#include <filesystem>
#include <string>
#include <string_view>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif

#if !defined(_WIN32)
  #include <unistd.h>
#endif

namespace expstrap::win {

inline std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) return {};
#if defined(_WIN32)
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
#else
    return std::wstring(utf8.begin(), utf8.end());
#endif
}

inline std::string wide_to_utf8(std::wstring_view wide) {
    if (wide.empty()) return {};
#if defined(_WIN32)
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
#else
    std::string out;
    out.reserve(wide.size());
    for (wchar_t wc : wide) out.push_back(static_cast<char>(wc & 0x7F));
    return out;
#endif
}

inline std::filesystem::path executable_directory() {
#if defined(_WIN32)
    wchar_t buf[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len > 0) {
        return std::filesystem::path(std::wstring_view(buf, len)).parent_path();
    }
#elif defined(__linux__)
    char buf[4096]{};
    const ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) {
        buf[len] = '\0';
        return std::filesystem::path(buf).parent_path();
    }
#endif
    return std::filesystem::current_path();
}

} // namespace expstrap::win
