#include "ThumbnailCache.hpp"
#include "WinUtils.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <cstring>
#include <fstream>

#if defined(_WIN32)
  #include <wincodec.h>
  #include <shellapi.h>
#endif

namespace expstrap::shell {

ThumbnailCache::ThumbnailCache(std::filesystem::path portable_cache_dir)
    : cache_dir_(std::move(portable_cache_dir)) {}

void ThumbnailCache::set_cache_dir(std::filesystem::path dir) {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_dir_ = std::move(dir);
}

std::filesystem::path ThumbnailCache::disk_cache_path(std::string_view key) const {
    if (cache_dir_.empty()) return {};
    const std::string digest = core::Sha256::hash_string_hex(key);
    return cache_dir_ / (digest.substr(0, 24) + ".bgra");
}

bool ThumbnailCache::read_disk_entry(const std::filesystem::path& file, RgbaIconBitmap& out) const {
    if (file.empty()) return false;
    std::ifstream ifs(file, std::ios::binary);
    if (!ifs) return false;
    uint32_t magic = 0, w = 0, h = 0;
    ifs.read(reinterpret_cast<char*>(&magic), 4);
    ifs.read(reinterpret_cast<char*>(&w), 4);
    ifs.read(reinterpret_cast<char*>(&h), 4);
    if (!ifs || magic != 0x42475241u || w == 0 || h == 0 || w > 1024 || h > 1024) {
        return false;
    }
    out.width  = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.bgra_pixels.resize(static_cast<size_t>(w * h * 4));
    ifs.read(reinterpret_cast<char*>(out.bgra_pixels.data()), static_cast<std::streamsize>(out.bgra_pixels.size()));
    return static_cast<bool>(ifs);
}

void ThumbnailCache::write_disk_entry(const std::filesystem::path& file, const RgbaIconBitmap& bmp) const {
    if (file.empty() || bmp.width <= 0 || bmp.height <= 0 || bmp.bgra_pixels.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream ofs(file, std::ios::binary);
    if (!ofs) return;
    const uint32_t magic = 0x42475241u;
    const uint32_t w = static_cast<uint32_t>(bmp.width);
    const uint32_t h = static_cast<uint32_t>(bmp.height);
    ofs.write(reinterpret_cast<const char*>(&magic), 4);
    ofs.write(reinterpret_cast<const char*>(&w), 4);
    ofs.write(reinterpret_cast<const char*>(&h), 4);
    ofs.write(reinterpret_cast<const char*>(bmp.bgra_pixels.data()), static_cast<std::streamsize>(bmp.bgra_pixels.size()));
}

bool ThumbnailCache::try_get_cached(std::string_view key, RgbaIconBitmap& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = mem_cache_.find(std::string(key));
    if (it != mem_cache_.end()) {
        out = it->second;
        return true;
    }
    const auto disk = disk_cache_path(key);
    if (read_disk_entry(disk, out)) {
        if (mem_cache_.size() < 512) {
            mem_cache_[std::string(key)] = out;
        }
        return true;
    }
    return false;
}

bool ThumbnailCache::load_image_thumbnail(std::string_view file_path, int max_edge_px, RgbaIconBitmap& out) {
    const std::string key = "thumb:" + std::to_string(max_edge_px) + ":" + std::string(file_path);
    if (try_get_cached(key, out)) return true;

#if defined(_WIN32)
    IWICImagingFactory* factory = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || !factory) {
        return false;
    }

    bool ok = false;
    const std::wstring wpath = win::utf8_to_wide(core::PathUtils::to_extended_long_path(file_path));
    IWICBitmapDecoder* decoder = nullptr;
    if (SUCCEEDED(factory->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder) {
        IWICBitmapFrameDecode* frame = nullptr;
        if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
            UINT src_w = 0, src_h = 0;
            if (SUCCEEDED(frame->GetSize(&src_w, &src_h)) && src_w > 0 && src_h > 0) {
                UINT dst_w = src_w;
                UINT dst_h = src_h;
                const UINT cap = static_cast<UINT>(max_edge_px > 16 ? max_edge_px : 16);
                if (src_w > cap || src_h > cap) {
                    if (src_w >= src_h) {
                        dst_w = cap;
                        dst_h = std::max<UINT>(1, (src_h * cap) / src_w);
                    } else {
                        dst_h = cap;
                        dst_w = std::max<UINT>(1, (src_w * cap) / src_h);
                    }
                }

                IWICBitmapScaler* scaler = nullptr;
                if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler) {
                    if (SUCCEEDED(scaler->Initialize(frame, dst_w, dst_h, WICBitmapInterpolationModeFant))) {
                        IWICFormatConverter* conv = nullptr;
                        if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv) {
                            if (SUCCEEDED(conv->Initialize(scaler, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                                out.width  = static_cast<int>(dst_w);
                                out.height = static_cast<int>(dst_h);
                                out.bgra_pixels.resize(static_cast<size_t>(dst_w * dst_h * 4));
                                if (SUCCEEDED(conv->CopyPixels(nullptr, dst_w * 4, static_cast<UINT>(out.bgra_pixels.size()), out.bgra_pixels.data()))) {
                                    ok = true;
                                }
                            }
                            conv->Release();
                        }
                    }
                    scaler->Release();
                }
            }
            frame->Release();
        }
        decoder->Release();
    }
    factory->Release();

    if (ok) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (mem_cache_.size() > 512) mem_cache_.clear();
        mem_cache_[key] = out;
        write_disk_entry(disk_cache_path(key), out);
    }
    return ok;
#else
    (void)file_path; (void)max_edge_px;
    return false;
#endif
}

