#include "ThumbnailCache.hpp"
#include "WinUtils.hpp"
#include "Expstrap/Core/Crash/CrashGuard.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/PreviewDetector.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <future>

#if defined(_WIN32)
  #include <wincodec.h>
  #include <shellapi.h>
#endif

namespace expstrap::shell {

namespace {

#if defined(_WIN32)
bool read_exact_bytes(HANDLE hPipe, uint8_t* dst, size_t total) {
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

bool write_exact_bytes(HANDLE hPipe, const uint8_t* src, size_t total) {
    size_t sent = 0;
    while (sent < total) {
        DWORD chunk = 0;
        if (!WriteFile(hPipe, src + sent, static_cast<DWORD>(total - sent), &chunk, nullptr) || chunk == 0) {
            return false;
        }
        sent += chunk;
    }
    return true;
}
#endif

} // namespace

ThumbnailCache::ThumbnailCache(std::filesystem::path portable_cache_dir)
    : cache_dir_(std::move(portable_cache_dir)) {}

ThumbnailCache::~ThumbnailCache() {
    std::lock_guard<std::mutex> lk(worker_mutex_);
    teardown_worker_unlocked(false);
}

void ThumbnailCache::set_cache_dir(std::filesystem::path dir) {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_dir_ = std::move(dir);
}

void ThumbnailCache::set_icons_override_dir(std::filesystem::path icons_dir) {
    std::lock_guard<std::mutex> lock(mutex_);
    icons_override_dir_ = std::move(icons_dir);
}

std::filesystem::path ThumbnailCache::disk_cache_path(std::string_view key) const {
    if (cache_dir_.empty()) return {};
    const std::string digest = core::Sha256::hash_string_hex(key);
    return cache_dir_ / "thumbs" / (digest.substr(0, 24) + ".bgra");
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
        if (mem_cache_.size() < 768) {
            mem_cache_[std::string(key)] = out;
        }
        return true;
    }
    return false;
}

void ThumbnailCache::teardown_worker_unlocked(bool record_death) {
#if defined(_WIN32)
    if (worker_pipe_handle_) {
        CloseHandle(static_cast<HANDLE>(worker_pipe_handle_));
        worker_pipe_handle_ = nullptr;
    }
    if (worker_proc_handle_) {
        TerminateProcess(static_cast<HANDLE>(worker_proc_handle_), 1);
        CloseHandle(static_cast<HANDLE>(worker_proc_handle_));
        worker_proc_handle_ = nullptr;
    }
#endif
    if (record_death) {
        ++consecutive_deaths_;
        const int delay_ms = core::ipc::compute_worker_backoff_ms(consecutive_deaths_);
        next_allowed_spawn_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(delay_ms);
    }
}

bool ThumbnailCache::ensure_worker_connected_unlocked() {
#if defined(_WIN32)
    if (worker_proc_handle_ && worker_pipe_handle_) {
        DWORD exit_code = 0;
        if (GetExitCodeProcess(static_cast<HANDLE>(worker_proc_handle_), &exit_code) && exit_code == STILL_ACTIVE) {
            return true;
        }
        teardown_worker_unlocked(true);
    }

    if (std::chrono::steady_clock::now() < next_allowed_spawn_) {
        return false; // Respect exponential backoff window
    }

    const auto exe_dir = win::executable_directory();
    const auto worker_exe = exe_dir / "expstrap-thumbsvc.exe";
    std::error_code ec;
    if (!std::filesystem::exists(worker_exe, ec)) {
        return false;
    }

    static std::atomic<uint32_t> s_pipe_seq{1};
    const uint32_t seq = s_pipe_seq.fetch_add(1);
    const std::string pipe_name = "\\\\.\\pipe\\expstrap-thumbsvc-" +
                                  std::to_string(GetCurrentProcessId()) + "-" + std::to_string(seq);
    const std::wstring wcmd = L"\"" + worker_exe.wstring() + L"\" --pipe \"" + win::utf8_to_wide(pipe_name) + L"\"";
    std::vector<wchar_t> cmd_buf(wcmd.begin(), wcmd.end());
    cmd_buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};

