/// @file ThumbnailServiceMain.cpp
/// @brief Out-of-process shell & codec sandbox worker (`expstrap-thumbsvc.exe`) for expstrap v0.0.2-alpha (§0.3 & §7).
///        Isolates ALL third-party native shell extensions (`IShellItemImageFactory`, `IThumbnailProvider`,
///        `SHGetFileInfoW` icon/overlay handlers, `IContextMenu` / `IContextMenu2` / `IContextMenu3`, and WIC codecs)
///        away from `expstrap.exe` behind a local Win32 Named Pipe (`\\.\pipe\expstrap-thumbsvc-<id>`).
///        If a broken `.mp4` codec or `.lrc` shell extension triggers `0xC0000005` inside this worker,
///        `expstrap.exe` never crashes and cleanly respawns `expstrap-thumbsvc.exe`.

#include "Expstrap/Core/Crash/CrashGuard.hpp"
#include "Expstrap/Core/Ipc/ThumbnailProtocol.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/PreviewDetector.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
  #include <objbase.h>
  #include <shlobj.h>
  #include <shobjidl.h>
  #include <shellapi.h>
  #include <wincodec.h>
#endif

namespace {

using namespace expstrap::core;
using namespace expstrap::core::ipc;

#if defined(_WIN32)

std::wstring to_wide(std::string_view u8) {
    if (u8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), n);
    return w;
}

std::string to_utf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    std::string u(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), u.data(), n, nullptr, nullptr);
    return u;
}

