#pragma once
/// @file PreviewDetector.hpp
/// @brief Encoding detection, text preview truncation, folder summary, and basic media metadata sniffer.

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
    AudioVideo,
    Folder,
    PluginCustom,
    BinarySummary
};

struct PreviewData {
    PreviewType type = PreviewType::None;
    std::string title;
    std::string subtitle;
    std::string encoding_label;
    std::string text_body;
    std::string image_path;
    uint64_t folder_files = 0;
    uint64_t folder_dirs  = 0;
    uint64_t total_bytes  = 0;
    std::vector<std::pair<std::string, std::string>> metadata_kv;
};

class PreviewInspector {
public:
    static PreviewData inspect_path(const std::filesystem::path& path, size_t max_text_bytes = 16 * 1024);
    static std::pair<std::string, std::string> decode_text_buffer(const uint8_t* bytes, size_t len);
};

} // namespace expstrap::core
