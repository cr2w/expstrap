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

bool is_video_ext(std::string_view ext) noexcept {
    return ext == ".mp4" || ext == ".mkv" || ext == ".webm" || ext == ".avi" ||
           ext == ".mov" || ext == ".wmv" || ext == ".m4v" || ext == ".ts" || ext == ".flv";
}

void put_premult_bgra(std::vector<uint8_t>& px, int w, int h, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h || a == 0) return;
    const size_t i = static_cast<size_t>((y * w + x) * 4);
    const uint32_t pr = (static_cast<uint32_t>(r) * a) / 255u;
    const uint32_t pg = (static_cast<uint32_t>(g) * a) / 255u;
    const uint32_t pb = (static_cast<uint32_t>(b) * a) / 255u;
    const uint32_t inv = 255u - a;
    px[i + 0] = static_cast<uint8_t>(std::min<uint32_t>(255u, pb + (px[i + 0] * inv) / 255u));
    px[i + 1] = static_cast<uint8_t>(std::min<uint32_t>(255u, pg + (px[i + 1] * inv) / 255u));
    px[i + 2] = static_cast<uint8_t>(std::min<uint32_t>(255u, pr + (px[i + 2] * inv) / 255u));
    px[i + 3] = static_cast<uint8_t>(std::min<uint32_t>(255u, a  + (px[i + 3] * inv) / 255u));
}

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

bool render_safe_attribute_icon_inproc(std::string_view ext_or_dummy, bool is_dir, bool large_icon, RgbaIconBitmap& out) {
    SHFILEINFOW sfi{};
    const DWORD attrs = is_dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    std::wstring query = is_dir
        ? L"folder"
        : (ext_or_dummy.empty() ? L"file" : win::utf8_to_wide(ext_or_dummy));
    const UINT flags = SHGFI_ICON | SHGFI_USEFILEATTRIBUTES | (large_icon ? SHGFI_LARGEICON : SHGFI_SMALLICON);
    if (!SHGetFileInfoW(query.c_str(), attrs, &sfi, sizeof(sfi), flags) || !sfi.hIcon) {
        return false;
    }

    const int px = large_icon ? 48 : 20;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = px;
    bi.bmiHeader.biHeight      = -px;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC sdc = GetDC(nullptr);
    HDC mdc = CreateCompatibleDC(sdc);
    HBITMAP dib = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, sdc);

    bool ok = false;
    if (dib && bits && mdc) {
        const size_t nbytes = static_cast<size_t>(px * px * 4);
        std::memset(bits, 0, nbytes);
        HGDIOBJ old = SelectObject(mdc, dib);
        if (DrawIconEx(mdc, 0, 0, sfi.hIcon, px, px, 0, nullptr, DI_NORMAL)) {
            GdiFlush();
            out.width  = px;
            out.height = px;
            out.bgra_pixels.assign(static_cast<const uint8_t*>(bits), static_cast<const uint8_t*>(bits) + nbytes);
            bool any_alpha = false;
            bool any_color = false;
            for (size_t i = 0; i < nbytes; i += 4) {
                if (out.bgra_pixels[i + 3] != 0) any_alpha = true;
                if (out.bgra_pixels[i + 0] != 0 || out.bgra_pixels[i + 1] != 0 || out.bgra_pixels[i + 2] != 0) any_color = true;
            }
            if (any_alpha) {
                for (size_t i = 0; i < nbytes; i += 4) {
                    const uint32_t a = out.bgra_pixels[i + 3];
                    out.bgra_pixels[i + 0] = static_cast<uint8_t>((out.bgra_pixels[i + 0] * a) / 255u);
                    out.bgra_pixels[i + 1] = static_cast<uint8_t>((out.bgra_pixels[i + 1] * a) / 255u);
                    out.bgra_pixels[i + 2] = static_cast<uint8_t>((out.bgra_pixels[i + 2] * a) / 255u);
                }
                ok = true;
            } else if (any_color) {
                for (size_t i = 0; i < nbytes; i += 4) {
                    const bool blk = (out.bgra_pixels[i + 0] == 0 && out.bgra_pixels[i + 1] == 0 && out.bgra_pixels[i + 2] == 0);
                    out.bgra_pixels[i + 3] = blk ? 0 : 255;
                }
                ok = true;
            }
        }
        SelectObject(mdc, old);
    }
    if (dib) DeleteObject(dib);
    if (mdc) DeleteDC(mdc);
    DestroyIcon(sfi.hIcon);
    return ok;
}
#endif

} // namespace

