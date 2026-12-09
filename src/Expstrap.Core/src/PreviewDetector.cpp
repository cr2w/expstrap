#include "Expstrap/Core/PreviewDetector.hpp"
#include "Expstrap/Core/Archive/ArchiveVfs.hpp"
#include <cstdio>
#include <cwchar>
#include <iterator>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#endif
#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unordered_set>

namespace expstrap::core {

namespace {

void append_utf8_codepoint(std::string& out, uint32_t cp) {
    if (cp == 0) return;
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        cp = 0xFFFDu; // replacement character for malformed surrogates
    }
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string sanitize_or_transcode_utf8(const uint8_t* bytes, size_t len, bool* was_latin1_fallback) {
    if (was_latin1_fallback) *was_latin1_fallback = false;
    std::string out;
    out.reserve(len);
    size_t i = 0;
    bool had_invalid = false;
    while (i < len) {
        const uint8_t b0 = bytes[i];
        if (b0 < 0x80u) {
            if (b0 != 0) out.push_back(static_cast<char>(b0));
            ++i;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < len && (bytes[i + 1] & 0xC0u) == 0x80u) {
            const uint32_t cp = ((b0 & 0x1Fu) << 6) | (bytes[i + 1] & 0x3Fu);
            if (cp >= 0x80u) {
                append_utf8_codepoint(out, cp);
                i += 2;
                continue;
            }
            had_invalid = true;
            append_utf8_codepoint(out, b0);
            ++i;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < len &&
                   (bytes[i + 1] & 0xC0u) == 0x80u && (bytes[i + 2] & 0xC0u) == 0x80u) {
            const uint32_t cp = ((b0 & 0x0Fu) << 12) | ((bytes[i + 1] & 0x3Fu) << 6) | (bytes[i + 2] & 0x3Fu);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                append_utf8_codepoint(out, cp);
                i += 3;
                continue;
            }
            had_invalid = true;
            append_utf8_codepoint(out, b0);
            ++i;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < len &&
                   (bytes[i + 1] & 0xC0u) == 0x80u && (bytes[i + 2] & 0xC0u) == 0x80u && (bytes[i + 3] & 0xC0u) == 0x80u) {
            const uint32_t cp = ((b0 & 0x07u) << 18) | ((bytes[i + 1] & 0x3Fu) << 12) |
                                ((bytes[i + 2] & 0x3Fu) << 6) | (bytes[i + 3] & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                append_utf8_codepoint(out, cp);
                i += 4;
                continue;
            }
            had_invalid = true;
            append_utf8_codepoint(out, b0);
            ++i;
        } else {
            had_invalid = true;
            append_utf8_codepoint(out, b0); // clean Latin-1 / Windows-1252 high byte fallback
            ++i;
        }
    }
    if (was_latin1_fallback) *was_latin1_fallback = had_invalid;
    return out;
}

uint32_t read_be32(const uint8_t* p) noexcept {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

void sniff_mp4_boxes(const uint8_t* buf, size_t len, PreviewData& out) {
    // Safe bounded ISO BMFF box walker (ftyp / moov / mvhd / trak / tkhd / stsd) — zero pointer arithmetic UB
    size_t pos = 0;
    while (pos + 8 <= len) {
        uint64_t box_sz = read_be32(buf + pos);
        const char type[5] = {
            static_cast<char>(buf[pos + 4]), static_cast<char>(buf[pos + 5]),
            static_cast<char>(buf[pos + 6]), static_cast<char>(buf[pos + 7]), '\0'
        };
        size_t hdr_sz = 8;
        if (box_sz == 1) {
            if (pos + 16 > len) break;
            box_sz = (uint64_t(read_be32(buf + pos + 8)) << 32) | read_be32(buf + pos + 12);
            hdr_sz = 16;
        } else if (box_sz == 0) {
            box_sz = len - pos;
        }
        if (box_sz < hdr_sz || pos + box_sz > len) {
            // Bounded scan inside partial buffer for codec fourcc tags
            break;
        }

        if (std::strcmp(type, "ftyp") == 0 && box_sz >= 12) {
            std::string brand(reinterpret_cast<const char*>(buf + pos + 8), 4);
            out.metadata_kv.push_back({"ISO Brand", brand});
        } else if (std::strcmp(type, "moov") == 0 || std::strcmp(type, "trak") == 0 ||
                   std::strcmp(type, "mdia") == 0 || std::strcmp(type, "minf") == 0 ||
                   std::strcmp(type, "stbl") == 0) {
            sniff_mp4_boxes(buf + pos + hdr_sz, static_cast<size_t>(box_sz - hdr_sz), out);
        } else if (std::strcmp(type, "mvhd") == 0 && box_sz >= hdr_sz + 20) {
            const uint8_t ver = buf[pos + hdr_sz];
            if (ver == 0 && box_sz >= hdr_sz + 20) {
                const uint32_t scale = read_be32(buf + pos + hdr_sz + 12);
                const uint32_t dur   = read_be32(buf + pos + hdr_sz + 16);
                if (scale > 0) out.duration_sec = static_cast<double>(dur) / static_cast<double>(scale);
            }
        } else if (std::strcmp(type, "tkhd") == 0 && box_sz >= hdr_sz + 84) {
            const uint8_t ver = buf[pos + hdr_sz];
            const size_t w_off = (ver == 1) ? (hdr_sz + 88) : (hdr_sz + 76);
            if (box_sz >= w_off + 8) {
                const uint32_t w = read_be32(buf + pos + w_off) >> 16;
                const uint32_t h = read_be32(buf + pos + w_off + 4) >> 16;
                if (w > 0 && h > 0) {
                    out.video_width  = w;
                    out.video_height = h;
                }
            }
        } else if (std::strcmp(type, "stsd") == 0 && box_sz >= hdr_sz + 16) {
            const size_t entry_off = pos + hdr_sz + 8;
            if (entry_off + 8 <= pos + box_sz) {
                const std::string fourcc(reinterpret_cast<const char*>(buf + entry_off + 4), 4);
                if (fourcc == "avc1" || fourcc == "avc3") out.media_codec = "H.264 / AVC";
                else if (fourcc == "hvc1" || fourcc == "hev1") out.media_codec = "H.265 / HEVC";
                else if (fourcc == "av01") out.media_codec = "AV1";
                else if (fourcc == "vp09") out.media_codec = "VP9";
                else if (fourcc == "mp4a") {
                    if (out.media_codec.empty()) out.media_codec = "AAC Audio";
                } else if (out.media_codec.empty()) {
                    out.media_codec = fourcc;
                }
            }
        }
        pos += static_cast<size_t>(box_sz);
    }

    // Fallback fourcc scan in case moov is truncated beyond initial read window
    if (out.media_codec.empty() && len >= 16) {
        const struct { const char tag[5]; const char* label; } kCodecs[] = {
            {"avc1", "H.264 / AVC"},
            {"hvc1", "H.265 / HEVC"},
            {"hev1", "H.265 / HEVC"},
            {"av01", "AV1"},
            {"vp09", "VP9"},
            {"vp08", "VP8"},
            {"Opus", "Opus"},
            {"fLaC", "FLAC"},
            {"mp4a", "AAC"}
        };
        for (size_t i = 0; i + 4 <= len; ++i) {
            for (const auto& kc : kCodecs) {
                if (std::memcmp(buf + i, kc.tag, 4) == 0) {
                    out.media_codec = kc.label;
                    return;
                }
            }
        }
    }
}

} // namespace

bool PreviewInspector::is_known_text_like_extension(std::string_view ext_lower) noexcept {
    static const std::unordered_set<std::string> kTextExts = {
        ".lrc", ".srt", ".vtt", ".ass", ".ssa", ".sub",
        ".txt", ".md", ".markdown", ".rst", ".log", ".ini", ".cfg", ".conf", ".toml", ".yaml", ".yml",
        ".json", ".jsonc", ".xml", ".svg", ".html", ".htm", ".css", ".scss",
        ".c", ".h", ".cpp", ".hpp", ".cc", ".cxx", ".cs", ".rs", ".go", ".py", ".js", ".ts", ".tsx", ".jsx",
        ".java", ".kt", ".swift", ".sh", ".ps1", ".bat", ".cmd", ".cmake", ".sql", ".gitignore", ".editorconfig", ".csv", ".tsv"
    };
    return kTextExts.count(std::string(ext_lower)) > 0;
}

std::pair<std::string, std::string> PreviewInspector::decode_text_buffer(const uint8_t* bytes, size_t len) {
    if (len == 0 || !bytes) return {"UTF-8", ""};

    // UTF-8 BOM
    if (len >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        return {"UTF-8 (BOM)", sanitize_or_transcode_utf8(bytes + 3, len - 3, nullptr)};
    }

    // UTF-16 LE BOM (handles odd byte lengths & unpaired surrogates without UB/crash!)
    if (len >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
        std::string out;
        out.reserve(len);
        size_t i = 2;
        while (i + 1 < len) {
            const uint16_t w1 = static_cast<uint16_t>(bytes[i] | (static_cast<uint16_t>(bytes[i + 1]) << 8));
            i += 2;
            if (w1 >= 0xD800u && w1 <= 0xDBFFu) {
                if (i + 1 < len) {
                    const uint16_t w2 = static_cast<uint16_t>(bytes[i] | (static_cast<uint16_t>(bytes[i + 1]) << 8));
                    if (w2 >= 0xDC00u && w2 <= 0xDFFFu) {
                        i += 2;
                        const uint32_t cp = 0x10000u + (((w1 - 0xD800u) << 10) | (w2 - 0xDC00u));
                        append_utf8_codepoint(out, cp);
                        continue;
                    }
                }
                append_utf8_codepoint(out, 0xFFFDu);
            } else if (w1 >= 0xDC00u && w1 <= 0xDFFFu) {
                append_utf8_codepoint(out, 0xFFFDu);
            } else {
                append_utf8_codepoint(out, w1);
            }
        }
        if (i < len) {
            // Trailing odd byte on malformed UTF-16 stream
            append_utf8_codepoint(out, 0xFFFDu);
        }
        return {"UTF-16 LE", std::move(out)};
    }

    // UTF-16 BE BOM
    if (len >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
        std::string out;
        out.reserve(len);
        size_t i = 2;
        while (i + 1 < len) {
            const uint16_t w1 = static_cast<uint16_t>((static_cast<uint16_t>(bytes[i]) << 8) | bytes[i + 1]);
            i += 2;
            if (w1 >= 0xD800u && w1 <= 0xDFFFu) {
                append_utf8_codepoint(out, 0xFFFDu);
            } else {
                append_utf8_codepoint(out, w1);
            }
        }
        if (i < len) append_utf8_codepoint(out, 0xFFFDu);
        return {"UTF-16 BE", std::move(out)};
    }

    // Heuristic BOM-less UTF-16 LE detection (alternating zero high bytes)
    if (len >= 8) {
        size_t even_nonzero = 0, odd_zero = 0;
        const size_t probe = std::min<size_t>(len & ~size_t(1), 128);
        for (size_t i = 0; i < probe; i += 2) {
            if (bytes[i] != 0) ++even_nonzero;
            if (bytes[i + 1] == 0) ++odd_zero;
        }
        if (probe >= 8 && even_nonzero >= (probe / 4) && odd_zero >= (probe * 3 / 8)) {
            std::string out;
            out.reserve(len);
            for (size_t i = 0; i + 1 < len; i += 2) {
                const uint16_t w1 = static_cast<uint16_t>(bytes[i] | (static_cast<uint16_t>(bytes[i + 1]) << 8));
                append_utf8_codepoint(out, (w1 >= 0xD800u && w1 <= 0xDFFFu) ? 0xFFFDu : w1);
            }
            return {"UTF-16 LE (Heuristic)", std::move(out)};
        }
    }

    // Check binary NULs
    size_t nul_count = 0;
    for (size_t i = 0; i < std::min<size_t>(len, 512); ++i) {
        if (bytes[i] == 0) ++nul_count;
    }
    if (nul_count > 4) {
        return {"BINARY", ""};
    }

    bool fallback = false;
    std::string clean = sanitize_or_transcode_utf8(bytes, len, &fallback);
    return {fallback ? "ANSI / Latin-1" : "UTF-8", std::move(clean)};
}

std::vector<LrcTimestampLine> PreviewInspector::parse_lrc_lyrics(std::string_view utf8_text) {
    std::vector<LrcTimestampLine> out;
    size_t pos = 0;
    while (pos < utf8_text.size() && out.size() < 2000) {
        const size_t eol = utf8_text.find('\n', pos);
        std::string_view line = (eol == std::string_view::npos)
            ? utf8_text.substr(pos)
            : utf8_text.substr(pos, eol - pos);
        pos = (eol == std::string_view::npos) ? utf8_text.size() : (eol + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);

        // Match [mm:ss.xx] or [mm:ss]
        if (line.size() >= 6 && line.front() == '[') {
            const size_t rb = line.find(']');
            if (rb != std::string_view::npos && rb <= 12) {
                const std::string tag(line.substr(1, rb - 1));
                int mm = 0, ss = 0, cs = 0;
                if (std::sscanf(tag.c_str(), "%d:%d.%d", &mm, &ss, &cs) >= 2 && mm >= 0 && ss >= 0) {
                    const int64_t ms = int64_t(mm) * 60000 + int64_t(ss) * 1000 + int64_t(cs) * (cs < 100 ? 10 : 1);
                    std::string_view lyric = line.substr(rb + 1);
                    while (!lyric.empty() && lyric.front() == ' ') lyric.remove_prefix(1);
                    out.push_back({ms, std::string(lyric)});
                }
            }
        }
    }
    return out;
}

namespace {
void split_text_lines(PreviewData& out) {
    out.text_lines.clear();
    if (out.text_body.empty()) return;
    const std::string& b = out.text_body;
    size_t pos = 0;
    while (pos <= b.size()) {
        const size_t nl = b.find('\n', pos);
        std::string line = (nl == std::string::npos) ? b.substr(pos) : b.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.text_lines.push_back(std::move(line));
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
}

void build_folder_tree_lines(const std::filesystem::path& path, PreviewData& out) {
    struct Ent { std::string name; bool is_dir; uint64_t size; };
    const auto sort_ents = [](std::vector<Ent>& v) {
        std::sort(v.begin(), v.end(), [](const Ent& a, const Ent& b) {
            if (a.is_dir != b.is_dir) return a.is_dir;
            return UnicodeText::natural_compare_ci(a.name, b.name) < 0;
        });
    };
    auto enum_dir = [&](const std::filesystem::path& dir, std::vector<Ent>& dst) {
        std::error_code ec2;
        for (const auto& entry : std::filesystem::directory_iterator(dir, std::filesystem::directory_options::skip_permission_denied, ec2)) {
            Ent e;
            e.name   = PathUtils::to_utf8(entry.path().filename());
            e.is_dir = entry.is_directory(ec2);
            e.size   = e.is_dir ? 0 : static_cast<uint64_t>(entry.file_size(ec2));
            dst.push_back(std::move(e));
        }
        sort_ents(dst);
    };

    const size_t kMaxLines = 80;
    std::vector<Ent> top;
    enum_dir(path, top);
    if (top.empty()) {
        out.archive_entries.push_back("(empty folder)");
        return;
    }
    size_t shown = 0;
    for (const auto& e : top) {
        if (shown >= kMaxLines) {
            out.archive_entries.push_back("…");
            break;
        }
        if (e.is_dir) {
            out.archive_entries.push_back("[dir] " + e.name + "/");
            ++shown;
            std::vector<Ent> kids;
            enum_dir(path / PathUtils::from_utf8(e.name), kids);
            size_t cshown = 0;
            for (const auto& k : kids) {
                if (cshown >= 6 || shown >= kMaxLines) break;
                if (k.is_dir) out.archive_entries.push_back("       [dir] " + k.name + "/");
                else          out.archive_entries.push_back("       " + k.name + "  (" + FileEntry::format_bytes(k.size) + ")");
                ++cshown; ++shown;
            }
            if (kids.size() > cshown) {
                out.archive_entries.push_back("       … +" + std::to_string(kids.size() - cshown) + " more");
                ++shown;
            }
        } else {
            out.archive_entries.push_back(e.name + "  (" + FileEntry::format_bytes(e.size) + ")");
            ++shown;
        }
    }
}
} // namespace

PreviewData PreviewInspector::inspect_path(const std::filesystem::path& path, size_t max_text_bytes) {
    PreviewData out;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return out;

    const std::string full_u8 = PathUtils::to_utf8(path);
    out.title = PathUtils::to_utf8(path.filename());
    if (out.title.empty()) out.title = full_u8;

    if (std::filesystem::is_directory(path, ec)) {
        out.type = PreviewType::Folder;
        out.subtitle = "File Folder";
        size_t budget = 4000;
        for (const auto& entry : std::filesystem::directory_iterator(path, ec)) {
            if (budget-- == 0) break;
            if (entry.is_directory(ec)) {
                ++out.folder_dirs;
            } else {
                ++out.folder_files;
                out.total_bytes += entry.file_size(ec);
            }
        }
        out.metadata_kv.push_back({"Folders", std::to_string(out.folder_dirs)});
        out.metadata_kv.push_back({"Files", std::to_string(out.folder_files)});
        out.metadata_kv.push_back({"Immediate Size", FileEntry::format_bytes(out.total_bytes)});
        build_folder_tree_lines(path, out);   // §16 (v0.0.6): Quick View shows the tree inside the folder
        return out;
    }

    const uint64_t fsize = std::filesystem::file_size(path, ec);
    out.total_bytes = ec ? 0 : fsize;
    const std::string ext = PathUtils::extension_lower(full_u8);
    out.subtitle = FileEntry::classify_type(ext, false) + " | " + FileEntry::format_bytes(out.total_bytes);

    // 1. MANDATORY §0.3 RULE: `.lrc` and all text-like files are ALWAYS read directly as bytes in-process
    //    and NEVER handed to any registered shell extension!
    if (ext == ".lrc") {
        std::ifstream ifs(path, std::ios::binary);
        const size_t cap = static_cast<size_t>(std::min<uint64_t>(max_text_bytes, out.total_bytes));
        std::vector<uint8_t> buf(cap);
        if (ifs && cap > 0) {
            ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(cap));
            buf.resize(static_cast<size_t>(ifs.gcount()));
        }
        auto [enc, decoded] = decode_text_buffer(buf.data(), buf.size());
        if (enc == "BINARY") {
            out.type = PreviewType::BinarySummary;
            out.encoding_label = "Malformed / Binary .lrc";
            out.text_body = "(Cannot preview binary or corrupted .lrc file safely)";
            out.metadata_kv.push_back({"Status", "Cannot preview (binary bytes)"});
            out.metadata_kv.push_back({"Size", FileEntry::format_bytes(out.total_bytes)});
            return out;
        }
        out.type = PreviewType::LyricsLrc;
        out.encoding_label = enc;
        out.lrc_lines = parse_lrc_lyrics(decoded);
        out.text_body = std::move(decoded);
        split_text_lines(out);
        out.metadata_kv.push_back({"Format", "Synchronized Lyrics (.lrc)"});
        out.metadata_kv.push_back({"Encoding", out.encoding_label});
        out.metadata_kv.push_back({"Synced Lines", std::to_string(out.lrc_lines.size())});
        if (out.total_bytes > max_text_bytes) {
            out.metadata_kv.push_back({"Preview Cap", "First " + FileEntry::format_bytes(max_text_bytes)});
        }
        return out;
    }

