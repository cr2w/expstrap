/// @file MediaPlayback.cpp
/// @brief MCI implementation of Quick View media playback. Plain-English contract:
///        - `open` tries `type mpegvideo` (legacy DirectShow path, Broadest codec coverage on
///          stock Windows 10/11 for .mp4/.avi/.wmv) and falls back to a handler chosen purely by
///          file extension for audio streams.
///        - Failure is a clean `false`, never a crash; the UI degrades to a codec notice.
///        - Video renders into a WS_DISABLED child HWND: frames still paint, expstrap keeps 100%
///          of mouse/keyboard focus so context menus and dialogs never get covered.

#include "MediaPlayback.hpp"

#include "WinUtils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iterator>

namespace expstrap::shell {

#if defined(_WIN32)

static std::string trim_copy(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string MediaPlayback::send(const std::wstring& command) const {
    wchar_t buf[512]{};
    const MCIERROR err = mciSendStringW(command.c_str(), buf, static_cast<UINT>(std::size(buf)), nullptr);
    if (err != 0) return {};
    return trim_copy(win::wide_to_utf8(std::wstring_view(buf)));
}

static uint64_t parse_u64(const std::string& s) {
    if (s.empty()) return 0;
    try { return static_cast<uint64_t>(std::stoull(s)); } catch (...) { return 0; }
}

bool MediaPlayback::open(const std::string& utf8_path, bool is_video_media, void* parent_hwnd,
                         int child_x, int child_y, int child_w, int child_h) {
    close();

    std::string path = utf8_path;
    for (char& c : path) if (c == '"') c = '\''; // strip quotes (MCI command delimiters)

    const unsigned long long parent_num =
        reinterpret_cast<uintptr_t>(static_cast<HWND>(parent_hwnd));
    wchar_t open_cmd[1024]{};
    std::wstring wpath = win::utf8_to_wide(path);

    if (is_video_media) {
        // mpegvideo first (DirectShow codec chain); fall back to "by extension" if that fails.
        _snwprintf_s(open_cmd, std::size(open_cmd), _TRUNCATE,
            L"open \"%s\" type mpegvideo alias %hs style child parent %llu",
            wpath.c_str(), alias_utf8_.c_str(), parent_num);
        if (mciSendStringW(open_cmd, nullptr, 0, nullptr) != 0) {
            _snwprintf_s(open_cmd, std::size(open_cmd), _TRUNCATE,
                L"open \"%s\" alias %hs style child parent %llu",
                wpath.c_str(), alias_utf8_.c_str(), parent_num);
            if (mciSendStringW(open_cmd, nullptr, 0, nullptr) != 0) {
                return false;
            }
        }
        video_ = true;
    } else {
        _snwprintf_s(open_cmd, std::size(open_cmd), _TRUNCATE,
            L"open \"%s\" alias %hs", wpath.c_str(), alias_utf8_.c_str());
        if (mciSendStringW(open_cmd, nullptr, 0, nullptr) != 0) {
            return false;
        }
        video_ = false;
    }

    // Millisecond timebase for deterministic seeking and progress polling.
    send(L"set expstrap_qv time format milliseconds");

    if (video_ && parent_hwnd) {
        const std::string hdl = send(L"status expstrap_qv window handle");
        child_hwnd_ = reinterpret_cast<HWND>(static_cast<uintptr_t>(parse_u64(hdl)));
        if (child_hwnd_) {
            // WS_DISABLED: MCI paints frames but every click/keystroke stays with expstrap's UI.
            const LONG_PTR style = GetWindowLongPtrW(child_hwnd_, GWL_STYLE);
            SetWindowLongPtrW(child_hwnd_, GWL_STYLE, (style | WS_CHILD | WS_CLIPSIBLINGS) & ~WS_VISIBLE | WS_DISABLED);
            set_rect(child_x, child_y, child_w, child_h);
            SetWindowPos(child_hwnd_, nullptr, child_x, child_y, std::max(1, child_w), std::max(1, child_h),
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        }
    } else {
        child_hwnd_ = nullptr;
    }

    set_mute(muted_on_);
    set_volume(volume_);

    open_ = true;
    play(); // auto-play on open
    return true;
}

void MediaPlayback::set_rect(int child_x, int child_y, int child_w, int child_h) {
    if (!child_hwnd_) return;
    SetWindowPos(child_hwnd_, nullptr, child_x, child_y, std::max(1, child_w), std::max(1, child_h),
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

void MediaPlayback::set_visible(bool visible) {
    if (!child_hwnd_) return;
    ShowWindow(child_hwnd_, visible ? SW_SHOWNA : SW_HIDE);
}

void MediaPlayback::close_child_window() {
    if (child_hwnd_) {
        DestroyWindow(child_hwnd_);
        child_hwnd_ = nullptr;
    }
}

void MediaPlayback::close() {
    if (open_ || child_hwnd_) {
        send(L"stop expstrap_qv");
        send(L"close expstrap_qv");
    }
    close_child_window();
    open_ = false;
}

bool MediaPlayback::play() {
    if (!open_) return false;
    return mciSendStringW(L"play expstrap_qv", nullptr, 0, nullptr) == 0;
}

bool MediaPlayback::pause() {
    if (!open_) return false;
    return mciSendStringW(L"pause expstrap_qv", nullptr, 0, nullptr) == 0;
}

bool MediaPlayback::toggle() {
    return is_playing() ? pause() : play();
}

bool MediaPlayback::is_playing() {
    if (!open_) return false;
    const std::string mode = send(L"status expstrap_qv mode");
    return mode == "playing";
}

bool MediaPlayback::at_end() {
    if (!open_) return false;
    if (is_playing()) return false;
    const uint64_t len = duration_ms();
    if (len == 0) return false;
    return position_ms() + 250 >= len;
}

uint64_t MediaPlayback::duration_ms() {
    if (!open_) return 0;
    return parse_u64(send(L"status expstrap_qv length"));
}

uint64_t MediaPlayback::position_ms() {
    if (!open_) return 0;
    return parse_u64(send(L"status expstrap_qv position"));
}

void MediaPlayback::seek_ms(uint64_t ms) {
    if (!open_) return;
    wchar_t buf[128]{};
    _snwprintf_s(buf, std::size(buf), _TRUNCATE, L"seek expstrap_qv to %llu",
                 static_cast<unsigned long long>(ms));
    mciSendStringW(buf, nullptr, 0, nullptr);
}

void MediaPlayback::set_volume(int vol_0_1000) {
    volume_ = std::clamp(vol_0_1000, 0, 1000);
    wchar_t buf[128]{};
    _snwprintf_s(buf, std::size(buf), _TRUNCATE, L"setaudio expstrap_qv volume to %d", volume_);
    mciSendStringW(buf, nullptr, 0, nullptr);
}

int MediaPlayback::volume() {
    return volume_;
}

void MediaPlayback::set_mute(bool muted) {
    muted_on_ = muted;
    mciSendStringW(muted ? L"setaudio expstrap_qv off" : L"setaudio expstrap_qv on", nullptr, 0, nullptr);
}

#else // !_WIN32

bool MediaPlayback::open(const std::string&, bool, void*, int, int, int, int) { return false; }
void MediaPlayback::set_rect(int, int, int, int) {}
void MediaPlayback::set_visible(bool) {}
void MediaPlayback::close() {}
bool MediaPlayback::play() { return false; }
bool MediaPlayback::pause() { return false; }
bool MediaPlayback::toggle() { return false; }
bool MediaPlayback::is_playing() { return false; }
bool MediaPlayback::at_end() { return false; }
uint64_t MediaPlayback::duration_ms() { return 0; }
uint64_t MediaPlayback::position_ms() { return 0; }
void MediaPlayback::seek_ms(uint64_t) {}
void MediaPlayback::set_volume(int) {}
int MediaPlayback::volume() { return 0; }
void MediaPlayback::set_mute(bool) {}

#endif // _WIN32

} // namespace expstrap::shell