ThumbnailCache::ThumbnailCache(std::filesystem::path portable_cache_dir)
    : cache_dir_(std::move(portable_cache_dir)) {
    start_async_pool();
}

ThumbnailCache::~ThumbnailCache() {
    stop_async_pool();
    std::lock_guard<std::mutex> lk(worker_mutex_);
    teardown_worker_unlocked(false);
}

void ThumbnailCache::set_ready_callback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lk(cb_mutex_);
    ready_cb_ = std::move(cb);
}

size_t ThumbnailCache::pending_async_count() const noexcept {
    std::lock_guard<std::mutex> lk(queue_mutex_);
    return pending_queue_.size();
}

void ThumbnailCache::start_async_pool() {
    shutting_down_.store(false);
    // 2 background worker threads keep IPC & disk cache reads completely off the UI thread
    // while bounding concurrent CPU/video work to <= 2 (§1.2)!
    for (int i = 0; i < 2; ++i) {
        pool_threads_.emplace_back([this]() { async_worker_loop(); });
    }
}

void ThumbnailCache::stop_async_pool() {
    shutting_down_.store(true);
    queue_cv_.notify_all();
    for (auto& t : pool_threads_) {
        if (t.joinable()) t.join();
    }
    pool_threads_.clear();
}

void ThumbnailCache::enqueue_job(AsyncJob job) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (failed_keys_.find(job.key) != failed_keys_.end()) return;
    }
    {
        std::lock_guard<std::mutex> qlk(queue_mutex_);
        if (in_flight_keys_.find(job.key) != in_flight_keys_.end()) {
            // Upgrade priority/epoch if already queued!
            for (auto& existing : pending_queue_) {
                if (existing.key == job.key) {
                    existing.epoch = job.epoch;
                    if (static_cast<uint8_t>(job.priority) < static_cast<uint8_t>(existing.priority)) {
                        existing.priority = job.priority;
                    }
                    break;
                }
            }
            return;
        }
        // Cap queue to prevent unbounded memory on 100k-item scroll; drop oldest stale-epoch jobs first
        if (pending_queue_.size() >= 384) {
            const uint64_t cur_ep = viewport_epoch_.load();
            auto stale_it = std::find_if(pending_queue_.begin(), pending_queue_.end(), [&](const AsyncJob& j) {
                return j.epoch + 1 < cur_ep;
            });
            if (stale_it != pending_queue_.end()) {
                in_flight_keys_.erase(stale_it->key);
                pending_queue_.erase(stale_it);
            } else {
                in_flight_keys_.erase(pending_queue_.front().key);
                pending_queue_.erase(pending_queue_.begin());
            }
        }
        job.seq = ++job_seq_;
        in_flight_keys_.insert(job.key);
        pending_queue_.push_back(std::move(job));
    }
    queue_cv_.notify_one();
}