    if (!CreateProcessW(
            worker_exe.wstring().c_str(),
            cmd_buf.data(),
            nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW,
            nullptr, nullptr,
            &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    worker_proc_handle_ = pi.hProcess;
    if (consecutive_deaths_ > 0) {
        worker_restarts_.fetch_add(1);
    }

    const std::wstring wpipe = win::utf8_to_wide(pipe_name);
    HANDLE hPipe = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 25; ++attempt) {
        if (WaitNamedPipeW(wpipe.c_str(), 40)) {
            hPipe = CreateFileW(wpipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (hPipe != INVALID_HANDLE_VALUE) break;
        }
        Sleep(15);
    }

    if (hPipe == INVALID_HANDLE_VALUE) {
        teardown_worker_unlocked(true);
        return false;
    }

    worker_pipe_handle_ = hPipe;
    consecutive_deaths_ = 0;
    return true;
#else
    return false;
#endif
}

bool ThumbnailCache::call_worker_rpc(
    const core::ipc::WorkerFrame& req,
    core::ipc::WorkerFrame& resp_out,
    uint32_t timeout_ms) {
#if defined(_WIN32)
    std::lock_guard<std::mutex> lk(worker_mutex_);
    if (!ensure_worker_connected_unlocked()) return false;

    HANDLE hPipe = static_cast<HANDLE>(worker_pipe_handle_);
    const auto wire = req.serialize();

    // Run blocking pipe write+read with hard timeout so a hung shell extension never freezes UI!
    auto fut = std::async(std::launch::async, [hPipe, &wire, &resp_out]() -> bool {
        if (!write_exact_bytes(hPipe, wire.data(), wire.size())) return false;
        core::ipc::FrameHeader hdr{};
        if (!read_exact_bytes(hPipe, reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr))) return false;
        if (hdr.magic != core::ipc::kThumbPipeMagic ||
            hdr.json_bytes > core::ipc::kMaxFrameBytes ||
            hdr.blob_bytes > core::ipc::kMaxFrameBytes) {
            return false;
        }
        std::vector<uint8_t> raw(sizeof(hdr) + size_t(hdr.json_bytes) + size_t(hdr.blob_bytes));
        std::memcpy(raw.data(), &hdr, sizeof(hdr));
        if (hdr.json_bytes + hdr.blob_bytes > 0) {
            if (!read_exact_bytes(hPipe, raw.data() + sizeof(hdr), size_t(hdr.json_bytes) + size_t(hdr.blob_bytes))) {
                return false;
            }
        }
        return core::ipc::WorkerFrame::deserialize(raw.data(), raw.size(), resp_out);
    });

    if (fut.wait_for(std::chrono::milliseconds(timeout_ms)) != std::future_status::ready) {
        CancelIoEx(hPipe, nullptr);
        teardown_worker_unlocked(true);
        fut.wait();
        return false;
    }

    if (!fut.get()) {
        teardown_worker_unlocked(true);
        return false;
    }
    return true;
#else
    (void)req; (void)resp_out; (void)timeout_ms;
    return false;
#endif
}

RgbaIconBitmap ThumbnailCache::synthesize_fallback_icon(std::string_view ext_or_kind, bool is_dir) {
    RgbaIconBitmap bmp;
    bmp.width  = 16;
    bmp.height = 16;
    bmp.bgra_pixels = std::vector<uint8_t>(16 * 16 * 4, 0);

    // Clean crisp 16x16 vector-rasterized badge icon (never emoji!)
    uint8_t r = 148, g = 163, b = 184;
    if (is_dir) { r = 217; g = 148; b = 46; }
    else if (ext_or_kind == ".png" || ext_or_kind == ".jpg" || ext_or_kind == ".webp") { r = 56; g = 189; b = 248; }
    else if (ext_or_kind == ".mp4" || ext_or_kind == ".mkv") { r = 244; g = 114; b = 182; }
    else if (ext_or_kind == ".lrc" || ext_or_kind == ".mp3" || ext_or_kind == ".flac") { r = 52; g = 211; b = 153; }
    else if (ext_or_kind == ".zip" || ext_or_kind == ".7z" || ext_or_kind == ".tar") { r = 251; g = 191; b = 36; }

    for (int y = 2; y < 14; ++y) {
        for (int x = 2; x < 14; ++x) {
            if (is_dir && y == 2 && x > 7) continue; // Folder tab notch
            const size_t p = static_cast<size_t>((y * 16 + x) * 4);
            const bool border = (x == 2 || x == 13 || y == 2 || y == 13);
            bmp.bgra_pixels[p + 0] = border ? b : static_cast<uint8_t>(b / 2);
            bmp.bgra_pixels[p + 1] = border ? g : static_cast<uint8_t>(g / 2);
            bmp.bgra_pixels[p + 2] = border ? r : static_cast<uint8_t>(r / 2);
            bmp.bgra_pixels[p + 3] = 255;
        }
    }
    return bmp;
}

bool ThumbnailCache::load_image_thumbnail(std::string_view file_path, int max_edge_px, RgbaIconBitmap& out) {
    // Hard §0.3 guard: NEVER extract thumbnails via shell/codecs for `.lrc` or text files!
    const std::string ext = core::PathUtils::extension_lower(file_path);
    if (core::PreviewInspector::is_known_text_like_extension(ext)) {
        return false;
    }

    const std::string key = "thumb:" + std::to_string(max_edge_px) + ":" + std::string(file_path);
    if (try_get_cached(key, out)) return true;

    // 1. Primary path (§0.3 & §7 mandatory): Out-of-process worker (`expstrap-thumbsvc.exe`, 1500 ms timeout)
    if (out_of_proc_enabled_.load()) {
        core::ipc::WorkerFrame req, resp;
        req.code         = static_cast<uint16_t>(core::ipc::WorkerOp::ExtractThumbnail);
        req.meta["path"] = std::string(file_path);
        req.meta["edge"] = static_cast<int64_t>(max_edge_px);

        if (call_worker_rpc(req, resp, 1500) &&
            resp.code == static_cast<uint16_t>(core::ipc::WorkerStatus::Ok)) {
            const int w = static_cast<int>(resp.meta.get_int64("width", 0));
            const int h = static_cast<int>(resp.meta.get_int64("height", 0));
            if (w > 0 && h > 0 && resp.blob.size() == static_cast<size_t>(w * h * 4)) {
                out.width       = w;
                out.height      = h;
                out.bgra_pixels = std::move(resp.blob);
                std::lock_guard<std::mutex> lock(mutex_);
                if (mem_cache_.size() > 768) mem_cache_.clear();
                mem_cache_[key] = out;
                write_disk_entry(disk_cache_path(key), out);
                return true;
            }
        }
        // If worker is enabled and codec failed/died, NEVER fall back to in-process shell extensions!
        return false;
    }

#if defined(_WIN32)
    // Debug-only in-process WIC fallback (ONLY when user explicitly turns OFF out-of-proc safety in Settings -> Advanced,
    // and still wrapped in SafeNative::try_invoke!)
    bool ok = false;
    core::crash::SafeNative::try_invoke("InProcWICDebugFallback", [&]() {
        IWICImagingFactory* factory = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) && factory) {
            const std::wstring wpath = win::utf8_to_wide(core::PathUtils::to_extended_long_path(file_path));
            IWICBitmapDecoder* decoder = nullptr;
            if (SUCCEEDED(factory->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder) {
                IWICBitmapFrameDecode* frame = nullptr;
                if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                    UINT sw = 0, sh = 0;
                    if (SUCCEEDED(frame->GetSize(&sw, &sh)) && sw > 0 && sh > 0) {
                        const UINT cap = static_cast<UINT>(std::max(16, max_edge_px));
                        UINT dw = sw, dh = sh;
                        if (sw > cap || sh > cap) {
                            if (sw >= sh) { dw = cap; dh = std::max<UINT>(1, (sh * cap) / sw); }
                            else          { dh = cap; dw = std::max<UINT>(1, (sw * cap) / sh); }
                        }
                        IWICBitmapScaler* sc = nullptr;
                        if (SUCCEEDED(factory->CreateBitmapScaler(&sc)) && sc) {
                            if (SUCCEEDED(sc->Initialize(frame, dw, dh, WICBitmapInterpolationModeFant))) {
                                IWICFormatConverter* cv = nullptr;
                                if (SUCCEEDED(factory->CreateFormatConverter(&cv)) && cv) {
                                    if (SUCCEEDED(cv->Initialize(sc, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                                        out.width = static_cast<int>(dw);
                                        out.height = static_cast<int>(dh);
                                        out.bgra_pixels.resize(static_cast<size_t>(dw * dh * 4));
                                        ok = SUCCEEDED(cv->CopyPixels(nullptr, dw * 4, static_cast<UINT>(out.bgra_pixels.size()), out.bgra_pixels.data()));
                                    }
                                    cv->Release();
                                }
                            }
                            sc->Release();
                        }
                    }
                    frame->Release();
                }
                decoder->Release();
            }
            factory->Release();
        }
    });
    if (ok) {
        std::lock_guard<std::mutex> lock(mutex_);
        mem_cache_[key] = out;
        write_disk_entry(disk_cache_path(key), out);
    }
    return ok;
#else
    return false;
#endif
}

bool ThumbnailCache::load_folder_composite_thumbnail(std::string_view folder_path, int max_edge_px, RgbaIconBitmap& out) {
    const std::string key = "fcomp:" + std::to_string(max_edge_px) + ":" + std::string(folder_path);
    if (try_get_cached(key, out)) return true;

    std::error_code ec;
    std::vector<std::string> media_files;
    size_t scan_budget = 64;
    for (const auto& ent : std::filesystem::directory_iterator(std::filesystem::path(folder_path), ec)) {
        if (scan_budget-- == 0 || media_files.size() >= 4) break;
        if (!ent.is_regular_file(ec)) continue;
        const std::string ext = core::PathUtils::extension_lower(ent.path().string());
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" || ext == ".bmp" || ext == ".gif") {
            media_files.push_back(ent.path().string());
        }
    }
    if (media_files.empty()) return false;