bool hbitmap_to_premultiplied_bgra(HBITMAP hbmp, int& out_w, int& out_h, std::vector<uint8_t>& out_bgra) {
    if (!hbmp) return false;
    BITMAP bm{};
    if (GetObjectW(hbmp, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight == 0) return false;
    const int w = bm.bmWidth;
    const int h = std::abs(bm.bmHeight);
    if (w > 1024 || h > 1024) return false;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = -h;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    out_bgra.resize(static_cast<size_t>(w * h * 4), 0);
    HDC hdc = GetDC(nullptr);
    const int lines = GetDIBits(hdc, hbmp, 0, static_cast<UINT>(h), out_bgra.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    if (lines == 0) return false;

    bool any_alpha = false;
    for (size_t i = 3; i < out_bgra.size(); i += 4) {
        if (out_bgra[i] != 0) { any_alpha = true; break; }
    }
    for (size_t i = 0; i < out_bgra.size(); i += 4) {
        if (!any_alpha) {
            out_bgra[i + 3] = 255;
        } else {
            const uint32_t a = out_bgra[i + 3];
            out_bgra[i + 0] = static_cast<uint8_t>((out_bgra[i + 0] * a) / 255u);
            out_bgra[i + 1] = static_cast<uint8_t>((out_bgra[i + 1] * a) / 255u);
            out_bgra[i + 2] = static_cast<uint8_t>((out_bgra[i + 2] * a) / 255u);
        }
    }
    out_w = w;
    out_h = h;
    return true;
}

bool extract_shell_thumbnail_worker(const std::string& path_u8, int edge_px, int& w_out, int& h_out, std::vector<uint8_t>& bgra_out) {
    // Hard safety rule (§0.3): NEVER touch shell thumbnail extensions for `.lrc` or text files!
    const std::string ext = PathUtils::extension_lower(path_u8);
    if (PreviewInspector::is_known_text_like_extension(ext)) {
        return false;
    }

    const std::wstring wpath = to_wide(PathUtils::normalize_windows_path(path_u8));

    // 1. Try IShellItemImageFactory::GetImage (covers MP4/HEVC/AV1/PDF/Office/Images inside this isolated worker!)
    static const GUID kIID_IShellItemImageFactory = {0xbcc18b79, 0xba16, 0x442f, {0x80, 0xc4, 0x8a, 0x59, 0xc3, 0x0c, 0x46, 0x3b}};
    IShellItemImageFactory* img_fac = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(wpath.c_str(), nullptr, kIID_IShellItemImageFactory, reinterpret_cast<void**>(&img_fac))) && img_fac) {
        HBITMAP hbmp = nullptr;
        const SIZE sz{edge_px, edge_px};
        // SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK = 0x08 | 0x01
        const HRESULT hr = img_fac->GetImage(sz, static_cast<SIIGBF>(0x08 | 0x01), &hbmp);
        img_fac->Release();
        if (SUCCEEDED(hr) && hbmp) {
            const bool ok = hbitmap_to_premultiplied_bgra(hbmp, w_out, h_out, bgra_out);
            DeleteObject(hbmp);
            if (ok) return true;
        }
    }

    // 2. Fallback to WIC bitmap decoder for standard image formats
    IWICImagingFactory* wic = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
        bool ok = false;
        IWICBitmapDecoder* dec = nullptr;
        if (SUCCEEDED(wic->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && dec) {
            IWICBitmapFrameDecode* frm = nullptr;
            if (SUCCEEDED(dec->GetFrame(0, &frm)) && frm) {
                UINT sw = 0, sh = 0;
                if (SUCCEEDED(frm->GetSize(&sw, &sh)) && sw > 0 && sh > 0) {
                    const UINT cap = static_cast<UINT>(std::clamp(edge_px, 16, 512));
                    UINT dw = sw, dh = sh;
                    if (sw > cap || sh > cap) {
                        if (sw >= sh) { dw = cap; dh = std::max<UINT>(1, (sh * cap) / sw); }
                        else          { dh = cap; dw = std::max<UINT>(1, (sw * cap) / sh); }
                    }
                    IWICBitmapScaler* sc = nullptr;
                    if (SUCCEEDED(wic->CreateBitmapScaler(&sc)) && sc) {
                        if (SUCCEEDED(sc->Initialize(frm, dw, dh, WICBitmapInterpolationModeFant))) {
                            IWICFormatConverter* cv = nullptr;
                            if (SUCCEEDED(wic->CreateFormatConverter(&cv)) && cv) {
                                if (SUCCEEDED(cv->Initialize(sc, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                                    w_out = static_cast<int>(dw);
                                    h_out = static_cast<int>(dh);
                                    bgra_out.resize(static_cast<size_t>(dw * dh * 4));
                                    ok = SUCCEEDED(cv->CopyPixels(nullptr, dw * 4, static_cast<UINT>(bgra_out.size()), bgra_out.data()));
                                }
                                cv->Release();
                            }
                        }
                        sc->Release();
                    }
                }
                frm->Release();
            }
            dec->Release();
        }
        wic->Release();
        if (ok) return true;
    }

    return false;
}

bool render_hicon_to_premultiplied_bgra(HICON hicon, int target_px, int& out_w, int& out_h, std::vector<uint8_t>& out_bgra) {
    if (!hicon || target_px <= 0 || target_px > 512) return false;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = target_px;
    bi.bmiHeader.biHeight      = -target_px; // top-down
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screen_dc = GetDC(nullptr);
    HDC mem_dc    = CreateCompatibleDC(screen_dc);
    HBITMAP dib   = CreateDIBSection(screen_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen_dc);
    if (!dib || !bits || !mem_dc) {
        if (dib) DeleteObject(dib);
        if (mem_dc) DeleteDC(mem_dc);
        return false;
    }

    const size_t byte_len = static_cast<size_t>(target_px * target_px * 4);
    std::memset(bits, 0, byte_len);

    HGDIOBJ old_obj = SelectObject(mem_dc, dib);
    const BOOL drawn = DrawIconEx(mem_dc, 0, 0, hicon, target_px, target_px, 0, nullptr, DI_NORMAL);
    GdiFlush();

    bool ok = false;
    if (drawn) {
        out_bgra.assign(static_cast<const uint8_t*>(bits), static_cast<const uint8_t*>(bits) + byte_len);
        bool any_alpha = false;
        bool any_color = false;
        for (size_t i = 0; i < byte_len; i += 4) {
            if (out_bgra[i + 3] != 0) any_alpha = true;
            if (out_bgra[i + 0] != 0 || out_bgra[i + 1] != 0 || out_bgra[i + 2] != 0) any_color = true;
        }

        if (any_alpha) {
            for (size_t i = 0; i < byte_len; i += 4) {
                const uint32_t a = out_bgra[i + 3];
                out_bgra[i + 0] = static_cast<uint8_t>((out_bgra[i + 0] * a) / 255u);
                out_bgra[i + 1] = static_cast<uint8_t>((out_bgra[i + 1] * a) / 255u);
                out_bgra[i + 2] = static_cast<uint8_t>((out_bgra[i + 2] * a) / 255u);
            }
            ok = true;
        } else if (any_color) {
            // Legacy palette / 24-bpp icon without alpha channel: reconstruct transparency from AND mask via white-background diff
            std::vector<uint8_t> white_pass(byte_len, 255);
            std::memset(bits, 0xFF, byte_len);
            if (DrawIconEx(mem_dc, 0, 0, hicon, target_px, target_px, 0, nullptr, DI_NORMAL)) {
                GdiFlush();
                std::memcpy(white_pass.data(), bits, byte_len);
                for (size_t i = 0; i < byte_len; i += 4) {
                    const bool transparent_px =
                        (out_bgra[i + 0] == 0 && out_bgra[i + 1] == 0 && out_bgra[i + 2] == 0 &&
                         white_pass[i + 0] == 255 && white_pass[i + 1] == 255 && white_pass[i + 2] == 255);
                    out_bgra[i + 3] = transparent_px ? 0 : 255;
                }
            } else {
                for (size_t i = 0; i < byte_len; i += 4) out_bgra[i + 3] = 255;
            }
            ok = true;
        }
    }

    SelectObject(mem_dc, old_obj);
    DeleteObject(dib);
    DeleteDC(mem_dc);
    if (ok) {
        out_w = target_px;
        out_h = target_px;
    }
    return ok;
}

bool extract_shell_icon_worker(const std::string& path_or_ext, bool is_dir, bool large_icon, int& w_out, int& h_out, std::vector<uint8_t>& bgra_out, std::string& type_name_out) {
    const int target_px = large_icon ? 48 : 20;
    const DWORD attrs = is_dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    const std::string norm = (path_or_ext.size() >= 2 && path_or_ext[0] != '.')
        ? PathUtils::normalize_windows_path(path_or_ext)
        : path_or_ext;
    const std::wstring wq = to_wide(norm);
    std::error_code ec;
    const bool real_exists = !wq.empty() && wq[0] != L'.' && std::filesystem::exists(std::filesystem::path(wq), ec);

    // 1. Modern Windows 11 high-DPI fluent icon path via IShellItemImageFactory (SIIGBF_ICONONLY) when path exists
    if (real_exists) {
        static const GUID kIID_IShellItemImageFactory = {0xbcc18b79, 0xba16, 0x442f, {0x80, 0xc4, 0x8a, 0x59, 0xc3, 0x0c, 0x46, 0x3b}};
        IShellItemImageFactory* img_fac = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(wq.c_str(), nullptr, kIID_IShellItemImageFactory, reinterpret_cast<void**>(&img_fac))) && img_fac) {
            HBITMAP hbmp = nullptr;
            const SIZE sz{target_px, target_px};
            // SIIGBF_ICONONLY | SIIGBF_RESIZETOFIT = 0x04 | 0x00
            const HRESULT hr = img_fac->GetImage(sz, static_cast<SIIGBF>(0x04), &hbmp);
            img_fac->Release();
            if (SUCCEEDED(hr) && hbmp) {
                const bool ok = hbitmap_to_premultiplied_bgra(hbmp, w_out, h_out, bgra_out);
                DeleteObject(hbmp);
                if (ok) return true;
            }
        }
    }

    // 2. SHGetFileInfoW + DrawIconEx into 32-bit DIB section (handles extension-only queries & overlays cleanly)
    SHFILEINFOW sfi{};
    UINT flags = SHGFI_ICON | SHGFI_TYPENAME | (large_icon ? SHGFI_LARGEICON : SHGFI_SMALLICON);
    if (real_exists) {
        flags |= SHGFI_ADDOVERLAYS; // Real shell overlays (OneDrive sync, shortcut arrow, Git/Tortoise, lock) per §2.5!
    } else {
        flags |= SHGFI_USEFILEATTRIBUTES;
    }

    if (!SHGetFileInfoW(wq.c_str(), attrs, &sfi, sizeof(sfi), flags) || !sfi.hIcon) {
        return false;
    }
    type_name_out = to_utf8(sfi.szTypeName);
    const bool ok = render_hicon_to_premultiplied_bgra(sfi.hIcon, target_px, w_out, h_out, bgra_out);
    DestroyIcon(sfi.hIcon);
    return ok;
}