void ThumbnailCache::async_worker_loop() {
    while (!shutting_down_.load()) {
        AsyncJob job;
        bool has_job = false;
        {
            std::unique_lock<std::mutex> qlk(queue_mutex_);
            queue_cv_.wait(qlk, [this]() {
                return shutting_down_.load() || !pending_queue_.empty();
            });
            if (shutting_down_.load()) break;

            const uint64_t cur_ep = viewport_epoch_.load();
            // Purge cancelled out-of-view jobs from older viewport epochs (§1.2)
            for (auto it = pending_queue_.begin(); it != pending_queue_.end();) {
                if (it->epoch + 2 < cur_ep && it->priority != ThumbnailPriority::Idle) {
                    in_flight_keys_.erase(it->key);
                    it = pending_queue_.erase(it);
                } else {
                    ++it;
                }
            }
            if (pending_queue_.empty()) continue;

            // Pick best job: current epoch first, then lowest priority enum (Visible -> Near -> Idle),
            // respecting <= 2 concurrent video decodes!
            size_t best_idx = pending_queue_.size();
            for (size_t i = 0; i < pending_queue_.size(); ++i) {
                const auto& cand = pending_queue_[i];
                if (cand.is_video && active_video_decodes_.load() >= 2) continue;
                if (best_idx == pending_queue_.size()) {
                    best_idx = i;
                } else {
                    const auto& best = pending_queue_[best_idx];
                    const bool cand_fresh = (cand.epoch == cur_ep);
                    const bool best_fresh = (best.epoch == cur_ep);
                    if (cand_fresh != best_fresh) {
                        if (cand_fresh) best_idx = i;
                    } else if (cand.priority != best.priority) {
                        if (static_cast<uint8_t>(cand.priority) < static_cast<uint8_t>(best.priority)) best_idx = i;
                    } else if (cand.seq > best.seq) {
                        // LIFO within same priority so latest scrolled-to row paints immediately!
                        best_idx = i;
                    }
                }
            }
            if (best_idx < pending_queue_.size()) {
                job = std::move(pending_queue_[best_idx]);
                pending_queue_.erase(pending_queue_.begin() + static_cast<ptrdiff_t>(best_idx));
                has_job = true;
            }
        }

        if (!has_job) {
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
            continue;
        }

        if (job.is_video) active_video_decodes_.fetch_add(1);

        RgbaIconBitmap decoded;
        bool ok = false;
        if (job.kind == AsyncJob::Kind::ImageThumb) {
            ok = load_image_thumbnail(job.path, job.max_edge_px, decoded);
        } else if (job.kind == AsyncJob::Kind::FolderComposite) {
            ok = load_folder_composite_thumbnail(job.path, job.max_edge_px, decoded);
        } else if (job.kind == AsyncJob::Kind::ShellIcon) {
            ok = load_shell_icon(job.path, job.is_dir, decoded, job.large_icon);
        }

        if (job.is_video) active_video_decodes_.fetch_sub(1);

        if (!ok) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (failed_keys_.size() > 4096) failed_keys_.clear();
            failed_keys_.insert(job.key);
        } else {
            completed_jobs_.fetch_add(1);
        }

        {
            std::lock_guard<std::mutex> qlk(queue_mutex_);
            in_flight_keys_.erase(job.key);
        }

        if (ok) {
            std::function<void()> cb;
            {
                std::lock_guard<std::mutex> clk(cb_mutex_);
                cb = ready_cb_;
            }
            if (cb) cb();
        }
    }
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

bool ThumbnailCache::try_get_memory_only(std::string_view key, RgbaIconBitmap& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = mem_cache_.find(std::string(key));
    if (it == mem_cache_.end()) return false;
    out = it->second;
    return true;
}

bool ThumbnailCache::try_get_cached(std::string_view key, RgbaIconBitmap& out) const {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = mem_cache_.find(std::string(key));
        if (it != mem_cache_.end()) {
            out = it->second;
            return true;
        }
    }
    const auto disk = disk_cache_path(key);
    if (read_disk_entry(disk, out)) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (mem_cache_.size() < 1536) {
            mem_cache_[std::string(key)] = out;
        }
        return true;
    }
    return false;
}

bool ThumbnailCache::try_get_or_request_thumbnail_async(
    std::string_view file_path,
    int max_edge_px,
    RgbaIconBitmap& out,
    ThumbnailPriority priority,
    bool is_folder_composite) {
    if (!is_folder_composite) {
        const std::string ext = core::PathUtils::extension_lower(file_path);
        if (core::PreviewInspector::is_known_text_like_extension(ext)) return false;
    }

    const std::string key = (is_folder_composite ? "fcomp:" : "thumb:") +
                            std::to_string(max_edge_px) + ":" + std::string(file_path);
    if (try_get_memory_only(key, out)) {
        return true; // 0.00 ms RAM hit!
    }

    AsyncJob job;
    job.kind        = is_folder_composite ? AsyncJob::Kind::FolderComposite : AsyncJob::Kind::ImageThumb;
    job.priority    = priority;
    job.epoch       = viewport_epoch_.load();
    job.key         = key;
    job.path        = std::string(file_path);
    job.max_edge_px = max_edge_px;
    job.is_dir      = is_folder_composite;
    job.is_video    = !is_folder_composite && is_video_ext(core::PathUtils::extension_lower(file_path));
    enqueue_job(std::move(job));
    return false;
}

