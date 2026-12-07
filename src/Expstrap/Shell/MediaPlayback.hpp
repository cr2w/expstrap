/// @file MediaPlayback.hpp
/// @brief Windows MCI (`winmm`) media playback for Quick View (§2.5): real <audio>/<video> playback
///        with zero extra dependencies. Video frames are rendered by MCI into a WS_DISABLED child
///        window (child still paints; expstrap keeps all input, overlays stay clickable, no HWND
///        focus stealing). When the machine cannot decode a codec the open call fails cleanly and
///        the caller falls back to a metadata card instead of a fake waveform.

#pragma once

#if defined(_WIN32)
#include <windows.h>
#include <mmsystem.h> // MCI types (MCIERROR, mciSendStringW) — excluded by WIN32_LEAN_AND_MEAN
#endif

#include <cstdint>
#include <string>

namespace expstrap::shell {

class MediaPlayback {
public:
    MediaPlayback() = default;
    ~MediaPlayback() { close(); }

    MediaPlayback(const MediaPlayback&) = delete;
    MediaPlayback& operator=(const MediaPlayback&) = delete;

    /// @summary Open `utf8_path` for playback. `is_video_media` selects an mpegvideo handler with a
    ///          child render window; otherwise it opens as an audio stream. Returns false when the
    ///          file cannot be decoded on this machine (caller shows a codec notice).
    bool open(const std::string& utf8_path, bool is_video_media, void* parent_hwnd,
              int child_x, int child_y, int child_w, int child_h);

    /// @summary Reposition the MCI child window (video only). No-op for audio.
    void set_rect(int child_x, int child_y, int child_w, int child_h);

    /// @summary Show/hide the child window (hidden while an overlay covers Quick View so the
    ///          HWND never paints above modals such as the context menu or settings window).
    void set_visible(bool visible);

    void close();

    bool is_open() const noexcept { return open_; }
    bool is_video() const noexcept { return video_; }
    bool play();
    bool pause();
    bool toggle();            ///< pause when playing, resume otherwise
    bool is_playing();        ///< MCI `status mode`
    bool at_end();            ///< stopped and position reached length (plays once to completion)
    uint64_t duration_ms();
    uint64_t position_ms();
    void seek_ms(uint64_t ms);
    void set_volume(int vol_0_1000);
    int  volume();            ///< last set volume 0..1000
    void set_mute(bool muted);
    bool muted() const noexcept { return muted_on_; }

private:
    std::string send(const std::wstring& command) const;  // mciSendStringW, returns lowercase-ish payload
    void close_child_window();

    bool open_       = false;
    bool video_      = false;
    bool muted_on_   = false;
    int  volume_     = 850;   // 0..1000
    std::string alias_utf8_ = "expstrap_qv";
#if defined(_WIN32)
    HWND child_hwnd_ = nullptr;
#endif
};

} // namespace expstrap::shell
