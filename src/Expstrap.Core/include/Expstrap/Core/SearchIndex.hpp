#pragma once
/// @file SearchIndex.hpp
/// @brief Incremental, Unicode-folded local filename & path search index (`expstrap/data/index/index.bin`)
///        serving Tier-3 sub-50 ms queries across 500k+ files with full Russian, CJK, RTL, and emoji support (§3.1).

#include "Expstrap/Core/FileModel.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace expstrap::core {

enum class SearchTier {
    Everything = 0, // Tier 1: Voidtools Everything IPC / es.exe (<10 ms)
    WindowsIdx = 1, // Tier 2: Windows Search SystemIndex OLE DB
    LocalIndex = 2, // Tier 3a: expstrap incremental local index (<50 ms)
    LiveWalk   = 3  // Tier 3b: unindexed background directory walk
};

struct SearchIndexStats {
    size_t indexed_roots   = 0;
    size_t indexed_entries = 0;
    size_t arena_bytes     = 0;
    double last_build_ms   = 0.0;
    double last_query_ms   = 0.0;
};

class LocalSearchIndex {
public:
    LocalSearchIndex() = default;

    /// Index or incrementally refresh `root_dir` (skips unchanged subdirectories when mtime matches).
    size_t index_directory(
        const std::filesystem::path& root_dir,
        bool include_hidden = true,
        const std::function<bool()>& is_cancelled = nullptr);

    /// Upsert or remove a single path (for live `ReadDirectoryChangesW` / file-operation hooks).
    void notify_path_changed(const std::filesystem::path& changed_path);
    void notify_path_removed(std::string_view removed_utf8_path);

    /// Check whether `scope_root` (or an ancestor) has already been indexed in memory.
    bool covers_scope(std::string_view scope_root) const;

    /// Query the index with full `SearchQuery` syntax + Unicode case-folding + Cyrillic/emoji/glob support.
    std::vector<FileEntry> query(
        std::string_view scope_root,
        bool recursive,
        const SearchQuery& parsed_query,
        size_t max_results = 1500,
        double* elapsed_ms_out = nullptr) const;

    /// Persist compact binary snapshot (`EXIDX003`) to `expstrap/data/index/search.idx`.
    bool save_to_file(const std::filesystem::path& index_file_path) const;
    bool load_from_file(const std::filesystem::path& index_file_path);

    void clear();
    SearchIndexStats stats() const;

    static const char* tier_badge_label(SearchTier tier) noexcept;

private:
    struct CompactRecord {
        uint32_t path_offset = 0;
        uint32_t path_len    = 0;
        uint16_t name_offset_in_path = 0;
        uint32_t folded_name_offset  = 0;
        uint16_t folded_name_len     = 0;
        uint64_t size_bytes          = 0;
        int64_t  modified_epoch_sec  = 0;
        uint8_t  flags               = 0; // bit0=dir, bit1=hidden, bit2=system, bit3=readonly, bit4=reparse
    };

    mutable std::shared_mutex mutex_;
    std::string utf8_arena_;
    std::string folded_arena_;
    std::vector<CompactRecord> records_;
    std::unordered_map<std::string, int64_t> indexed_roots_mtime_; // folded normalized root -> mtime
    mutable double last_build_ms_ = 0.0;
    mutable double last_query_ms_ = 0.0;

    void append_entry_unlocked(
        std::string_view full_utf8,
        uint64_t size_bytes,
        int64_t mtime_sec,
        uint8_t flags);
};

} // namespace expstrap::core