RgbaIconBitmap ThumbnailCache::render_styled_icon(
    std::string_view icon_set,
    std::string_view ext_lower,
    bool is_dir,
    int px_size,
    core::RgbaColor accent_or_tint,
    bool monochrome_tint) {
    const int s = std::clamp(px_size, 16, 64);
    RgbaIconBitmap bmp;
    bmp.width  = s;
    bmp.height = s;
    bmp.bgra_pixels.assign(static_cast<size_t>(s * s * 4), 0);

    // Base color per file category or folder tint (§3.5: 6 distinct hand-crafted icon sets!)
    uint8_t r = accent_or_tint.r, g = accent_or_tint.g, b = accent_or_tint.b;
    if (!is_dir && !monochrome_tint) {
        if (ext_lower == ".png" || ext_lower == ".jpg" || ext_lower == ".jpeg" || ext_lower == ".webp" || ext_lower == ".gif") {
            r = 56; g = 189; b = 248;
        } else if (is_video_ext(ext_lower)) {
            r = 244; g = 114; b = 182;
        } else if (ext_lower == ".mp3" || ext_lower == ".flac" || ext_lower == ".wav" || ext_lower == ".ogg" || ext_lower == ".lrc") {
            r = 52; g = 211; b = 153;
        } else if (ext_lower == ".zip" || ext_lower == ".7z" || ext_lower == ".tar" || ext_lower == ".rar") {
            r = 251; g = 191; b = 36;
        } else if (ext_lower == ".cpp" || ext_lower == ".hpp" || ext_lower == ".c" || ext_lower == ".h" || ext_lower == ".py" || ext_lower == ".js" || ext_lower == ".ts" || ext_lower == ".json") {
            r = 129; g = 140; b = 248;
        } else {
            r = 148; g = 163; b = 184;
        }
    }

    const int pad = std::max(2, s / 8);
    if (is_dir) {
        const int x0 = pad, x1 = s - pad - 1;
        const int y_tab = pad + 1;
        const int y_body = pad + std::max(2, s / 6);
        const int y1 = s - pad - 1;
        const int tab_w = (x1 - x0) * 42 / 100;

        for (int y = y_tab; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                if (y < y_body && x > x0 + tab_w) continue;
                const bool is_edge = (x == x0 || x == x1 || y == y1 ||
                                      (y == y_tab && x <= x0 + tab_w) ||
                                      (y == y_body && x > x0 + tab_w) ||
                                      (x == x0 + tab_w && y >= y_tab && y <= y_body));
                if (icon_set == "minimal-outline") {
                    if (is_edge || y == y_body + 1) put_premult_bgra(bmp.bgra_pixels, s, s, x, y, r, g, b, 240);
                } else if (icon_set == "minimal-filled") {
                    put_premult_bgra(bmp.bgra_pixels, s, s, x, y, r, g, b, is_edge ? 255 : 215);
                } else if (icon_set == "duotone") {
                    const uint8_t a = (y < y_body + 2) ? 235 : (is_edge ? 220 : 95);
                    put_premult_bgra(bmp.bgra_pixels, s, s, x, y, r, g, b, a);
                } else if (icon_set == "flat-solid") {
                    put_premult_bgra(bmp.bgra_pixels, s, s, x, y, r, g, b, 255);
                } else {
                    // "fluent" (two-tone warm depth: darker back tab, brighter front flap)
                    const bool front_flap = (y >= y_body + 2);
                    const uint8_t fr = front_flap ? static_cast<uint8_t>(std::min(255, int(r) + 18)) : static_cast<uint8_t>(int(r) * 78 / 100);
                    const uint8_t fg = front_flap ? static_cast<uint8_t>(std::min(255, int(g) + 14)) : static_cast<uint8_t>(int(g) * 78 / 100);
                    const uint8_t fb = front_flap ? static_cast<uint8_t>(std::min(255, int(b) + 10)) : static_cast<uint8_t>(int(b) * 78 / 100);
                    put_premult_bgra(bmp.bgra_pixels, s, s, x, y, fr, fg, fb, 255);
                }
            }
        }
    } else {
        // Document sheet with folded top-right dog-ear
        const int x0 = pad + 1, x1 = s - pad - 2;
        const int y0 = pad,     y1 = s - pad - 1;
        const int fold = std::max(3, (x1 - x0) / 3);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                if ((x - (x1 - fold)) + (fold - (y - y0)) > fold && x > x1 - fold && y < y0 + fold) continue;
                const bool is_edge = (x == x0 || x == x1 || y == y0 || y == y1 ||
                                      (x >= x1 - fold && y <= y0 + fold && (x == x1 - fold || y == y0 + fold)));
                if (icon_set == "minimal-outline") {
                    if (is_edge) put_premult_bgra(bmp.bgra_pixels, s, s, x, y, r, g, b, 235);
                } else if (icon_set == "duotone") {
                    put_premult_bgra(bmp.bgra_pixels, s, s, x, y, r, g, b, is_edge ? 230 : 80);
                } else {
                    put_premult_bgra(bmp.bgra_pixels, s, s, x, y, r, g, b, is_edge ? 255 : 190);
                }
            }
        }
    }
    return bmp;
}

