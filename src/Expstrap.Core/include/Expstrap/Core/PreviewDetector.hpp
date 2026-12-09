#pragma once
/// @file PreviewDetector.hpp
/// @brief Crash-proof pure in-process encoding detector, `.lrc` / code / text reader, archive summary,
///        MP4/WAV/ID3/FLAC/OGG header sniffer, and folder inspector.
///        NEVER invokes registered Windows Shell preview/property/codec COM handlers in-process.

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace expstrap::core {

enum class PreviewType {
    None,
    Image,
    Text,
    LyricsLrc,
    AudioVideo,
    Video,
    Audio,
    Archive,
    Pdf,
    Font,
    Folder,
    PluginCustom,
    BinarySummary
};

struct LrcTimestampLine {
    int64_t time_ms = 0;
    std::string lyric_text;
};

struct PreviewData {
    PreviewType type = PreviewType::None;
    std::string title;
    std::string subtitle;
    std::string encoding_label;
    std::string text_body;
    std::vector<std::string> text_lines;   // same content as text_body, pre-split (scroll/select/copy)
    std::string image_path;
    uint64_t folder_files = 0;
    uint64_t folder_dirs  = 0;
    uint64_t total_bytes  = 0;
    uint32_t video_width  = 0;
    uint32_t video_height = 0;
    double   duration_sec = 0.0;
    std::string media_codec;
    std::vector<float> audio_waveform; // normalized [0..1] amplitude bars for Quick View / Preview Pane
    std::vector<LrcTimestampLine> lrc_lines;
    std::vector<std::string> archive_entries;
    std::vector<std::pair<std::string, std::string>> metadata_kv;
};

class PreviewInspector {
public:
    /// @summary Return true if extension is a known text/lyrics/source/config file that MUST be read as raw bytes
    ///          and NEVER routed to any registered Windows Shell extension (`IPreviewHandler` / `IThumbnailProvider`).
    static bool is_known_text_like_extension(std::string_view ext_lower) noexcept;

    static PreviewData inspect_path(const std::filesystem::path& path, size_t max_text_bytes = 64 * 1024);

    /// @summary Fault-tolerant UTF-8 / UTF-16 LE / UTF-16 BE / Windows-1252 decoder; handles odd-length and malformed surrogates cleanly.
    static std::pair<std::string, std::string> decode_text_buffer(const uint8_t* bytes, size_t len);

    /// @summary Parse `[mm:ss.xx]` LRC synchronized lyrics lines safely.
    static std::vector<LrcTimestampLine> parse_lrc_lyrics(std::string_view utf8_text);
};

} // namespace expstrap::core
