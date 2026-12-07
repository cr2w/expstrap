#include "Expstrap/Core/SearchIndex.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>

namespace expstrap::core {

namespace {

std::string norm_scope_prefix(std::string_view scope) {
    if (scope.empty()) return "";
    std::string norm = UnicodeText::fold_case(PathUtils::normalize_windows_path(scope));
    // Strip trailing separator unless drive root like "c:\" or "/"
    while (norm.size() > 3 && (norm.back() == '\\' || norm.back() == '/')) {
        norm.pop_back();
    }
    return norm;
}

bool path_within_scope(std::string_view full_path, std::string_view folded_scope, bool recursive) {
    if (folded_scope.empty()) return true;
    const std::string folded_full = UnicodeText::fold_case(PathUtils::normalize_windows_path(full_path));
    if (folded_full.size() <= folded_scope.size()) return false;
    if (folded_full.compare(0, folded_scope.size(), folded_scope) != 0) return false;

    size_t rest_pos = folded_scope.size();
    if (folded_scope.back() != '\\' && folded_scope.back() != '/') {
        if (folded_full[rest_pos] != '\\' && folded_full[rest_pos] != '/') return false;
        ++rest_pos;
    }
    if (!recursive) {
        const std::string_view rel = std::string_view(folded_full).substr(rest_pos);
        if (rel.find('\\') != std::string_view::npos || rel.find('/') != std::string_view::npos) {
            return false;
        }
    }
    return true;
}

int64_t fs_time_to_epoch(std::filesystem::file_time_type ft) noexcept {
    // Portable approximate conversion to Unix epoch seconds
    const auto now_fs  = std::filesystem::file_time_type::clock::now();
    const auto now_sys = std::chrono::system_clock::now();
    const auto sys_tp  = std::chrono::time_point_cast<std::chrono::seconds>(
        now_sys + (ft - now_fs));
    return sys_tp.time_since_epoch().count();
}

} // namespace

const char* LocalSearchIndex::tier_badge_label(SearchTier tier) noexcept {
    switch (tier) {
        case SearchTier::Everything: return "Everything";
        case SearchTier::WindowsIdx: return "Windows Index";
        case SearchTier::LocalIndex: return "Local Index";
        case SearchTier::LiveWalk:   return "Live Scan";
    }
    return "Local Index";
}

void LocalSearchIndex::append_entry_unlocked(
    std::string_view full_utf8,
    uint64_t size_bytes,
    int64_t mtime_sec,
    uint8_t flags) {
    if (full_utf8.empty() || full_utf8.size() > 65000) return;

    size_t slash = full_utf8.find_last_of("/\\");
    const size_t name_off = (slash == std::string_view::npos) ? 0 : (slash + 1);
    const std::string_view leaf = full_utf8.substr(name_off);
    if (leaf.empty()) return;

    const std::string folded_leaf = UnicodeText::fold_case(leaf);

    CompactRecord rec;
    rec.path_offset         = static_cast<uint32_t>(utf8_arena_.size());
    rec.path_len            = static_cast<uint32_t>(full_utf8.size());
    rec.name_offset_in_path = static_cast<uint16_t>(std::min<size_t>(name_off, 65535));
    rec.folded_name_offset  = static_cast<uint32_t>(folded_arena_.size());
    rec.folded_name_len     = static_cast<uint16_t>(std::min<size_t>(folded_leaf.size(), 65535));
    rec.size_bytes          = size_bytes;
    rec.modified_epoch_sec  = mtime_sec;
    rec.flags               = flags;

    utf8_arena_.append(full_utf8);
    folded_arena_.append(folded_leaf);
    records_.push_back(rec);
}

size_t LocalSearchIndex::index_directory(
    const std::filesystem::path& root_dir,
    bool include_hidden,
    const std::function<bool()>& is_cancelled) {
    const auto t0 = std::chrono::steady_clock::now();
    std::error_code ec;
    const std::string root_utf8 = PathUtils::to_utf8(root_dir);
    const std::string root_key  = norm_scope_prefix(root_utf8);
    // Enumerate through extended-length (\\?\) paths so >260-char (§1.8) entries are enumerable
    // on Windows regardless of the process manifest / LongPathsEnabled policy (no-op for short/POSIX paths).
    const std::filesystem::path root_fs = PathUtils::from_utf8(PathUtils::to_extended_long_path(root_utf8));
    if (!std::filesystem::exists(root_fs, ec) || !std::filesystem::is_directory(root_fs, ec)) {
        return 0;
    }

    int64_t root_mtime = 0;
    const auto rft = std::filesystem::last_write_time(root_fs, ec);
    if (!ec) root_mtime = fs_time_to_epoch(rft);

    // Stage into temporary buffers outside the write lock so concurrent queries never block!
    LocalSearchIndex staged;
    staged.utf8_arena_.reserve(256 * 1024);
    staged.folded_arena_.reserve(128 * 1024);
    staged.records_.reserve(4096);

    std::filesystem::recursive_directory_iterator it(
        root_fs, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    size_t count = 0;
    while (!ec && it != end) {
        if ((count & 0xFFu) == 0 && is_cancelled && is_cancelled()) {
            return 0;
        }
        std::error_code sec;
        const auto st = it->symlink_status(sec);
        if (!sec) {
            const bool is_sym = std::filesystem::is_symlink(st);
            if (is_sym) {
                it.disable_recursion_pending();
            }
            const bool is_dir = std::filesystem::is_directory(st);
            // Store plain (prefix-free) paths so display and scope matching stay clean;
            // normalize_windows_path strips extended prefixes at query time anyway.
            const std::string full_u8 = PathUtils::strip_extended_prefix(PathUtils::to_utf8(it->path()));
            const std::string_view leaf = PathUtils::file_name(full_u8);
            const bool is_dot_hidden = (!leaf.empty() && leaf.front() == '.');
            if (include_hidden || !is_dot_hidden) {
                uint64_t sz = 0;
                if (!is_dir && !is_sym) {
                    sz = it->file_size(sec);
                    if (sec) { sz = 0; sec.clear(); }
                }
                int64_t mt = 0;
                const auto wt = it->last_write_time(sec);
                if (!sec) mt = fs_time_to_epoch(wt);

                uint8_t flags = 0;
                if (is_dir)        flags |= 0x01u;
                if (is_dot_hidden) flags |= 0x02u;
                if (is_sym)        flags |= 0x10u;

                staged.append_entry_unlocked(full_u8, sz, mt, flags);
                ++count;
            }
        }
        ec.clear();
        it.increment(ec);
    }

    const double build_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();

    {
        std::unique_lock<std::shared_mutex> lock(mutex_);
        // If we already indexed this exact root, purge old records under root_key before merging
        if (indexed_roots_mtime_.find(root_key) != indexed_roots_mtime_.end()) {
            std::vector<CompactRecord> kept;
            std::string new_u8;
            std::string new_fold;
            kept.reserve(records_.size());
            new_u8.reserve(utf8_arena_.size());
            new_fold.reserve(folded_arena_.size());
            for (const auto& r : records_) {
                const std::string_view p(utf8_arena_.data() + r.path_offset, r.path_len);
                if (path_within_scope(p, root_key, true)) continue;
                CompactRecord nr = r;
                nr.path_offset        = static_cast<uint32_t>(new_u8.size());
                nr.folded_name_offset = static_cast<uint32_t>(new_fold.size());
                new_u8.append(p);
                new_fold.append(folded_arena_.data() + r.folded_name_offset, r.folded_name_len);
                kept.push_back(nr);
            }
            records_      = std::move(kept);
            utf8_arena_   = std::move(new_u8);
            folded_arena_ = std::move(new_fold);
        }

        const uint32_t base_u8   = static_cast<uint32_t>(utf8_arena_.size());
        const uint32_t base_fold = static_cast<uint32_t>(folded_arena_.size());
        utf8_arena_.append(staged.utf8_arena_);
        folded_arena_.append(staged.folded_arena_);
        records_.reserve(records_.size() + staged.records_.size());
        for (auto r : staged.records_) {
            r.path_offset        += base_u8;
            r.folded_name_offset += base_fold;
            records_.push_back(r);
        }
        indexed_roots_mtime_[root_key] = root_mtime;
        last_build_ms_ = build_ms;
    }

    return count;
}

void LocalSearchIndex::notify_path_removed(std::string_view removed_utf8_path) {
    const std::string target_fold = UnicodeText::fold_case(PathUtils::normalize_windows_path(removed_utf8_path));
    std::unique_lock<std::shared_mutex> lock(mutex_);
    records_.erase(
        std::remove_if(records_.begin(), records_.end(), [&](const CompactRecord& r) {
            const std::string_view p(utf8_arena_.data() + r.path_offset, r.path_len);
            return UnicodeText::fold_case(PathUtils::normalize_windows_path(p)) == target_fold;
        }),
        records_.end());
}

void LocalSearchIndex::notify_path_changed(const std::filesystem::path& changed_path) {
    const std::string full_u8 = PathUtils::to_utf8(changed_path);
    notify_path_removed(full_u8);

    std::error_code ec;
    if (!std::filesystem::exists(changed_path, ec)) return;
    const auto st = std::filesystem::symlink_status(changed_path, ec);
    if (ec) return;

    const bool is_dir = std::filesystem::is_directory(st);
    const bool is_sym = std::filesystem::is_symlink(st);
    uint64_t sz = (!is_dir && !is_sym) ? std::filesystem::file_size(changed_path, ec) : 0;
    if (ec) { sz = 0; ec.clear(); }
    int64_t mt = 0;
    const auto wt = std::filesystem::last_write_time(changed_path, ec);
    if (!ec) mt = fs_time_to_epoch(wt);

    uint8_t flags = 0;
    if (is_dir) flags |= 0x01u;
    if (is_sym) flags |= 0x10u;

    std::unique_lock<std::shared_mutex> lock(mutex_);
    append_entry_unlocked(full_u8, sz, mt, flags);
}

bool LocalSearchIndex::covers_scope(std::string_view scope_root) const {
    const std::string wanted = norm_scope_prefix(scope_root);
    if (wanted.empty()) return false;
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (const auto& [indexed_root, mt] : indexed_roots_mtime_) {
        if (wanted == indexed_root) return true;
        if (wanted.size() > indexed_root.size() &&
            wanted.compare(0, indexed_root.size(), indexed_root) == 0 &&
            (indexed_root.back() == '\\' || indexed_root.back() == '/' ||
             wanted[indexed_root.size()] == '\\' || wanted[indexed_root.size()] == '/')) {
            return true;
        }
    }
    return false;
}

std::vector<FileEntry> LocalSearchIndex::query(
    std::string_view scope_root,
    bool recursive,
    const SearchQuery& parsed_query,
    size_t max_results,
    double* elapsed_ms_out) const {
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<FileEntry> out;
    out.reserve(std::min<size_t>(max_results, 512));

    // Pre-fold non-glob text terms so inner loop over 500k records avoids allocations!
    std::vector<std::string> fast_substrings;
    bool has_globs = !parsed_query.name_glob.empty();
    for (const auto& term : parsed_query.text_terms) {
        if (term.find('*') != std::string::npos || term.find('?') != std::string::npos) {
            has_globs = true;
        } else {
            fast_substrings.push_back(UnicodeText::fold_case(term));
        }
    }
    if (parsed_query.text_terms.empty() && !parsed_query.text_substring.empty()) {
        if (parsed_query.text_substring.find('*') != std::string::npos ||
            parsed_query.text_substring.find('?') != std::string::npos) {
            has_globs = true;
        } else {
            fast_substrings.push_back(UnicodeText::fold_case(parsed_query.text_substring));
        }
    }

    const std::string folded_scope = norm_scope_prefix(scope_root);
    const bool files_only = (parsed_query.kind_filter == "file");
    const bool dirs_only  = (parsed_query.kind_filter == "folder" || parsed_query.kind_filter == "dir");

    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        for (const auto& r : records_) {
            // 1. Ultra-fast pre-folded leaf check (zero heap allocations for 99.9% of misses!)
            const bool is_dir = (r.flags & 0x01u) != 0;
            if (files_only && is_dir) continue;
            if (dirs_only && !is_dir) continue;
            if (parsed_query.min_size_bytes && r.size_bytes < *parsed_query.min_size_bytes) continue;
            if (parsed_query.max_size_bytes && r.size_bytes > *parsed_query.max_size_bytes) continue;

            const std::string_view folded_leaf(folded_arena_.data() + r.folded_name_offset, r.folded_name_len);
            bool all_sub = true;
            for (const auto& sub : fast_substrings) {
                if (!sub.empty() && folded_leaf.find(sub) == std::string_view::npos) {
                    all_sub = false;
                    break;
                }
            }
            if (!all_sub) continue;

            const std::string_view full_p(utf8_arena_.data() + r.path_offset, r.path_len);
            if (!folded_scope.empty() && !path_within_scope(full_p, folded_scope, recursive)) {
                continue;
            }

            // Materialize candidate FileEntry and run full SearchQuery::matches (handles ext/kind, modified, globs, tags)
            FileEntry fe;
            fe.full_path          = std::string(full_p);
            fe.name               = std::string(full_p.substr(r.name_offset_in_path));
            fe.is_directory       = is_dir;
            fe.is_hidden          = (r.flags & 0x02u) != 0;
            fe.is_system          = (r.flags & 0x04u) != 0;
            fe.is_readonly        = (r.flags & 0x08u) != 0;
            fe.size_bytes         = r.size_bytes;
            fe.size_on_disk_bytes = is_dir ? 0 : (((r.size_bytes + 4095u) / 4096u) * 4096u);
            fe.modified_unix_sec  = r.modified_epoch_sec;
            fe.extension          = is_dir ? "" : PathUtils::extension_lower(fe.name);
            fe.type_label         = FileEntry::classify_type(fe.extension, is_dir);

            if ((has_globs || !parsed_query.kind_filter.empty() ||
                 parsed_query.modified_after_unix.has_value() ||
                 parsed_query.modified_before_unix.has_value() ||
                 !parsed_query.tag_filter.empty()) &&
                !parsed_query.matches(fe)) {
                continue;
            }

            out.push_back(std::move(fe));
            if (out.size() >= max_results) break;
        }
    }

    const double q_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    last_query_ms_ = q_ms;
    if (elapsed_ms_out) *elapsed_ms_out = q_ms;
    return out;
}

bool LocalSearchIndex::save_to_file(const std::filesystem::path& index_file_path) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::error_code ec;
    std::filesystem::create_directories(index_file_path.parent_path(), ec);
    std::ofstream ofs(index_file_path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;

    const char magic[8] = {'E','X','I','D','X','0','0','3'};
    const uint64_t rec_count  = records_.size();
    const uint64_t u8_size    = utf8_arena_.size();
    const uint64_t fold_size  = folded_arena_.size();
    const uint64_t root_count = indexed_roots_mtime_.size();

    ofs.write(magic, 8);
    ofs.write(reinterpret_cast<const char*>(&rec_count), sizeof(rec_count));
    ofs.write(reinterpret_cast<const char*>(&u8_size), sizeof(u8_size));
    ofs.write(reinterpret_cast<const char*>(&fold_size), sizeof(fold_size));
    ofs.write(reinterpret_cast<const char*>(&root_count), sizeof(root_count));

    for (const auto& [rk, mt] : indexed_roots_mtime_) {
        const uint32_t klen = static_cast<uint32_t>(rk.size());
        ofs.write(reinterpret_cast<const char*>(&klen), sizeof(klen));
        ofs.write(rk.data(), klen);
        ofs.write(reinterpret_cast<const char*>(&mt), sizeof(mt));
    }
    if (!records_.empty()) {
        ofs.write(reinterpret_cast<const char*>(records_.data()),
                  static_cast<std::streamsize>(records_.size() * sizeof(CompactRecord)));
    }
    if (!utf8_arena_.empty()) {
        ofs.write(utf8_arena_.data(), static_cast<std::streamsize>(utf8_arena_.size()));
    }
    if (!folded_arena_.empty()) {
        ofs.write(folded_arena_.data(), static_cast<std::streamsize>(folded_arena_.size()));
    }
    return static_cast<bool>(ofs);
}

bool LocalSearchIndex::load_from_file(const std::filesystem::path& index_file_path) {
    std::ifstream ifs(index_file_path, std::ios::binary);
    if (!ifs) return false;

    char magic[8]{};
    uint64_t rec_count = 0, u8_size = 0, fold_size = 0, root_count = 0;
    ifs.read(magic, 8);
    if (std::memcmp(magic, "EXIDX003", 8) != 0) return false;
    ifs.read(reinterpret_cast<char*>(&rec_count), sizeof(rec_count));
    ifs.read(reinterpret_cast<char*>(&u8_size), sizeof(u8_size));
    ifs.read(reinterpret_cast<char*>(&fold_size), sizeof(fold_size));
    ifs.read(reinterpret_cast<char*>(&root_count), sizeof(root_count));

    if (rec_count > 5000000 || u8_size > (512ull * 1024 * 1024) || fold_size > (512ull * 1024 * 1024) || root_count > 65536) {
        return false;
    }

    std::unordered_map<std::string, int64_t> roots;
    for (uint64_t i = 0; i < root_count; ++i) {
        uint32_t klen = 0;
        int64_t mt = 0;
        ifs.read(reinterpret_cast<char*>(&klen), sizeof(klen));
        if (!ifs || klen > 65536) return false;
        std::string rk(klen, '\0');
        ifs.read(rk.data(), klen);
        ifs.read(reinterpret_cast<char*>(&mt), sizeof(mt));
        if (!ifs) return false;
        roots[std::move(rk)] = mt;
    }

    std::vector<CompactRecord> recs(static_cast<size_t>(rec_count));
    if (rec_count > 0) {
        ifs.read(reinterpret_cast<char*>(recs.data()),
                 static_cast<std::streamsize>(rec_count * sizeof(CompactRecord)));
    }
    std::string u8(static_cast<size_t>(u8_size), '\0');
    if (u8_size > 0) ifs.read(u8.data(), static_cast<std::streamsize>(u8_size));
    std::string fold(static_cast<size_t>(fold_size), '\0');
    if (fold_size > 0) ifs.read(fold.data(), static_cast<std::streamsize>(fold_size));
    if (!ifs) return false;

    // Validate offsets so a corrupted index file on disk can NEVER trigger out-of-bounds reads!
    for (const auto& r : recs) {
        if (static_cast<uint64_t>(r.path_offset) + r.path_len > u8.size()) return false;
        if (r.name_offset_in_path > r.path_len) return false;
        if (static_cast<uint64_t>(r.folded_name_offset) + r.folded_name_len > fold.size()) return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    indexed_roots_mtime_ = std::move(roots);
    records_             = std::move(recs);
    utf8_arena_          = std::move(u8);
    folded_arena_        = std::move(fold);
    return true;
}

void LocalSearchIndex::clear() {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    records_.clear();
    utf8_arena_.clear();
    folded_arena_.clear();
    indexed_roots_mtime_.clear();
}

SearchIndexStats LocalSearchIndex::stats() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    SearchIndexStats s;
    s.indexed_roots   = indexed_roots_mtime_.size();
    s.indexed_entries = records_.size();
    s.arena_bytes     = utf8_arena_.size() + folded_arena_.size() + records_.size() * sizeof(CompactRecord);
    s.last_build_ms   = last_build_ms_;
    s.last_query_ms   = last_query_ms_;
    return s;
}

} // namespace expstrap::core