    const int cell = std::max(16, max_edge_px / 2);
    const int side = cell * 2;
    RgbaIconBitmap canvas;
    canvas.width  = side;
    canvas.height = side;
    canvas.bgra_pixels.assign(static_cast<size_t>(side * side * 4), 0);

    bool any_drawn = false;
    for (size_t i = 0; i < media_files.size(); ++i) {
        RgbaIconBitmap tile;
        if (!load_image_thumbnail(media_files[i], cell - 2, tile) || tile.width <= 0 || tile.height <= 0) continue;
        any_drawn = true;
        const int ox = (i % 2 == 0) ? 1 : (cell + 1);
        const int oy = (i < 2)      ? 1 : (cell + 1);
        for (int ty = 0; ty < std::min(tile.height, cell - 2); ++ty) {
            for (int tx = 0; tx < std::min(tile.width, cell - 2); ++tx) {
                const size_t sp = static_cast<size_t>((ty * tile.width + tx) * 4);
                const size_t dp = static_cast<size_t>(((oy + ty) * side + (ox + tx)) * 4);
                std::memcpy(&canvas.bgra_pixels[dp], &tile.bgra_pixels[sp], 4);
            }
        }
    }
    if (!any_drawn) return false;

    out = std::move(canvas);
    std::lock_guard<std::mutex> lock(mutex_);
    mem_cache_[key] = out;
    write_disk_entry(disk_cache_path(key), out);
    return true;
}