bool ThumbnailCache::get_icon_fast_or_async(
    std::string_view path_or_ext,
    bool is_directory,
    bool large_icon,
    std::string_view icon_set,
    core::RgbaColor accent_or_tint,
    RgbaIconBitmap& out,
    bool monochrome_tint) {
    const int px = large_icon ? 48 : 18;
    const std::string ext = is_directory ? "__folder__" : core::PathUtils::extension_lower(path_or_ext);

    // Custom vector icon sets ("fluent", "minimal-outline", "minimal-filled", "duotone", "flat-solid")
    // render deterministically in <0.02 ms and cache in RAM!
    // Exception: `.exe`, `.lnk`, `.ico` still query per-file icons asynchronously when icon_set == "system" or "fluent".
    const bool is_per_instance_exe = (!is_directory && (ext == ".exe" || ext == ".lnk" || ext == ".ico"));
    if (icon_set != "system" && !is_per_instance_exe) {
        const std::string vkey = "vicon:" + std::string(icon_set) + ":" + std::to_string(px) + ":" +
                                 ext + ":" + accent_or_tint.to_hex() + (monochrome_tint ? ":m" : "");
        if (try_get_memory_only(vkey, out)) return true;
        out = render_styled_icon(icon_set, ext, is_directory, px, accent_or_tint, monochrome_tint);
        std::lock_guard<std::mutex> lock(mutex_);
        if (mem_cache_.size() < 1536) mem_cache_[vkey] = out;
        return true;
    }

    // System / per-EXE shell icon: check memory cache first, otherwise enqueue async worker job and return instant styled placeholder!
    const std::string skey = compute_icon_cache_key(path_or_ext, is_directory, large_icon);
    if (try_get_memory_only(skey, out)) return true;

    AsyncJob job;
    job.kind       = AsyncJob::Kind::ShellIcon;
    job.priority   = ThumbnailPriority::Visible;
    job.epoch      = viewport_epoch_.load();
    job.key        = skey;
    job.path       = std::string(path_or_ext);
    job.is_dir     = is_directory;
    job.large_icon = large_icon;
    enqueue_job(std::move(job));

    out = render_styled_icon("fluent", ext, is_directory, px, accent_or_tint, monochrome_tint);
    return true;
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
        return false;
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
    return render_styled_icon("fluent", ext_or_kind, is_dir, 16, {217, 148, 46, 255});
}

bool ThumbnailCache::load_image_thumbnail(std::string_view file_path, int max_edge_px, RgbaIconBitmap& out) {
    const std::string ext = core::PathUtils::extension_lower(file_path);
    if (core::PreviewInspector::is_known_text_like_extension(ext)) {
        return false;
    }

    const std::string key = "thumb:" + std::to_string(max_edge_px) + ":" + std::string(file_path);
    if (try_get_cached(key, out)) return true;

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
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (mem_cache_.size() > 1536) mem_cache_.clear();
                    mem_cache_[key] = out;
                }
                write_disk_entry(disk_cache_path(key), out);
                return true;
            }
        }
        return false;
    }

#if defined(_WIN32)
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
        {
            std::lock_guard<std::mutex> lock(mutex_);
            mem_cache_[key] = out;
        }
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
    for (const auto& ent : std::filesystem::directory_iterator(core::PathUtils::from_utf8(folder_path), ec)) {
        if (scan_budget-- == 0 || media_files.size() >= 4) break;
        if (!ent.is_regular_file(ec)) continue;
        const std::string ent_u8 = core::PathUtils::to_utf8(ent.path());
        const std::string ext = core::PathUtils::extension_lower(ent_u8);
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" || ext == ".bmp" || ext == ".gif") {
            media_files.push_back(ent_u8);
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
    {
        std::lock_guard<std::mutex> lock(mutex_);
        mem_cache_[key] = out;
    }
    write_disk_entry(disk_cache_path(key), out);
    return true;
}

