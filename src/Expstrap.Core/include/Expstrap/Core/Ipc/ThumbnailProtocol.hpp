#pragma once
/// @file ThumbnailProtocol.hpp
/// @brief Shared framed binary + JSON IPC wire protocol between `expstrap.exe` and the out-of-process
///        sandboxed worker `expstrap-thumbsvc.exe` over a local Win32 Named Pipe (`\\.\pipe\expstrap-thumbsvc-<pid>`).
///
///        Every call touching third-party shell extensions (`IShellItemImageFactory`, `IThumbnailProvider`,
///        `IPreviewHandler`, `SHGetFileInfoW` shell icons, `IContextMenu` native verb enumeration) runs inside
///        `expstrap-thumbsvc.exe`. If a broken `.mp4` codec or `.lrc` shell extension causes `0xC0000005`
///        inside the worker, `expstrap.exe` survives completely unharmed and restarts the worker with
///        exponential backoff (`1s, 2s, 5s, 10s, 30s` cap).

#include "Expstrap/Core/Json.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core::ipc {

constexpr uint32_t kThumbPipeMagic = 0x45585448u; // "EXTH"
constexpr uint32_t kMaxFrameBytes  = 16 * 1024 * 1024;

enum class WorkerOp : uint16_t {
    Ping               = 1,
    ExtractThumbnail   = 2,
    ExtractShellIcon   = 3,
    BuildNativeMenu    = 4,
    RenderPreviewFrame = 5,
    SimulateCrashTest  = 99
};

enum class WorkerStatus : uint16_t {
    Ok              = 0,
    Unsupported     = 1,
    CodecFailed     = 2,
    Timeout         = 3,
    WorkerCrashed   = 4,
    InvalidRequest  = 5
};

#pragma pack(push, 1)
struct FrameHeader {
    uint32_t magic        = kThumbPipeMagic;
    uint16_t op_or_status = 0;
    uint16_t reserved     = 0;
    uint32_t json_bytes   = 0;
    uint32_t blob_bytes   = 0; // optional raw premultiplied BGRA pixel payload (`width * height * 4`)
};
#pragma pack(pop)

struct WorkerFrame {
    uint16_t code = 0;
    JsonValue meta = JsonValue::Object{};
    std::vector<uint8_t> blob;

    std::vector<uint8_t> serialize() const {
        const std::string j = meta.dump(-1);
        FrameHeader hdr{};
        hdr.magic        = kThumbPipeMagic;
        hdr.op_or_status = code;
        hdr.json_bytes   = static_cast<uint32_t>(j.size());
        hdr.blob_bytes   = static_cast<uint32_t>(blob.size());

        std::vector<uint8_t> wire(sizeof(FrameHeader) + j.size() + blob.size());
        std::memcpy(wire.data(), &hdr, sizeof(FrameHeader));
        if (!j.empty()) {
            std::memcpy(wire.data() + sizeof(FrameHeader), j.data(), j.size());
        }
        if (!blob.empty()) {
            std::memcpy(wire.data() + sizeof(FrameHeader) + j.size(), blob.data(), blob.size());
        }
        return wire;
    }

    static bool deserialize(const uint8_t* data, size_t len, WorkerFrame& out) {
        if (!data || len < sizeof(FrameHeader)) return false;
        FrameHeader hdr{};
        std::memcpy(&hdr, data, sizeof(FrameHeader));
        if (hdr.magic != kThumbPipeMagic) return false;
        if (hdr.json_bytes > kMaxFrameBytes || hdr.blob_bytes > kMaxFrameBytes) return false;
        const size_t total = sizeof(FrameHeader) + size_t(hdr.json_bytes) + size_t(hdr.blob_bytes);
        if (len < total) return false;

        out.code = hdr.op_or_status;
        if (hdr.json_bytes > 0) {
            const std::string_view jsv(reinterpret_cast<const char*>(data + sizeof(FrameHeader)), hdr.json_bytes);
            if (!JsonValue::parse(jsv, out.meta)) return false;
        } else {
            out.meta = JsonValue::Object{};
        }
        out.blob.assign(
            data + sizeof(FrameHeader) + hdr.json_bytes,
            data + sizeof(FrameHeader) + hdr.json_bytes + hdr.blob_bytes);
        return true;
    }
};

/// @summary Exponential backoff schedule per §7 (`1s -> 2s -> 5s -> 10s -> 30s` cap).
inline int compute_worker_backoff_ms(uint32_t consecutive_deaths) noexcept {
    switch (consecutive_deaths) {
        case 0:  return 0;
        case 1:  return 1000;
        case 2:  return 2000;
        case 3:  return 5000;
        case 4:  return 10000;
        default: return 30000;
    }
}

} // namespace expstrap::core::ipc