    // 1.5 Archives (zip/7z/tar/rar): TOC listing + pointer to the in-app virtual folder browser
    if (core::archive::ArchiveVirtualFs::is_archive_file_path(full_u8)) {
        std::vector<core::archive::RawArchiveItem> items;
        std::string notice;
        const bool ok = core::archive::ArchiveVirtualFs::read_toc(path, items, &notice);
        out.type = PreviewType::Archive;
        const char* fmt = "Archive";
        switch (core::archive::ArchiveVirtualFs::detect_format(full_u8)) {
            case core::archive::ArchiveFormat::Zip:      fmt = "ZIP Archive"; break;
            case core::archive::ArchiveFormat::SevenZip: fmt = "7-Zip Archive"; break;
            case core::archive::ArchiveFormat::Tar:      fmt = "TAR Archive"; break;
            case core::archive::ArchiveFormat::TarGz:    fmt = "TAR.GZ Archive"; break;
            case core::archive::ArchiveFormat::Rar:      fmt = "RAR Archive"; break;
            default: break;
        }
        size_t files = 0;
        uint64_t uncompressed = 0;
        if (ok) {
            for (const auto& it : items) {
                if (!it.is_dir) ++files;
                uncompressed += it.uncompressed_bytes;
            }
            for (size_t i = 0; i < items.size() && out.archive_entries.size() < 40; ++i) {
                const auto& it = items[i];
                out.archive_entries.push_back((it.is_dir ? std::string("[dir]  ") : std::string()) + it.inner_path);
            }
            if (items.size() > out.archive_entries.size()) {
                out.archive_entries.push_back("... and " + std::to_string(items.size() - out.archive_entries.size()) + " more entries");
            }
        }
        out.metadata_kv.push_back({"Format", fmt});
        if (ok) {
            out.metadata_kv.push_back({"Entries", std::to_string(items.size())});
            out.metadata_kv.push_back({"Uncompressed", FileEntry::format_bytes(uncompressed)});
        } else {
            out.metadata_kv.push_back({"Notice", notice.empty() ? std::string("Could not list archive contents") : notice});
        }
        out.metadata_kv.push_back({"Hint", "Double-click to browse inside expstrap"});
        out.text_body.clear();
        return out;
    }