bool ThumbnailCache::load_shell_icon(std::string_view path_or_ext, bool is_directory, RgbaIconBitmap& out) {
    const std::string ext = is_directory ? "__folder__" : core::PathUtils::extension_lower(path_or_ext);
    const std::string cache_key = "icon:" + (ext.empty() ? std::string(path_or_ext) : ext);
    if (try_get_cached(cache_key, out)) return true;

    // 1. Check user icon override folder (`expstrap/data/icons/<name>.png`) per §2.5!
    if (!icons_override_dir_.empty()) {
        const std::string clean_name = is_directory ? "folder" : (ext.size() > 1 ? ext.substr(1) : "file");
        const auto cand = icons_override_dir_ / (clean_name + ".png");
        std::error_code ec;
        if (std::filesystem::exists(cand, ec) && load_image_thumbnail(cand.string(), 16, out)) {
            return true;
        }
    }

    // 2. Out-of-proc shell icon + overlay extraction
    if (out_of_proc_enabled_.load()) {
        core::ipc::WorkerFrame req, resp;
        req.code          = static_cast<uint16_t>(core::ipc::WorkerOp::ExtractShellIcon);
        req.meta["path"]  = std::string(path_or_ext);
        req.meta["isDir"] = is_directory;
        req.meta["large"] = false;
        if (call_worker_rpc(req, resp, 800) &&
            resp.code == static_cast<uint16_t>(core::ipc::WorkerStatus::Ok)) {
            const int w = static_cast<int>(resp.meta.get_int64("width", 0));
            const int h = static_cast<int>(resp.meta.get_int64("height", 0));
            if (w > 0 && h > 0 && resp.blob.size() == static_cast<size_t>(w * h * 4)) {
                out.width       = w;
                out.height      = h;
                out.bgra_pixels = std::move(resp.blob);
                std::lock_guard<std::mutex> lock(mutex_);
                mem_cache_[cache_key] = out;
                return true;
            }
        }
    }

    // 3. Built-in crisp fallback badge icon
    out = synthesize_fallback_icon(ext, is_directory);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mem_cache_[cache_key] = out;
    }
    return true;
}

bool ThumbnailCache::send_worker_crash_probe_for_test() {
    core::ipc::WorkerFrame req, resp;
    req.code = static_cast<uint16_t>(core::ipc::WorkerOp::SimulateCrashTest);
    // Worker will fault/die; call_worker_rpc returns false cleanly without crashing expstrap!
    const bool ok = call_worker_rpc(req, resp, 1000);
    return !ok;
}

void ThumbnailCache::clear_memory_cache() {
    std::lock_guard<std::mutex> lock(mutex_);
    mem_cache_.clear();
}

void ThumbnailCache::clear_disk_cache() {
    std::lock_guard<std::mutex> lock(mutex_);
    mem_cache_.clear();
    if (!cache_dir_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(cache_dir_ / "thumbs", ec);
        std::filesystem::create_directories(cache_dir_ / "thumbs", ec);
    }
}

} // namespace expstrap::shell