bool ThumbnailCache::load_shell_icon(std::string_view path_or_ext, bool is_directory, RgbaIconBitmap& out) {
    const std::string ext = is_directory ? "__folder__" : core::PathUtils::extension_lower(path_or_ext);
    const std::string cache_key = "icon:" + (ext.empty() ? std::string(path_or_ext) : ext);
    if (try_get_cached(cache_key, out)) return true;

#if defined(_WIN32)
    SHFILEINFOW sfi{};
    const DWORD attrs = is_directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    const std::wstring wquery = win::utf8_to_wide(ext.empty() ? path_or_ext : ext);
    if (SHGetFileInfoW(wquery.c_str(), attrs, &sfi, sizeof(sfi),
                       SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES) && sfi.hIcon) {
        ICONINFO ii{};
        bool ok = false;
        if (GetIconInfo(sfi.hIcon, &ii)) {
            BITMAP bm{};
            if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof(bm), &bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
                const int w = bm.bmWidth;
                const int h = std::abs(bm.bmHeight);
                BITMAPINFO bi{};
                bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth       = w;
                bi.bmiHeader.biHeight      = -h;
                bi.bmiHeader.biPlanes      = 1;
                bi.bmiHeader.biBitCount    = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                out.width  = w;
                out.height = h;
                out.bgra_pixels.resize(static_cast<size_t>(w * h * 4));
                HDC hdc = GetDC(nullptr);
                if (GetDIBits(hdc, ii.hbmColor, 0, static_cast<UINT>(h), out.bgra_pixels.data(), &bi, DIB_RGB_COLORS) != 0) {
                    for (size_t i = 0; i < out.bgra_pixels.size(); i += 4) {
                        const uint32_t a = out.bgra_pixels[i + 3];
                        out.bgra_pixels[i + 0] = static_cast<uint8_t>((out.bgra_pixels[i + 0] * a) / 255u);
                        out.bgra_pixels[i + 1] = static_cast<uint8_t>((out.bgra_pixels[i + 1] * a) / 255u);
                        out.bgra_pixels[i + 2] = static_cast<uint8_t>((out.bgra_pixels[i + 2] * a) / 255u);
                    }
                    ok = true;
                }
                ReleaseDC(nullptr, hdc);
            }
            if (ii.hbmColor) DeleteObject(ii.hbmColor);
            if (ii.hbmMask)  DeleteObject(ii.hbmMask);
        }
        DestroyIcon(sfi.hIcon);
        if (ok) {
            std::lock_guard<std::mutex> lock(mutex_);
            mem_cache_[cache_key] = out;
            return true;
        }
    }
#endif
    return false;
}

void ThumbnailCache::clear_memory_cache() {
    std::lock_guard<std::mutex> lock(mutex_);
    mem_cache_.clear();
}

} // namespace expstrap::shell