    // 1.6 Programs & shortcuts: PE version info (Windows) shown as "app info" instead of a hex dump
    if (ext == ".exe" || ext == ".dll" || ext == ".msi" || ext == ".lnk") {
        out.type = PreviewType::BinarySummary;
        out.subtitle = FileEntry::classify_type(ext, false) + " | " + FileEntry::format_bytes(out.total_bytes);
#if defined(_WIN32)
        const std::wstring wfull = [](const std::filesystem::path& p) { return p.wstring(); }(path);
        DWORD dummy = 0;
        const DWORD size = GetFileVersionInfoSizeW(wfull.c_str(), &dummy);
        if (size > 0) {
            std::vector<uint8_t> vbuf(size);
            if (GetFileVersionInfoW(wfull.c_str(), 0, size, vbuf.data())) {
                VS_FIXEDFILEINFO* ffi = nullptr;
                UINT ffi_len = 0;
                if (VerQueryValueW(vbuf.data(), L"\\", reinterpret_cast<void**>(&ffi), &ffi_len) && ffi) {
                    char verbuf[64];
                    std::snprintf(verbuf, sizeof(verbuf), "%u.%u.%u.%u",
                                  static_cast<unsigned>(HIWORD(ffi->dwFileVersionMS)),
                                  static_cast<unsigned>(LOWORD(ffi->dwFileVersionMS)),
                                  static_cast<unsigned>(HIWORD(ffi->dwFileVersionLS)),
                                  static_cast<unsigned>(LOWORD(ffi->dwFileVersionLS)));
                    out.metadata_kv.push_back({"File Version", verbuf});
                }
                struct LangCp { WORD language; WORD codepage; };
                LangCp* langs = nullptr;
                UINT langs_len = 0;
                if (VerQueryValueW(vbuf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&langs), &langs_len) && langs && langs_len > 0) {
                    wchar_t subblock[80];
                    const wchar_t* keys[] = {L"FileDescription", L"ProductName", L"CompanyName", L"LegalCopyright", L"FileVersion"};
                    const char* names[] = {"Description", "Product", "Company", "Copyright", "Version"};
                    for (size_t ki = 0; ki < std::size(keys); ++ki) {
                        std::swprintf(subblock, std::size(subblock), L"\\StringFileInfo\\%04x%04x\\%ls", langs[0].language, langs[0].codepage, keys[ki]);
                        wchar_t* value = nullptr;
                        UINT value_len = 0;
                        if (VerQueryValueW(vbuf.data(), subblock, reinterpret_cast<void**>(&value), &value_len) && value && value_len > 0) {
                            std::string u8;
                            const int len = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
                            if (len > 1) {
                                u8.resize(static_cast<size_t>(len - 1));
                                WideCharToMultiByte(CP_UTF8, 0, value, -1, u8.data(), len - 1, nullptr, nullptr);
                                out.metadata_kv.push_back({names[ki], u8});
                            }
                        }
                    }
                }
            }
        }
#endif
        out.metadata_kv.push_back({"Type", ext == ".lnk" ? "Shortcut" : "Application"});
        out.metadata_kv.push_back({"Size", FileEntry::format_bytes(out.total_bytes)});
        out.metadata_kv.push_back({"Location", full_u8});
        return out;
    }

