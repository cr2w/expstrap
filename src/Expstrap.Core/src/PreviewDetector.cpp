#include "Expstrap/Core/PreviewDetector.hpp"
#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <cstdio>
#include <cstring>
#include <fstream>

namespace expstrap::core {

std::pair<std::string, std::string> PreviewInspector::decode_text_buffer(const uint8_t* bytes, size_t len) {
    if (len == 0 || !bytes) return {"UTF-8", ""};

    // UTF-8 BOM
    if (len >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        return {"UTF-8 (BOM)", std::string(reinterpret_cast<const char*>(bytes + 3), len - 3)};
    }
    // UTF-16 LE BOM
    if (len >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
        std::string out;
        out.reserve(len / 2);
        for (size_t i = 2; i + 1 < len; i += 2) {
            const uint16_t ch = static_cast<uint16_t>(bytes[i] | (static_cast<uint16_t>(bytes[i + 1]) << 8));
            if (ch == 0) continue;
            if (ch < 0x80u) out.push_back(static_cast<char>(ch));
            else if (ch < 0x800u) {
                out.push_back(static_cast<char>(0xC0u | (ch >> 6)));
                out.push_back(static_cast<char>(0x80u | (ch & 0x3Fu)));
            } else {
                out.push_back(static_cast<char>(0xE0u | (ch >> 12)));
                out.push_back(static_cast<char>(0x80u | ((ch >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (ch & 0x3Fu)));
            }
        }
        return {"UTF-16 LE", std::move(out)};
    }
    // UTF-16 BE BOM
    if (len >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
        std::string out;
        out.reserve(len / 2);
        for (size_t i = 2; i + 1 < len; i += 2) {
            const uint16_t ch = static_cast<uint16_t>((static_cast<uint16_t>(bytes[i]) << 8) | bytes[i + 1]);
            if (ch < 0x80u) out.push_back(static_cast<char>(ch));
            else out.push_back('?');
        }
        return {"UTF-16 BE", std::move(out)};
    }

    // Check binary NULs
    size_t nul_count = 0;
    for (size_t i = 0; i < std::min<size_t>(len, 512); ++i) {
        if (bytes[i] == 0) ++nul_count;
    }
    if (nul_count > 2) {
        return {"BINARY", ""};
    }

    return {"UTF-8", std::string(reinterpret_cast<const char*>(bytes), len)};
}

PreviewData PreviewInspector::inspect_path(const std::filesystem::path& path, size_t max_text_bytes) {
    PreviewData out;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return out;

    out.title = path.filename().string();
    if (out.title.empty()) out.title = path.string();

    if (std::filesystem::is_directory(path, ec)) {
        out.type = PreviewType::Folder;
        out.subtitle = "File Folder";
        size_t budget = 4000; // cap sync scan items so preview stays instant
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
        return out;
    }

    const uint64_t fsize = std::filesystem::file_size(path, ec);
    out.total_bytes = ec ? 0 : fsize;
    const std::string ext = PathUtils::extension_lower(path.string());
    out.subtitle = FileEntry::classify_type(ext, false) + " • " + FileEntry::format_bytes(out.total_bytes);

    if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif" ||
        ext == ".webp" || ext == ".svg" || ext == ".bmp" || ext == ".ico" || ext == ".tiff") {
        out.type = PreviewType::Image;
        out.image_path = path.string();
        // Sniff PNG dimensions if PNG
        std::ifstream ifs(path, std::ios::binary);
        uint8_t hdr[24]{};
        ifs.read(reinterpret_cast<char*>(hdr), 24);
        if (ifs.gcount() >= 24 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' && hdr[3] == 'G') {
            const uint32_t w = (uint32_t(hdr[16]) << 24) | (uint32_t(hdr[17]) << 16) | (uint32_t(hdr[18]) << 8) | hdr[19];
            const uint32_t h = (uint32_t(hdr[20]) << 24) | (uint32_t(hdr[21]) << 16) | (uint32_t(hdr[22]) << 8) | hdr[23];
            out.metadata_kv.push_back({"Dimensions", std::to_string(w) + " x " + std::to_string(h) + " px"});
        }
        out.metadata_kv.push_back({"File Size", FileEntry::format_bytes(out.total_bytes)});
        return out;
    }

    if (ext == ".mp3" || ext == ".wav" || ext == ".flac" || ext == ".ogg" ||
        ext == ".mp4" || ext == ".mkv" || ext == ".webm" || ext == ".avi") {
        out.type = PreviewType::AudioVideo;
        out.metadata_kv.push_back({"Container", ext.substr(1)});
        out.metadata_kv.push_back({"Size", FileEntry::format_bytes(out.total_bytes)});

        // Basic WAV RIFF / ID3v2 / MP4 ftyp header sniffer
        std::ifstream ifs(path, std::ios::binary);
        uint8_t hdr[128]{};
        ifs.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
        const auto got = ifs.gcount();
        if (got >= 44 && std::memcmp(hdr, "RIFF", 4) == 0 && std::memcmp(hdr + 8, "WAVE", 4) == 0) {
            const uint16_t channels = uint16_t(hdr[22] | (hdr[23] << 8));
            const uint32_t sample_rate = uint32_t(hdr[24]) | (uint32_t(hdr[25]) << 8) |
                                         (uint32_t(hdr[26]) << 16) | (uint32_t(hdr[27]) << 24);
            const uint16_t bits = uint16_t(hdr[34] | (hdr[35] << 8));
            out.metadata_kv.push_back({"Channels", std::to_string(channels)});
            out.metadata_kv.push_back({"Sample Rate", std::to_string(sample_rate) + " Hz"});
            out.metadata_kv.push_back({"Bit Depth", std::to_string(bits) + "-bit PCM"});
        } else if (got >= 10 && std::memcmp(hdr, "ID3", 3) == 0) {
            out.metadata_kv.push_back({"Tag Format", "ID3v2." + std::to_string(hdr[3])});
        } else if (got >= 12 && std::memcmp(hdr + 4, "ftyp", 4) == 0) {
            out.metadata_kv.push_back({"ISO Brand", std::string(reinterpret_cast<const char*>(hdr + 8), 4)});
        }
        return out;
    }

    // Attempt text preview of first max_text_bytes
    std::ifstream ifs(path, std::ios::binary);
    if (ifs) {
        std::vector<uint8_t> buf(std::min<uint64_t>(max_text_bytes, out.total_bytes));
        if (!buf.empty()) {
            ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
            buf.resize(static_cast<size_t>(ifs.gcount()));
        }
        auto [enc, decoded] = decode_text_buffer(buf.data(), buf.size());
        if (enc != "BINARY") {
            out.type = PreviewType::Text;
            out.encoding_label = enc;
            out.text_body = std::move(decoded);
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