bool read_exact_pipe(HANDLE hPipe, uint8_t* dst, size_t total) {
    size_t got = 0;
    while (got < total) {
        DWORD chunk = 0;
        if (!ReadFile(hPipe, dst + got, static_cast<DWORD>(total - got), &chunk, nullptr) || chunk == 0) {
            return false;
        }
        got += chunk;
    }
    return true;
}

bool write_exact_pipe(HANDLE hPipe, const uint8_t* src, size_t total) {
    size_t sent = 0;
    while (sent < total) {
        DWORD chunk = 0;
        if (!WriteFile(hPipe, src + sent, static_cast<DWORD>(total - sent), &chunk, nullptr) || chunk == 0) {
            return false;
        }
        sent += chunk;
    }
    FlushFileBuffers(hPipe);
    return true;
}

#endif

WorkerFrame process_request_frame(const WorkerFrame& req) {
    WorkerFrame resp;
    const auto op = static_cast<WorkerOp>(req.code);

    if (op == WorkerOp::Ping) {
        resp.code = static_cast<uint16_t>(WorkerStatus::Ok);
        resp.meta["service"] = "expstrap-thumbsvc";
        resp.meta["version"] = "0.0.3-alpha";
        return resp;
    }

    if (op == WorkerOp::SimulateCrashTest) {
        // Deliberately crash the worker process to prove main expstrap.exe survives & auto-restarts it!
        crash::SafeNative::trigger_intentional_access_violation_for_test();
        resp.code = static_cast<uint16_t>(WorkerStatus::WorkerCrashed);
        return resp;
    }

#if defined(_WIN32)
    if (op == WorkerOp::ExtractThumbnail) {
        const std::string path = req.meta.get_string("path");
        const int edge         = static_cast<int>(req.meta.get_int64("edge", 96));
        int w = 0, h = 0;
        std::vector<uint8_t> bgra;
        std::string err;
        bool ok = false;
        const bool survived = crash::SafeNative::try_invoke("thumbsvc:ExtractThumbnail", [&]() {
            ok = extract_shell_thumbnail_worker(path, edge, w, h, bgra);
        }, &err);

        if (!survived) {
            resp.code = static_cast<uint16_t>(WorkerStatus::WorkerCrashed);
            resp.meta["error"] = err;
            return resp;
        }
        if (!ok || w <= 0 || h <= 0) {
            resp.code = static_cast<uint16_t>(WorkerStatus::CodecFailed);
            return resp;
        }
        resp.code          = static_cast<uint16_t>(WorkerStatus::Ok);
        resp.meta["width"] = static_cast<int64_t>(w);
        resp.meta["height"]= static_cast<int64_t>(h);
        resp.blob          = std::move(bgra);
        return resp;
    }

    if (op == WorkerOp::ExtractShellIcon) {
        const std::string path = req.meta.get_string("path");
        const bool is_dir      = req.meta.get_bool("isDir", false);
        const bool large       = req.meta.get_bool("large", false);
        int w = 0, h = 0;
        std::vector<uint8_t> bgra;
        std::string tname, err;
        bool ok = false;
        const bool survived = crash::SafeNative::try_invoke("thumbsvc:ExtractShellIcon", [&]() {
            ok = extract_shell_icon_worker(path, is_dir, large, w, h, bgra, tname);
        }, &err);
        if (!survived || !ok) {
            resp.code = static_cast<uint16_t>(WorkerStatus::CodecFailed);
            return resp;
        }
        resp.code             = static_cast<uint16_t>(WorkerStatus::Ok);
        resp.meta["width"]    = static_cast<int64_t>(w);
        resp.meta["height"]   = static_cast<int64_t>(h);
        resp.meta["typeName"] = tname;
        resp.blob             = std::move(bgra);
        return resp;
    }
#endif

    resp.code = static_cast<uint16_t>(WorkerStatus::Unsupported);
    return resp;
}

} // namespace