    // 2. Images
    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif" ||
        ext == ".webp" || ext == ".bmp" || ext == ".ico" || ext == ".tiff") {
        out.type = PreviewType::Image;
        out.image_path = full_u8;
        std::ifstream ifs(path, std::ios::binary);
        uint8_t hdr[32]{};
        ifs.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
        const auto got = ifs.gcount();
        if (got >= 24 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' && hdr[3] == 'G') {
            const uint32_t w = read_be32(hdr + 16);
            const uint32_t h = read_be32(hdr + 20);
            out.video_width = w;
            out.video_height = h;
            out.metadata_kv.push_back({"Dimensions", std::to_string(w) + " x " + std::to_string(h) + " px"});
        } else if (got >= 10 && std::memcmp(hdr, "GIF8", 4) == 0) {
            const uint32_t w = uint32_t(hdr[6]) | (uint32_t(hdr[7]) << 8);
            const uint32_t h = uint32_t(hdr[8]) | (uint32_t(hdr[9]) << 8);
            out.video_width = w;
            out.video_height = h;
            out.metadata_kv.push_back({"Dimensions", std::to_string(w) + " x " + std::to_string(h) + " px (GIF)"});
        }
        out.metadata_kv.push_back({"File Size", FileEntry::format_bytes(out.total_bytes)});
        return out;
    }

    // 3. Audio / Video (pure bounded header parser — NEVER touches broken DirectShow/MediaFoundation shell codecs in-process)
    const bool is_video_ext = (ext == ".mp4" || ext == ".mkv" || ext == ".webm" || ext == ".avi" || ext == ".mov" || ext == ".wmv" || ext == ".m4v");
    const bool is_audio_ext = (ext == ".mp3" || ext == ".wav" || ext == ".flac" || ext == ".ogg" || ext == ".m4a" || ext == ".aac" || ext == ".opus" || ext == ".wma");
    if (is_video_ext || is_audio_ext) {
        out.type = is_video_ext ? PreviewType::Video : PreviewType::Audio;
        if (is_video_ext) {
            out.image_path = full_u8; // Out-of-proc `expstrap-thumbsvc.exe` decodes video poster frame!
        }
        out.metadata_kv.push_back({"Container", ext.substr(1)});
        out.metadata_kv.push_back({"Size", FileEntry::format_bytes(out.total_bytes)});

        std::ifstream ifs(path, std::ios::binary);
        const size_t sniff_cap = static_cast<size_t>(std::min<uint64_t>(64 * 1024, out.total_bytes));
        std::vector<uint8_t> hdr(sniff_cap);
        if (ifs && sniff_cap > 0) {
            ifs.read(reinterpret_cast<char*>(hdr.data()), static_cast<std::streamsize>(sniff_cap));
            hdr.resize(static_cast<size_t>(ifs.gcount()));
        }

        if (hdr.size() >= 44 && std::memcmp(hdr.data(), "RIFF", 4) == 0 && std::memcmp(hdr.data() + 8, "WAVE", 4) == 0) {
            const uint16_t channels = uint16_t(hdr[22] | (hdr[23] << 8));
            const uint32_t sample_rate = uint32_t(hdr[24]) | (uint32_t(hdr[25]) << 8) |
                                         (uint32_t(hdr[26]) << 16) | (uint32_t(hdr[27]) << 24);
            const uint16_t bits = uint16_t(hdr[34] | (hdr[35] << 8));
            out.media_codec = std::to_string(bits) + "-bit PCM";
            if (sample_rate > 0 && channels > 0 && bits >= 8 && out.total_bytes > 44) {
                const double bytes_per_sec = static_cast<double>(sample_rate) * channels * (bits / 8.0);
                if (bytes_per_sec > 0.0) out.duration_sec = static_cast<double>(out.total_bytes - 44) / bytes_per_sec;
            }
            out.metadata_kv.push_back({"Codec", out.media_codec});
            out.metadata_kv.push_back({"Channels", std::to_string(channels)});
            out.metadata_kv.push_back({"Sample Rate", std::to_string(sample_rate) + " Hz"});
        } else if (hdr.size() >= 4 && std::memcmp(hdr.data(), "fLaC", 4) == 0) {
            out.media_codec = "FLAC Lossless";
            out.metadata_kv.push_back({"Codec", out.media_codec});
        } else if (hdr.size() >= 4 && std::memcmp(hdr.data(), "OggS", 4) == 0) {
            out.media_codec = "Ogg Container";
            out.metadata_kv.push_back({"Codec", out.media_codec});
        } else if (hdr.size() >= 10 && std::memcmp(hdr.data(), "ID3", 3) == 0) {
            out.media_codec = "MP3 / ID3v2." + std::to_string(hdr[3]);
            out.metadata_kv.push_back({"Codec", out.media_codec});
        } else if (hdr.size() >= 4 && std::memcmp(hdr.data(), "\x1A\x45\xDF\xA3", 4) == 0) {
            out.media_codec = (ext == ".webm") ? "WebM / Matroska" : "Matroska (MKV)";
            out.metadata_kv.push_back({"Codec", out.media_codec});
        } else if (hdr.size() >= 12 && std::memcmp(hdr.data(), "RIFF", 4) == 0 && std::memcmp(hdr.data() + 8, "AVI ", 4) == 0) {
            out.media_codec = "AVI Container";
            out.metadata_kv.push_back({"Codec", out.media_codec});
        } else if (hdr.size() >= 12 && std::memcmp(hdr.data() + 4, "ftyp", 4) == 0) {
            sniff_mp4_boxes(hdr.data(), hdr.size(), out);
            if (!out.media_codec.empty()) {
                out.metadata_kv.push_back({"Codec", out.media_codec});
            } else {
                out.metadata_kv.push_back({"Codec", is_video_ext ? "ISO-BMFF Video Stream" : "AAC / ALAC Audio"});
            }
            if (out.video_width > 0 && out.video_height > 0) {
                out.metadata_kv.push_back({"Resolution", std::to_string(out.video_width) + " x " + std::to_string(out.video_height)});
            }
            if (out.duration_sec > 0.01) {
                char dbuf[32];
                std::snprintf(dbuf, sizeof(dbuf), "%.1f s", out.duration_sec);
                out.metadata_kv.push_back({"Duration", dbuf});
            }
        } else {
            out.metadata_kv.push_back({"Codec", "Unrecognized / Damaged Media Header (Safe Fallback)"});
        }

        // CRITICAL §1.1 FIX: NEVER populate `audio_waveform` for video files!
        // Videos ALWAYS render video frames/player, NEVER an audio-only waveform diagram.
        if (is_audio_ext) {
            out.audio_waveform.assign(48, 0.15f);
            if (hdr.size() > 64) {
                const size_t payload_start = 44;
                const size_t span = hdr.size() - payload_start;
                for (size_t b = 0; b < 48; ++b) {
                    const size_t s0 = payload_start + (b * span) / 48;
                    const size_t s1 = std::min(hdr.size(), payload_start + ((b + 1) * span) / 48);
                    float accum = 0.0f;
                    size_t cnt = 0;
                    for (size_t k = s0; k < s1; ++k) {
                        const float centered = std::fabs(static_cast<float>(int(hdr[k]) - 128)) / 128.0f;
                        accum += centered;
                        ++cnt;
                    }
                    out.audio_waveform[b] = std::clamp(cnt ? (accum / static_cast<float>(cnt)) * 1.45f : 0.2f, 0.08f, 1.0f);
                }
            }
        }
        return out;
    }

    // 4. Font specimen preview (`.ttf`, `.otf`, `.woff`, `.woff2`) per §4.21
    if (ext == ".ttf" || ext == ".otf" || ext == ".woff" || ext == ".woff2") {
        out.type = PreviewType::Font;
        out.image_path = full_u8;
        out.text_body = "The quick brown fox jumps over the lazy dog.\n"
                        "0123456789  !@#$%^&*()_+-=[]{}|;':\",./<>?\n"
                        "\xD0\xA1\xD1\x8A\xD0\xB5\xD1\x88\xD1\x8C \xD0\xB5\xD1\x89\xD1\x91 \xD1\x8D\xD1\x82\xD0\xB8\xD1\x85 \xD0\xBC\xD1\x8F\xD0\xB3\xD0\xBA\xD0\xB8\xD1\x85 \xD1\x84\xD1\x80\xD0\xB0\xD0\xBD\xD1\x86\xD1\x83\xD0\xB7\xD1\x81\xD0\xBA\xD0\xB8\xD1\x85 \xD0\xB1\xD1\x83\xD0\xBB\xD0\xBE\xD0\xBA.";
        out.metadata_kv.push_back({"Format", ext.substr(1)});
        out.metadata_kv.push_back({"Size", FileEntry::format_bytes(out.total_bytes)});
        return out;
    }

    // 4. PDF quick header inspection (full page rasterization runs strictly in expstrap-thumbsvc.exe)
    if (ext == ".pdf") {
        out.type = PreviewType::Pdf;
        std::ifstream ifs(path, std::ios::binary);
        char phdr[16]{};
        ifs.read(phdr, 15);
        std::string ver = ( std::memcmp(phdr, "%PDF-", 5) == 0 ) ? std::string(phdr, 8) : "PDF Document";
        out.metadata_kv.push_back({"Document", ver});
        out.metadata_kv.push_back({"Size", FileEntry::format_bytes(out.total_bytes)});
        out.metadata_kv.push_back({"Isolation", "Rendered via expstrap-thumbsvc.exe"});
        return out;
    }

    // 5. Known text or general text heuristic
    std::ifstream ifs(path, std::ios::binary);
    if (ifs) {
        const size_t read_len = static_cast<size_t>(std::min<uint64_t>(max_text_bytes, out.total_bytes));
        std::vector<uint8_t> buf(read_len);
        if (!buf.empty()) {
            ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
            buf.resize(static_cast<size_t>(ifs.gcount()));
        }
        auto [enc, decoded] = decode_text_buffer(buf.data(), buf.size());
        if (enc != "BINARY" || is_known_text_like_extension(ext)) {
            if (enc == "BINARY") {
                out.type = PreviewType::BinarySummary;
                out.metadata_kv.push_back({"Notice", "Binary bytes inside text extension — shell extension bypassed"});
                return out;
            }
            out.type = PreviewType::Text;
            out.encoding_label = enc;
            out.text_body = std::move(decoded);
            split_text_lines(out);
            out.metadata_kv.push_back({"Encoding", out.encoding_label});
            out.metadata_kv.push_back({"Size", FileEntry::format_bytes(out.total_bytes)});
            return out;
        }
    }

    out.type = PreviewType::BinarySummary;
    out.metadata_kv.push_back({"Size", FileEntry::format_bytes(out.total_bytes)});
    out.metadata_kv.push_back({"Extension", ext.empty() ? "(none)" : ext});
    return out;
}

} // namespace expstrap::core