std::string ThumbnailCache::compute_icon_cache_key(std::string_view path_or_ext, bool is_directory, bool large_icon) {
    const std::string sz_prefix = large_icon ? "iconL:" : "iconS:";
    if (is_directory) {
        if (path_or_ext.size() <= 3 || path_or_ext.rfind("shell:", 0) == 0 || path_or_ext.rfind("::{", 0) == 0) {
            return sz_prefix + "dir:" + std::string(path_or_ext);
        }
        return sz_prefix + "__folder__";
    }
    const std::string ext = core::PathUtils::extension_lower(path_or_ext);
    if (ext == ".exe" || ext == ".lnk" || ext == ".ico" || ext == ".url" ||
        ext == ".scr" || ext == ".msc" || ext == ".cur" || ext == ".ani" || ext == ".appref-ms") {
        return sz_prefix + "path:" + std::string(path_or_ext);
    }
    return sz_prefix + (ext.empty() ? std::string(path_or_ext) : ext);
}

bool ThumbnailCache::load_shell_icon(std::string_view path_or_ext, bool is_directory, RgbaIconBitmap& out, bool large_icon) {
    const std::string ext = is_directory ? "__folder__" : core::PathUtils::extension_lower(path_or_ext);
    const std::string cache_key = compute_icon_cache_key(path_or_ext, is_directory, large_icon);
    if (try_get_cached(cache_key, out)) return true;

    if (!icons_override_dir_.empty()) {
        const std::string clean_name = is_directory ? "folder" : (ext.size() > 1 ? ext.substr(1) : "file");
        const auto cand = icons_override_dir_ / core::PathUtils::from_utf8(clean_name + ".png");
        std::error_code ec;
        if (std::filesystem::exists(cand, ec) && load_image_thumbnail(core::PathUtils::to_utf8(cand), large_icon ? 48 : 20, out)) {
            return true;
        }
    }

    if (out_of_proc_enabled_.load() && path_or_ext.find("://") == std::string::npos) {
        core::ipc::WorkerFrame req, resp;
        req.code          = static_cast<uint16_t>(core::ipc::WorkerOp::ExtractShellIcon);
        req.meta["path"]  = std::string(path_or_ext);
        req.meta["isDir"] = is_directory;
        req.meta["large"] = large_icon;
        if (call_worker_rpc(req, resp, 450) &&
            resp.code == static_cast<uint16_t>(core::ipc::WorkerStatus::Ok)) {
            const int w = static_cast<int>(resp.meta.get_int64("width", 0));
            const int h = static_cast<int>(resp.meta.get_int64("height", 0));
            if (w > 0 && h > 0 && resp.blob.size() == static_cast<size_t>(w * h * 4)) {
                out.width       = w;
                out.height      = h;
                out.bgra_pixels = std::move(resp.blob);
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (mem_cache_.size() > 1536) mem_cache_.clear();
                    mem_cache_[cache_key] = out;
                }
                write_disk_entry(disk_cache_path(cache_key), out);
                return true;
            }
        }
    }

#if defined(_WIN32)
    if (render_safe_attribute_icon_inproc(ext, is_directory, large_icon, out) && out.width > 0) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (mem_cache_.size() > 1536) mem_cache_.clear();
        mem_cache_[cache_key] = out;
        return true;
    }
#endif

    out = synthesize_fallback_icon(ext, is_directory);
    return true;
}

bool ThumbnailCache::send_worker_crash_probe_for_test() {
    core::ipc::WorkerFrame req, resp;
    req.code = static_cast<uint16_t>(core::ipc::WorkerOp::SimulateCrashTest);
    const bool ok = call_worker_rpc(req, resp, 1000);
    return !ok;
}

void ThumbnailCache::clear_memory_cache() {
    std::lock_guard<std::mutex> lock(mutex_);
    mem_cache_.clear();
    failed_keys_.clear();
}

void ThumbnailCache::clear_disk_cache() {
    std::lock_guard<std::mutex> lock(mutex_);
    mem_cache_.clear();
    failed_keys_.clear();
    if (!cache_dir_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(cache_dir_ / "thumbs", ec);
        std::filesystem::create_directories(cache_dir_ / "thumbs", ec);
    }
}

} // namespace expstrap::shell