int main(int argc, char** argv) {
    std::string pipe_name;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--version" || arg == "-v") {
            std::printf("expstrap-thumbsvc 0.0.3-alpha\n");
            return 0;
        }
        if (arg == "--self-test") {
            WorkerFrame ping;
            ping.code = static_cast<uint16_t>(WorkerOp::Ping);
            const auto wire = ping.serialize();
            WorkerFrame decoded;
            if (!WorkerFrame::deserialize(wire.data(), wire.size(), decoded)) return 2;
            const auto pong = process_request_frame(decoded);
            if (pong.code != static_cast<uint16_t>(WorkerStatus::Ok)) return 3;
            std::printf("expstrap-thumbsvc self-test passed\n");
            return 0;
        }
        if (arg == "--pipe" && i + 1 < argc) {
            pipe_name = argv[++i];
        }
    }

#if defined(_WIN32)
    // Suppress Windows Error Reporting popup inside the disposable worker process so codec crashes are silent!
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    if (pipe_name.empty()) {
        pipe_name = "\\\\.\\pipe\\expstrap-thumbsvc-default";
    }
    const std::wstring wpipe = to_wide(pipe_name);

    HANDLE hPipe = CreateNamedPipeW(
        wpipe.c_str(),
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        1,
        256 * 1024,
        256 * 1024,
        1500,
        nullptr);

    if (hPipe == INVALID_HANDLE_VALUE) {
        CoUninitialize();
        return 1;
    }

    const BOOL connected = ConnectNamedPipe(hPipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
    if (connected) {
        while (true) {
            FrameHeader hdr{};
            if (!read_exact_pipe(hPipe, reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr))) break;
            if (hdr.magic != kThumbPipeMagic || hdr.json_bytes > kMaxFrameBytes || hdr.blob_bytes > kMaxFrameBytes) break;

            std::vector<uint8_t> raw(sizeof(FrameHeader) + size_t(hdr.json_bytes) + size_t(hdr.blob_bytes));
            std::memcpy(raw.data(), &hdr, sizeof(hdr));
            if (hdr.json_bytes + hdr.blob_bytes > 0) {
                if (!read_exact_pipe(hPipe, raw.data() + sizeof(hdr), size_t(hdr.json_bytes) + size_t(hdr.blob_bytes))) break;
            }

            WorkerFrame req;
            if (!WorkerFrame::deserialize(raw.data(), raw.size(), req)) break;
            const WorkerFrame resp = process_request_frame(req);
            const auto out_wire = resp.serialize();
            if (!write_exact_pipe(hPipe, out_wire.data(), out_wire.size())) break;
        }
    }

    DisconnectNamedPipe(hPipe);
    CloseHandle(hPipe);
    CoUninitialize();
#else
    (void)pipe_name;
#endif
    return 0;
}
