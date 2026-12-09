#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/Crash/CrashGuard.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <algorithm>
#include <vector>

namespace expstrap::core {

namespace {

std::filesystem::path resolve_conflict_path(const std::filesystem::path& candidate) {
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec)) return candidate;
    const std::string stem = PathUtils::to_utf8(candidate.stem());
    const std::string ext  = PathUtils::to_utf8(candidate.extension());
    const auto parent      = candidate.parent_path();
    for (int i = 1; i < 10000; ++i) {
        auto next = parent / PathUtils::from_utf8(stem + " (" + std::to_string(i) + ")" + ext);
        if (!std::filesystem::exists(next, ec)) return next;
    }
    return candidate;
}

uint32_t crc32_compute(const uint8_t* data, size_t len) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = (crc & 1u) ? 0xFFFFFFFFu : 0u;
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

void write_le16(std::ostream& os, uint16_t v) {
    const uint8_t b[2] = {static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8) & 0xFFu)};
    os.write(reinterpret_cast<const char*>(b), 2);
}

void write_le32(std::ostream& os, uint32_t v) {
    const uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu)
    };
    os.write(reinterpret_cast<const char*>(b), 4);
}

uint16_t read_le16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t read_le32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// Minimal RFC 1951 inflate implementation so ZipArchive::extract_zip handles both STORE (0) and DEFLATE (8)
class BitReader {
public:
    BitReader(const uint8_t* data, size_t size) noexcept : data_(data), size_(size) {}

    uint32_t read_bits(int count) noexcept {
        uint32_t out = 0;
        for (int i = 0; i < count; ++i) {
            if (bit_pos_ >= size_ * 8) return 0;
            const size_t byte_idx = bit_pos_ >> 3;
            const int bit_idx = static_cast<int>(bit_pos_ & 7u);
            out |= static_cast<uint32_t>((data_[byte_idx] >> bit_idx) & 1u) << i;
            ++bit_pos_;
        }
        return out;
    }

    void align_byte() noexcept {
        bit_pos_ = (bit_pos_ + 7u) & ~size_t(7u);
    }

    bool eof() const noexcept { return bit_pos_ >= size_ * 8; }

private:
    const uint8_t* data_;
    size_t size_;
    size_t bit_pos_ = 0;
};

struct HuffTable {
    std::array<int, 16> counts{};
    std::vector<int> symbols;

    bool build(const int* lengths, int num_syms) {
        counts.fill(0);
        for (int i = 0; i < num_syms; ++i) {
            if (lengths[i] < 0 || lengths[i] > 15) return false;
            if (lengths[i] > 0) counts[lengths[i]]++;
        }
        std::array<int, 16> offs{};
        int sum = 0;
        for (int len = 1; len <= 15; ++len) {
            offs[len] = sum;
            sum += counts[len];
        }
        symbols.assign(static_cast<size_t>(sum), 0);
        for (int sym = 0; sym < num_syms; ++sym) {
            const int len = lengths[sym];
            if (len > 0) symbols[offs[len]++] = sym;
        }
        return true;
    }

    int decode(BitReader& br) const noexcept {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= static_cast<int>(br.read_bits(1));
            const int count = counts[len];
            if (code - count < first) {
                return symbols[static_cast<size_t>(index + (code - first))];
            }
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }
};

bool inflate_raw_deflate(const uint8_t* src, size_t src_len, std::vector<uint8_t>& out) {
    static const int kLenBase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const int kLenExtra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const int kDistBase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const int kDistExtra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const int kCodeOrder[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    BitReader br(src, src_len);
    uint32_t bfinal = 0;
    do {
        bfinal = br.read_bits(1);
        const uint32_t btype = br.read_bits(2);
        if (btype == 0) {
            br.align_byte();
            const uint32_t len = br.read_bits(16);
            const uint32_t nlen = br.read_bits(16);
            if ((len ^ 0xFFFFu) != nlen) return false;
            for (uint32_t i = 0; i < len; ++i) {
                out.push_back(static_cast<uint8_t>(br.read_bits(8)));
            }
        } else if (btype == 1 || btype == 2) {
            HuffTable litlen, dist;
            if (btype == 1) {
                int ll[288], dd[32];
                for (int i = 0; i <= 143; ++i) ll[i] = 8;
                for (int i = 144; i <= 255; ++i) ll[i] = 9;
                for (int i = 256; i <= 279; ++i) ll[i] = 7;
                for (int i = 280; i <= 287; ++i) ll[i] = 8;
                for (int i = 0; i < 32; ++i) dd[i] = 5;
                litlen.build(ll, 288);
                dist.build(dd, 32);
            } else {
                const int hlit  = static_cast<int>(br.read_bits(5)) + 257;
                const int hdist = static_cast<int>(br.read_bits(5)) + 1;
                const int hclen = static_cast<int>(br.read_bits(4)) + 4;
                int clen[19]{};
                for (int i = 0; i < hclen; ++i) {
                    clen[kCodeOrder[i]] = static_cast<int>(br.read_bits(3));
                }
                HuffTable code_tbl;
                if (!code_tbl.build(clen, 19)) return false;
                std::vector<int> lengths(static_cast<size_t>(hlit + hdist), 0);
                int idx = 0;
                while (idx < hlit + hdist) {
                    const int sym = code_tbl.decode(br);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        lengths[idx++] = sym;
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        const int rep = static_cast<int>(br.read_bits(2)) + 3;
                        const int prev = lengths[idx - 1];
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lengths[idx++] = prev;
                    } else if (sym == 17) {
                        const int rep = static_cast<int>(br.read_bits(3)) + 3;
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lengths[idx++] = 0;
                    } else if (sym == 18) {
                        const int rep = static_cast<int>(br.read_bits(7)) + 11;
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lengths[idx++] = 0;
                    }
                }
                if (!litlen.build(lengths.data(), hlit)) return false;
                if (!dist.build(lengths.data() + hlit, hdist)) return false;
            }

            while (true) {
                const int sym = litlen.decode(br);
                if (sym < 0) return false;
                if (sym < 256) {
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    const int li = sym - 257;
                    if (li < 0 || li >= 29) return false;
                    const int length = kLenBase[li] + static_cast<int>(br.read_bits(kLenExtra[li]));
                    const int di = dist.decode(br);
                    if (di < 0 || di >= 30) return false;
                    const size_t distance = static_cast<size_t>(kDistBase[di] + static_cast<int>(br.read_bits(kDistExtra[di])));
                    if (distance == 0 || distance > out.size()) return false;
                    for (int k = 0; k < length; ++k) {
                        out.push_back(out[out.size() - distance]);
                    }
                }
            }
        } else {
            return false;
        }
    } while (!bfinal);
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// FileOperationCoordinator
// ---------------------------------------------------------------------------

FileOpResult FileOperationCoordinator::copy_items(
    const std::vector<std::string>& sources,
    std::string_view destination_dir,
    ConflictResolution policy,
    FileOpProgressCallback progress) {
    auto res = backend_.copy_items(sources, destination_dir, policy, std::move(progress));
    if (res.success && !res.produced_paths.empty()) {
        UndoRecord rec;
        rec.kind = UndoActionKind::CopyCreated;
        rec.source_paths = sources;
        rec.result_paths = res.produced_paths;
        rec.target_dir = std::string(destination_dir);
        undo_stack_.push_back(std::move(rec));
        redo_stack_.clear();
    }
    return res;
}

FileOpResult FileOperationCoordinator::move_items(
    const std::vector<std::string>& sources,
    std::string_view destination_dir,
    ConflictResolution policy,
    FileOpProgressCallback progress) {
    const std::string orig_dir = sources.empty() ? std::string{} : PathUtils::parent_path(sources.front());
    auto res = backend_.move_items(sources, destination_dir, policy, std::move(progress));
    if (res.success && !res.produced_paths.empty()) {
        UndoRecord rec;
        rec.kind = UndoActionKind::MovedItems;
        rec.source_paths = sources;
        rec.result_paths = res.produced_paths;
        rec.original_dir = orig_dir;
        rec.target_dir = std::string(destination_dir);
        undo_stack_.push_back(std::move(rec));
        redo_stack_.clear();
    }
    return res;
}

FileOpResult FileOperationCoordinator::delete_items(
    const std::vector<std::string>& targets,
    bool recycle_bin,
    FileOpProgressCallback progress) {
    return backend_.delete_items(targets, recycle_bin, std::move(progress));
}

FileOpResult FileOperationCoordinator::rename_item(std::string_view target_path, std::string_view new_leaf_name) {
    const std::string old_leaf = PathUtils::file_name(target_path);
    auto res = backend_.rename_item(target_path, new_leaf_name);
    if (res.success && !res.produced_paths.empty()) {
        UndoRecord rec;
        rec.kind = UndoActionKind::RenamedItem;
        rec.source_paths = {std::string(target_path)};
        rec.result_paths = res.produced_paths;
        rec.old_name = old_leaf;
        rec.new_name = std::string(new_leaf_name);
        undo_stack_.push_back(std::move(rec));
        redo_stack_.clear();
    }
    return res;
}

FileOpResult FileOperationCoordinator::create_folder(std::string_view folder_path) {
    auto res = backend_.create_folder(folder_path);
    if (res.success) {
        UndoRecord rec;
        rec.kind = UndoActionKind::CreatedFolder;
        rec.result_paths = res.produced_paths.empty()
            ? std::vector<std::string>{std::string(folder_path)}
            : res.produced_paths;
        undo_stack_.push_back(std::move(rec));
        redo_stack_.clear();
    }
    return res;
}

FileOpResult FileOperationCoordinator::create_empty_file(std::string_view file_path) {
    auto res = backend_.create_empty_file(file_path);
    if (res.success) {
        UndoRecord rec;
        rec.kind = UndoActionKind::CreatedFile;
        rec.result_paths = res.produced_paths.empty()
            ? std::vector<std::string>{std::string(file_path)}
            : res.produced_paths;
        undo_stack_.push_back(std::move(rec));
        redo_stack_.clear();
    }
    return res;
}

void FileOperationCoordinator::push_batch_rename_undo(
    std::string directory,
    std::vector<std::pair<std::string, std::string>> old_to_new) {
    if (old_to_new.empty()) return;
    UndoRecord rec;
    rec.kind = UndoActionKind::BatchRenamed;
    rec.original_dir = std::move(directory);
    rec.batch_rename_pairs = std::move(old_to_new);
    undo_stack_.push_back(std::move(rec));
    redo_stack_.clear();
}

FileOpResult FileOperationCoordinator::undo() {
    if (undo_stack_.empty()) {
        return {false, false, "Nothing to undo", {}};
    }
    UndoRecord rec = std::move(undo_stack_.back());
    undo_stack_.pop_back();

    FileOpResult res;
    switch (rec.kind) {
        case UndoActionKind::CopyCreated:
        case UndoActionKind::CreatedFolder:
        case UndoActionKind::CreatedFile:
            res = backend_.delete_items(rec.result_paths, true);
            break;
        case UndoActionKind::MovedItems:
            res = backend_.move_items(rec.result_paths, rec.original_dir, ConflictResolution::Overwrite);
            break;
        case UndoActionKind::RenamedItem:
            if (!rec.result_paths.empty()) {
                res = backend_.rename_item(rec.result_paths.front(), rec.old_name);
            }
            break;
        case UndoActionKind::BatchRenamed:
            for (auto it = rec.batch_rename_pairs.rbegin(); it != rec.batch_rename_pairs.rend(); ++it) {
                const auto cur = PathUtils::to_utf8(PathUtils::from_utf8(rec.original_dir) / PathUtils::from_utf8(it->second));
                res = backend_.rename_item(cur, it->first);
                if (!res.success) break;
            }
            break;
    }
    if (res.success) {
        redo_stack_.push_back(std::move(rec));
    }
    return res;
}

FileOpResult FileOperationCoordinator::redo() {
    if (redo_stack_.empty()) {
        return {false, false, "Nothing to redo", {}};
    }
    UndoRecord rec = std::move(redo_stack_.back());
    redo_stack_.pop_back();

    FileOpResult res;
    switch (rec.kind) {
        case UndoActionKind::CopyCreated:
            res = backend_.copy_items(rec.source_paths, rec.target_dir, ConflictResolution::RenameWithSuffix);
            if (res.success && !res.produced_paths.empty()) rec.result_paths = res.produced_paths;
            break;
        case UndoActionKind::MovedItems:
            res = backend_.move_items(rec.source_paths, rec.target_dir, ConflictResolution::Overwrite);
            if (res.success && !res.produced_paths.empty()) rec.result_paths = res.produced_paths;
            break;
        case UndoActionKind::RenamedItem:
            if (!rec.source_paths.empty()) {
                res = backend_.rename_item(rec.source_paths.front(), rec.new_name);
                if (res.success && !res.produced_paths.empty()) rec.result_paths = res.produced_paths;
            }
            break;
        case UndoActionKind::BatchRenamed:
            for (const auto& [old_n, new_n] : rec.batch_rename_pairs) {
                const auto cur = PathUtils::to_utf8(PathUtils::from_utf8(rec.original_dir) / PathUtils::from_utf8(old_n));
                res = backend_.rename_item(cur, new_n);
                if (!res.success) break;
            }
            break;
        case UndoActionKind::CreatedFolder:
            if (!rec.result_paths.empty()) res = backend_.create_folder(rec.result_paths.front());
            break;
        case UndoActionKind::CreatedFile:
            if (!rec.result_paths.empty()) res = backend_.create_empty_file(rec.result_paths.front());
            break;
    }
    if (res.success) {
        undo_stack_.push_back(std::move(rec));
    }
    return res;
}

// ---------------------------------------------------------------------------
// StdFsFileOperationBackend
// ---------------------------------------------------------------------------

FileOpResult StdFsFileOperationBackend::copy_items(
    const std::vector<std::string>& sources,
    std::string_view destination_dir,
    ConflictResolution conflict_policy,
    FileOpProgressCallback progress) {
    FileOpResult out;
    std::error_code ec;
    const std::filesystem::path dst_root = PathUtils::from_utf8(destination_dir);
    std::filesystem::create_directories(dst_root, ec);

    for (size_t i = 0; i < sources.size(); ++i) {
        const std::filesystem::path src = PathUtils::from_utf8(sources[i]);
        if (progress) {
            FileOpProgress p{"Copying items", PathUtils::to_utf8(src.filename()), i, sources.size(), 0, 0, false};
            if (!progress(p)) {
                out.success = false;
                out.aborted = true;
                out.error_message = "Operation cancelled by user";
                return out;
            }
        }
        std::filesystem::path dst = dst_root / src.filename();
        if (std::filesystem::exists(dst, ec)) {
            if (conflict_policy == ConflictResolution::Cancel) {
                out.success = false;
                out.aborted = true;
                return out;
            }
            if (conflict_policy == ConflictResolution::Skip) continue;
            if (conflict_policy == ConflictResolution::RenameWithSuffix) {
                dst = resolve_conflict_path(dst);
            }
        }
        const auto copy_opts = std::filesystem::copy_options::recursive |
            (conflict_policy == ConflictResolution::Overwrite
                ? std::filesystem::copy_options::overwrite_existing
                : std::filesystem::copy_options::none);
        std::filesystem::copy(src, dst, copy_opts, ec);
        if (ec) {
            out.success = false;
            out.error_message = ec.message();
            return out;
        }
        out.produced_paths.push_back(PathUtils::to_utf8(dst));
    }
    return out;
}

FileOpResult StdFsFileOperationBackend::move_items(
    const std::vector<std::string>& sources,
    std::string_view destination_dir,
    ConflictResolution conflict_policy,
    FileOpProgressCallback progress) {
    FileOpResult out;
    std::error_code ec;
    const std::filesystem::path dst_root = PathUtils::from_utf8(destination_dir);
    std::filesystem::create_directories(dst_root, ec);

    for (size_t i = 0; i < sources.size(); ++i) {
        const std::filesystem::path src = PathUtils::from_utf8(sources[i]);
        if (progress) {
            FileOpProgress p{"Moving items", PathUtils::to_utf8(src.filename()), i, sources.size(), 0, 0, false};
            if (!progress(p)) {
                out.success = false;
                out.aborted = true;
                return out;
            }
        }
        std::filesystem::path dst = dst_root / src.filename();
        if (std::filesystem::exists(dst, ec)) {
            if (conflict_policy == ConflictResolution::Cancel) {
                out.success = false;
                out.aborted = true;
                return out;
            }
            if (conflict_policy == ConflictResolution::Skip) continue;
            if (conflict_policy == ConflictResolution::RenameWithSuffix) {
                dst = resolve_conflict_path(dst);
            } else if (conflict_policy == ConflictResolution::Overwrite) {
                std::filesystem::remove_all(dst, ec);
            }
        }
        std::filesystem::rename(src, dst, ec);
        if (ec) {
            ec.clear();
            std::filesystem::copy(src, dst, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
            if (!ec) std::filesystem::remove_all(src, ec);
        }
        if (ec) {
            out.success = false;
            out.error_message = ec.message();
            return out;
        }
        out.produced_paths.push_back(PathUtils::to_utf8(dst));
    }
    return out;
}

FileOpResult StdFsFileOperationBackend::delete_items(
    const std::vector<std::string>& targets,
    bool /*recycle_bin*/,
    FileOpProgressCallback progress) {
    FileOpResult out;
    std::error_code ec;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (progress) {
            FileOpProgress p{"Deleting items", targets[i], i, targets.size(), 0, 0, false};
            if (!progress(p)) {
                out.success = false;
                out.aborted = true;
                return out;
            }
        }
        std::filesystem::remove_all(PathUtils::from_utf8(targets[i]), ec);
        if (ec) {
            out.success = false;
            out.error_message = ec.message();
            return out;
        }
    }
    return out;
}

FileOpResult StdFsFileOperationBackend::rename_item(std::string_view target_path, std::string_view new_leaf_name) {
    FileOpResult out;
    std::error_code ec;
    const std::filesystem::path src = PathUtils::from_utf8(target_path);
    const std::filesystem::path dst = src.parent_path() / PathUtils::from_utf8(new_leaf_name);
    std::filesystem::rename(src, dst, ec);
    if (ec) {
        out.success = false;
        out.error_message = ec.message();
        return out;
    }
    out.produced_paths.push_back(PathUtils::to_utf8(dst));
    return out;
}

FileOpResult StdFsFileOperationBackend::create_folder(std::string_view folder_path) {
    FileOpResult out;
    std::error_code ec;
    const std::filesystem::path target = resolve_conflict_path(PathUtils::from_utf8(folder_path));
    std::filesystem::create_directories(target, ec);
    if (ec) {
        out.success = false;
        out.error_message = ec.message();
        return out;
    }
    out.produced_paths.push_back(PathUtils::to_utf8(target));
    return out;
}

FileOpResult StdFsFileOperationBackend::create_empty_file(std::string_view file_path) {
    FileOpResult out;
    const std::filesystem::path target = resolve_conflict_path(PathUtils::from_utf8(file_path));
    std::ofstream ofs(target, std::ios::binary);
    if (!ofs) {
        out.success = false;
        out.error_message = "Unable to create file";
        return out;
    }
    out.produced_paths.push_back(PathUtils::to_utf8(target));
    return out;
}

// ---------------------------------------------------------------------------
// Sha256
// ---------------------------------------------------------------------------

namespace {

struct Sha256State {
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    uint8_t block[64]{};
    size_t block_len = 0;
    uint64_t total_bits = 0;

    static constexpr uint32_t rotr(uint32_t x, uint32_t n) noexcept {
        return (x >> n) | (x << (32u - n));
    }

    void transform(const uint8_t data[64]) noexcept {
        static constexpr uint32_t k[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(data[i * 4]) << 24) |
                   (static_cast<uint32_t>(data[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(data[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(data[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + k[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void update(const uint8_t* data, size_t len) noexcept {
        total_bits += static_cast<uint64_t>(len) * 8ull;
        size_t i = 0;
        if (block_len > 0) {
            while (i < len && block_len < 64) block[block_len++] = data[i++];
            if (block_len == 64) {
                transform(block);
                block_len = 0;
            }
        }
        while (i + 64 <= len) {
            transform(data + i);
            i += 64;
        }
        while (i < len) block[block_len++] = data[i++];
    }

    std::string finalize_hex() noexcept {
        block[block_len++] = 0x80u;
        if (block_len > 56) {
            while (block_len < 64) block[block_len++] = 0;
            transform(block);
            block_len = 0;
        }
        while (block_len < 56) block[block_len++] = 0;
        for (int i = 7; i >= 0; --i) {
            block[block_len++] = static_cast<uint8_t>((total_bits >> (i * 8)) & 0xFFu);
        }
        transform(block);

        char out[65];
        for (int i = 0; i < 8; ++i) {
            std::snprintf(out + i * 8, 9, "%08x", h[i]);
        }
        out[64] = '\0';
        return std::string(out);
    }
};

} // namespace

std::string Sha256::hash_bytes_hex(const uint8_t* data, size_t len) noexcept {
    Sha256State st;
    if (data && len > 0) st.update(data, len);
    return st.finalize_hex();
}

bool Sha256::hash_file_hex(const std::filesystem::path& file_path, std::string& out_hex, std::string* error_out) {
    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs) {
        if (error_out) *error_out = "Unable to open file for SHA-256 hashing";
        return false;
    }
    Sha256State st;
    std::vector<uint8_t> buf(64 * 1024);
    while (ifs) {
        ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const auto got = ifs.gcount();
        if (got > 0) st.update(buf.data(), static_cast<size_t>(got));
    }
    out_hex = st.finalize_hex();
    return true;
}

// ---------------------------------------------------------------------------
// ZipArchive
// ---------------------------------------------------------------------------

bool ZipArchive::compress_to_zip(
    const std::vector<std::filesystem::path>& input_paths,
    const std::filesystem::path& output_zip_path,
    std::string* error_out) {
    struct EntryMeta {
        std::string rel_name;
        uint32_t crc = 0;
        uint32_t size = 0;
        uint32_t local_header_offset = 0;
    };

    std::ofstream ofs(output_zip_path, std::ios::binary);
    if (!ofs) {
        if (error_out) *error_out = "Cannot open output zip path for writing";
        return false;
    }

    std::vector<EntryMeta> central;

    auto add_single_file = [&](const std::filesystem::path& disk_path, const std::string& zip_rel) -> bool {
        std::ifstream ifs(disk_path, std::ios::binary | std::ios::ate);
        if (!ifs) return false;
        const auto fsize = ifs.tellg();
        if (fsize < 0) return false;
        ifs.seekg(0);
        std::vector<uint8_t> bytes(static_cast<size_t>(fsize));
        if (!bytes.empty()) {
            ifs.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }

        std::string clean_rel = zip_rel;
        for (char& ch : clean_rel) {
            if (ch == '\\') ch = '/';
        }

        EntryMeta meta;
        meta.rel_name = clean_rel;
        meta.size = static_cast<uint32_t>(bytes.size());
        meta.crc = crc32_compute(bytes.data(), bytes.size());
        meta.local_header_offset = static_cast<uint32_t>(ofs.tellp());

        // Local file header
        write_le32(ofs, 0x04034b50u);
        write_le16(ofs, 20); // version needed
        write_le16(ofs, 0x0800u); // UTF-8 flag
        write_le16(ofs, 0); // STORE method
        write_le16(ofs, 0); // mod time
        write_le16(ofs, 0); // mod date
        write_le32(ofs, meta.crc);
        write_le32(ofs, meta.size);
        write_le32(ofs, meta.size);
        write_le16(ofs, static_cast<uint16_t>(meta.rel_name.size()));
        write_le16(ofs, 0);
        ofs.write(meta.rel_name.data(), static_cast<std::streamsize>(meta.rel_name.size()));
        if (!bytes.empty()) {
            ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        central.push_back(std::move(meta));
        return static_cast<bool>(ofs);
    };

    for (const auto& root_item : input_paths) {
        std::error_code ec;
        if (std::filesystem::is_directory(root_item, ec)) {
            const auto base_parent = root_item.parent_path();
            for (const auto& dir_ent : std::filesystem::recursive_directory_iterator(root_item, ec)) {
                if (dir_ent.is_regular_file(ec)) {
                    std::string rel = PathUtils::to_utf8(std::filesystem::relative(dir_ent.path(), base_parent, ec));
                    for (char& c : rel) { if (c == '\\') c = '/'; }
                    if (!add_single_file(dir_ent.path(), rel)) {
                        if (error_out) *error_out = "Failed archiving file: " + PathUtils::to_utf8(dir_ent.path());
                        return false;
                    }
                }
            }
        } else if (std::filesystem::is_regular_file(root_item, ec)) {
            if (!add_single_file(root_item, PathUtils::to_utf8(root_item.filename()))) {
                if (error_out) *error_out = "Failed archiving file: " + PathUtils::to_utf8(root_item);
                return false;
            }
        }
    }

    const uint32_t cd_start = static_cast<uint32_t>(ofs.tellp());
    for (const auto& m : central) {
        write_le32(ofs, 0x02014b50u);
        write_le16(ofs, 20);
        write_le16(ofs, 20);
        write_le16(ofs, 0x0800u);
        write_le16(ofs, 0);
        write_le16(ofs, 0);
        write_le16(ofs, 0);
        write_le32(ofs, m.crc);
        write_le32(ofs, m.size);
        write_le32(ofs, m.size);
        write_le16(ofs, static_cast<uint16_t>(m.rel_name.size()));
        write_le16(ofs, 0);
        write_le16(ofs, 0);
        write_le16(ofs, 0);
        write_le16(ofs, 0);
        write_le32(ofs, 0);
        write_le32(ofs, m.local_header_offset);
        ofs.write(m.rel_name.data(), static_cast<std::streamsize>(m.rel_name.size()));
    }
    const uint32_t cd_size = static_cast<uint32_t>(ofs.tellp()) - cd_start;

    // End of central directory
    write_le32(ofs, 0x06054b50u);
    write_le16(ofs, 0);
    write_le16(ofs, 0);
    write_le16(ofs, static_cast<uint16_t>(central.size()));
    write_le16(ofs, static_cast<uint16_t>(central.size()));
    write_le32(ofs, cd_size);
    write_le32(ofs, cd_start);
    write_le16(ofs, 0);
    return static_cast<bool>(ofs);
}

bool ZipArchive::extract_zip(
    const std::filesystem::path& zip_path,
    const std::filesystem::path& destination_dir,
    std::string* error_out) {
    std::ifstream ifs(zip_path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        if (error_out) *error_out = "Unable to open zip file";
        return false;
    }
    const auto total_len = ifs.tellg();
    if (total_len < 22) {
        if (error_out) *error_out = "Invalid or truncated zip archive";
        return false;
    }
    ifs.seekg(0);
    std::vector<uint8_t> archive(static_cast<size_t>(total_len));
    ifs.read(reinterpret_cast<char*>(archive.data()), static_cast<std::streamsize>(archive.size()));

    // Locate EOCD
    size_t eocd = std::string::npos;
    const size_t min_off = archive.size() > 65557 ? archive.size() - 65557 : 0;
    for (size_t pos = archive.size() - 22; ; --pos) {
        if (read_le32(archive.data() + pos) == 0x06054b50u) {
            eocd = pos;
            break;
        }
        if (pos == min_off) break;
    }
    if (eocd == std::string::npos) {
        if (error_out) *error_out = "Central directory not found in zip archive";
        return false;
    }

    const uint16_t num_entries = read_le16(archive.data() + eocd + 10);
    uint32_t cd_pos = read_le32(archive.data() + eocd + 16);

    std::error_code ec;
    std::filesystem::create_directories(destination_dir, ec);
    const auto canon_dest = std::filesystem::weakly_canonical(destination_dir, ec);

    for (uint16_t i = 0; i < num_entries; ++i) {
        if (cd_pos + 46 > archive.size() || read_le32(archive.data() + cd_pos) != 0x02014b50u) {
            if (error_out) *error_out = "Corrupt central directory entry";
            return false;
        }
        const uint16_t method     = read_le16(archive.data() + cd_pos + 10);
        const uint32_t expected_crc = read_le32(archive.data() + cd_pos + 16);
        const uint32_t comp_size  = read_le32(archive.data() + cd_pos + 20);
        const uint32_t uncomp_sz  = read_le32(archive.data() + cd_pos + 24);
        const uint16_t name_len   = read_le16(archive.data() + cd_pos + 28);
        const uint16_t extra_len  = read_le16(archive.data() + cd_pos + 30);
        const uint16_t comm_len   = read_le16(archive.data() + cd_pos + 32);
        const uint32_t lhoff      = read_le32(archive.data() + cd_pos + 42);

        if (cd_pos + 46 + name_len > archive.size()) return false;
        const std::string rel_name(reinterpret_cast<const char*>(archive.data() + cd_pos + 46), name_len);
        cd_pos += 46 + name_len + extra_len + comm_len;

        // Zip-slip path traversal guard
        const auto target_path = std::filesystem::weakly_canonical(destination_dir / PathUtils::from_utf8(rel_name), ec);
        std::string target_str = PathUtils::to_utf8(target_path);
        std::string root_str   = PathUtils::to_utf8(canon_dest);
        for (char& c : target_str) { if (c == '\\') c = '/'; }
        for (char& c : root_str)   { if (c == '\\') c = '/'; }
        if (target_str.rfind(root_str, 0) != 0) {
            if (error_out) *error_out = "Blocked unsafe zip entry path: " + rel_name;
            return false;
        }

        if (!rel_name.empty() && (rel_name.back() == '/' || rel_name.back() == '\\')) {
            std::filesystem::create_directories(target_path, ec);
            continue;
        }

        if (lhoff + 30 > archive.size() || read_le32(archive.data() + lhoff) != 0x04034b50u) {
            if (error_out) *error_out = "Corrupt local file header";
            return false;
        }
        const uint16_t lh_name_len  = read_le16(archive.data() + lhoff + 26);
        const uint16_t lh_extra_len = read_le16(archive.data() + lhoff + 28);
        const size_t data_off = static_cast<size_t>(lhoff) + 30 + lh_name_len + lh_extra_len;
        if (data_off + comp_size > archive.size()) {
            if (error_out) *error_out = "Truncated zip entry payload";
            return false;
        }

        std::vector<uint8_t> plain;
        if (method == 0) {
            plain.assign(archive.data() + data_off, archive.data() + data_off + comp_size);
        } else if (method == 8) {
            plain.reserve(uncomp_sz);
            if (!inflate_raw_deflate(archive.data() + data_off, comp_size, plain)) {
                if (error_out) *error_out = "DEFLATE decompression failed for " + rel_name;
                return false;
            }
        } else {
            if (error_out) *error_out = "Unsupported compression method in zip: " + std::to_string(method);
            return false;
        }

        if (crc32_compute(plain.data(), plain.size()) != expected_crc) {
            if (error_out) *error_out = "CRC-32 mismatch for " + rel_name;
            return false;
        }

        std::filesystem::create_directories(target_path.parent_path(), ec);
        std::ofstream out_file(target_path, std::ios::binary);
        if (!out_file) {
            if (error_out) *error_out = "Unable to write extracted file: " + PathUtils::to_utf8(target_path);
            return false;
        }
        if (!plain.empty()) {
            out_file.write(reinterpret_cast<const char*>(plain.data()), static_cast<std::streamsize>(plain.size()));
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// RotatingLogger
// ---------------------------------------------------------------------------

RotatingLogger::RotatingLogger(
    std::filesystem::path log_file_path,
    size_t max_bytes,
    int max_files,
    bool enabled)
    : log_path_(std::move(log_file_path)),
      max_bytes_(max_bytes),
      max_files_(max_files),
      enabled_(enabled) {}

void RotatingLogger::rotate_if_needed_unlocked() {
    if (log_path_.empty() || max_files_ <= 0) return;
    std::error_code ec;
    if (!std::filesystem::exists(log_path_, ec)) return;
    const auto sz = std::filesystem::file_size(log_path_, ec);
    if (ec || sz < max_bytes_) return;

    for (int i = max_files_ - 1; i >= 1; --i) {
        const auto older = PathUtils::from_utf8(PathUtils::to_utf8(log_path_) + "." + std::to_string(i));
        const auto newer = (i == 1) ? log_path_ : PathUtils::from_utf8(PathUtils::to_utf8(log_path_) + "." + std::to_string(i - 1));
        if (std::filesystem::exists(newer, ec)) {
            std::filesystem::remove(older, ec);
            std::filesystem::rename(newer, older, ec);
        }
    }
}

std::string RotatingLogger::redact_paths(std::string_view text) {
    std::string s(text);
    // Redact C:\Users\<username>\ or C:/Users/<username>/ and /home/<username>/
    auto redact_prefix = [&](std::string_view prefix_lower) {
        size_t pos = 0;
        while (pos < s.size()) {
            // Case-insensitive find for ASCII prefix
            size_t found = std::string::npos;
            for (size_t i = pos; i + prefix_lower.size() <= s.size(); ++i) {
                bool match = true;
                for (size_t k = 0; k < prefix_lower.size(); ++k) {
                    char c = s[i + k];
                    if (c == '/') c = '\\';
                    char p = prefix_lower[k];
                    if (p == '/') p = '\\';
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                    if (c != p) { match = false; break; }
                }
                if (match) { found = i; break; }
            }
            if (found == std::string::npos) break;
            const size_t user_start = found + prefix_lower.size();
            size_t user_end = user_start;
            while (user_end < s.size() && s[user_end] != '\\' && s[user_end] != '/' && s[user_end] != '"' && s[user_end] != '\n') {
                ++user_end;
            }
            if (user_end > user_start) {
                s.replace(user_start, user_end - user_start, "<user>");
                pos = user_start + 6;
            } else {
                pos = user_start + 1;
            }
        }
    };
    redact_prefix(":\\users\\");
    redact_prefix("/home/");
    return s;
}

std::filesystem::path RotatingLogger::daily_ops_log_path(const std::filesystem::path& logs_dir) {
    const std::time_t now = std::time(nullptr);
    std::tm tm_utc{};
#if defined(_WIN32)
    gmtime_s(&tm_utc, &now);
#else
    gmtime_r(&now, &tm_utc);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "ops-%Y%m%d.log", &tm_utc);
    return logs_dir / buf;
}

void RotatingLogger::log(std::string_view level, std::string_view component, std::string_view message) {
    if (!enabled_ || log_path_.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);

    std::error_code ec;
    std::filesystem::create_directories(log_path_.parent_path(), ec);
    rotate_if_needed_unlocked();

    const std::time_t now = std::time(nullptr);
    std::tm tm_utc{};
#if defined(_WIN32)
    gmtime_s(&tm_utc, &now);
#else
    gmtime_r(&now, &tm_utc);
#endif
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%SZ", &tm_utc);

    JsonValue entry = JsonValue::Object{};
    entry["ts"]        = std::string(ts);
    entry["level"]     = std::string(level);
    entry["component"] = std::string(component);
    entry["msg"]       = redact_paths(message);

    const std::string line = entry.dump(-1);
    crash::CrashCoordinator::instance().record_log_line(line);

    std::ofstream ofs(log_path_, std::ios::app | std::ios::binary);
    if (ofs) {
        ofs << line << "\n";
    }
}

void RotatingLogger::log_file_op(
    std::string_view op_name,
    const std::vector<std::string>& sources,
    std::string_view destination,
    uint32_t win32_or_hr_code,
    std::string_view detail) {
    if (!enabled_ || log_path_.empty()) return;
    std::string summary = std::string(op_name) + " count=" + std::to_string(sources.size());
    if (!sources.empty()) {
        summary += " src0=\"" + redact_paths(sources.front()) + "\"";
    }
    if (!destination.empty()) {
        summary += " dst=\"" + redact_paths(destination) + "\"";
    }
    char code_hex[24];
    std::snprintf(code_hex, sizeof(code_hex), "0x%08X", win32_or_hr_code);
    summary += std::string(" code=") + code_hex;
    if (!detail.empty()) {
        summary += " detail=\"" + redact_paths(detail) + "\"";
    }
    log(win32_or_hr_code == 0 ? "INFO" : "ERROR", "FileOps", summary);
}

// ---------------------------------------------------------------------------
// AppSettings (Schema v2 + automatic migration from v1)
// ---------------------------------------------------------------------------

bool AppSettings::from_json_string(std::string_view text, AppSettings& out, std::string* error_out) {
    JsonValue root;
    if (!JsonValue::parse(text, root, error_out)) return false;
    if (!root.is_object()) {
        if (error_out) *error_out = "settings.json root must be an object";
        return false;
    }
    AppSettings s;
    const int ver = static_cast<int>(root.get_int64("schemaVersion", 1));
    s.schema_version = 2; // Migrate v1 -> v2 seamlessly

    // Migrate old v0.0.1 theme names (`expstrap-original-1` -> `ember`, `expstrap-original-2` -> `deep-sea`, `crt-terminal` -> `terminal`, `macos-like` -> `macos-classic`, `gruvbox` -> `gruvbox-dark`)
    std::string tid = root.get_string("themeId", "ember");
    if (tid == "expstrap-original-1" || (ver == 1 && tid == "default")) tid = "ember";
    else if (tid == "expstrap-original-2") tid = "deep-sea";
    else if (tid == "crt-terminal") tid = "terminal";
    else if (tid == "macos-like") tid = "macos-classic";
    else if (tid == "gruvbox") tid = "gruvbox-dark";
    s.theme_id = tid;

    s.first_run_completed             = root.get_bool("firstRunCompleted", false);
    s.language                        = root.get_string("language", "en-US");
    s.startup_behavior                = root.get_string("startupBehavior", "open-home");
    s.restore_last_session            = root.get_bool("restoreLastSession", true);
    s.single_instance                 = root.get_bool("singleInstance", true);
    // One-time migration (v0.0.6): the old default-false persisted value performed no function in ≤0.0.5
    // (nothing enforced it), so honor it as unset instead of opt-out. Afterwards the explicit toggle wins.
    if (!root.contains("singleInstanceDefaultedOn")) {
        s.single_instance = true;
    }
    s.default_start_folder            = root.get_string("defaultStartFolder", "shell:Home");
    s.startup_splash                  = root.get_bool("startupSplash", false);

    s.density                         = root.get_string("density", "cozy");
    s.chrome_spacing                  = root.get_string("chromeSpacing", "relaxed");
    s.tab_width_mode                  = root.get_string("tabWidthMode", "full");
    s.tab_position                    = root.get_string("tabPosition", "top");
    s.sidebar_position                = root.get_string("sidebarPosition", "left");
    s.sidebar_width_px                = static_cast<int>(root.get_int64("sidebarWidthPx", 225));
    s.preview_position                = root.get_string("previewPosition", "right");
    s.preview_width_px                = static_cast<int>(root.get_int64("previewWidthPx", 295));
    s.font_override                   = root.get_string("fontOverride", "");
    s.font_size_override              = static_cast<int>(root.get_int64("fontSizeOverride", 0));
    s.icon_set                        = root.get_string("iconSet", "fluent");
    if (s.icon_set == "minimal") s.icon_set = "minimal-outline";
    s.backdrop_mode                   = root.get_string("backdropMode", "solid");
    s.show_sidebar                    = root.get_bool("showSidebar", true);
    s.show_sidebar_system             = root.get_bool("showSidebarSystem", true);
    s.show_sidebar_network            = root.get_bool("showSidebarNetwork", true);
    s.show_status_bar                 = root.get_bool("showStatusBar", true);
    s.show_toolbar                    = root.get_bool("showToolbar", true);
    s.custom_window_chrome            = root.get_bool("customWindowChrome", true);
    s.rounded_window_corners          = root.get_bool("roundedWindowCorners", true);
    s.ui_scale_percent                = static_cast<int>(root.get_int64("uiScalePercent", 100));
    s.toolbar_label_mode              = root.get_string("toolbarLabelMode", "icon-text");
    s.animations_enabled              = root.get_bool("animationsEnabled", true);
    s.animation_speed_pct             = static_cast<int>(root.get_int64("animationSpeedPct", 100));
    s.terminal_scanlines              = root.get_bool("terminalScanlines", false);
    s.terminal_blinking_cursor        = root.get_bool("terminalBlinkingCursor", false);
    s.accent_color_override           = root.get_string("accentColorOverride", "");
    s.adaptive_seed_hex               = root.get_string("adaptiveSeedHex", "#D97706");
    s.adaptive_preset                 = root.get_string("adaptivePreset", "auto");
    s.icon_recolor_enabled            = root.get_bool("iconRecolorEnabled", false);
    s.icon_recolor_source             = root.get_string("iconRecolorSource", "theme");
    s.icon_recolor_hex                = root.get_string("iconRecolorHex", "");

    s.folders_first                   = root.get_bool("foldersFirst", true);
    s.show_hidden_files               = root.get_bool("showHiddenFiles", false);
    s.show_system_files               = root.get_bool("showSystemFiles", false);
    s.show_file_extensions            = root.get_bool("showFileExtensions", true);
    s.show_full_path_in_title         = root.get_bool("showFullPathInTitle", false);
    s.single_click_to_open            = root.get_bool("singleClickToOpen", false);
    s.backspace_goes_up               = root.get_bool("backspaceGoesUp", true);
    s.delete_to_recycle_bin           = root.get_bool("deleteToRecycleBin", true);
    s.ask_before_permanent_delete     = root.get_bool("askBeforePermanentDelete", true);
    s.multi_delete_confirm_threshold  = static_cast<int>(root.get_int64("multiDeleteConfirmThreshold", 5));
    s.tree_auto_expand                = root.get_bool("treeAutoExpand", true);
    s.spacebar_quick_view             = root.get_bool("spacebarQuickView", true);
    s.spacebar_action                 = root.get_string("spacebarAction", "toggle-info");
    if (s.spacebar_action == "quick-view") s.spacebar_action = "toggle-info"; // 0.0.7: Quick View removed — folders/files preview in the right panel
    s.default_open_filter             = root.get_string("defaultOpenFilter", "all");
    s.remember_last_filter            = root.get_bool("rememberLastFilter", true);
    s.type_to_search                  = root.get_bool("typeToSearch", true);

    s.default_conflict_policy         = root.get_string("defaultConflictPolicy", "keep-both");
    s.auto_check_updates              = root.get_bool("autoCheckUpdates", true);
    s.update_snoozed_version          = root.get_string("updateSnoozedVersion", "");
    s.update_channel                  = root.get_string("updateChannel", "stable");
    if (s.update_channel != "stable" && s.update_channel != "prerelease") s.update_channel = "stable";
    s.use_windows_file_dialogs        = root.get_bool("useWindowsFileDialogs", false);
    s.copy_on_drag_same_drive         = root.get_bool("copyOnDragSameDrive", false);
    s.undo_history_limit              = static_cast<int>(root.get_int64("undoHistoryLimit", 50));
    s.verify_copy_checksum            = root.get_bool("verifyCopyChecksum", false);
    s.auto_apply_folder_templates     = root.get_bool("autoApplyFolderTemplates", true);

    s.enable_native_shell_menu        = root.get_bool("enableNativeShellMenu", true);
    s.run_shell_extensions_out_of_proc = root.get_bool("runShellExtensionsOutOfProc", true);
    s.submenu_open_mode               = root.get_string("submenuOpenMode", "hover-and-click");
    s.submenu_hover_delay_ms          = static_cast<int>(root.get_int64("submenuHoverDelayMs", 150));
    s.context_menu_max_width_px       = static_cast<int>(root.get_int64("contextMenuMaxWidthPx", 480));
    s.show_shell_menu_icons           = root.get_bool("showShellMenuIcons", true);

    s.show_preview_pane               = root.get_bool("showPreviewPane", true);
    s.preview_size_limit_mb           = static_cast<int>(root.get_int64("previewSizeLimitMb", 16));
    s.preview_images                  = root.get_bool("previewImages", true);
    s.preview_text_and_lrc            = root.get_bool("previewTextAndLrc", true);
    s.preview_video                   = root.get_bool("previewVideo", true);
    s.preview_audio_waveform          = root.get_bool("previewAudioWaveform", true);
    s.preview_pdf                     = root.get_bool("previewPdf", true);
    s.preview_fonts                   = root.get_bool("previewFonts", true);
    s.preview_archives                = root.get_bool("previewArchives", true);
    s.out_of_proc_preview_service     = root.get_bool("outOfProcPreviewService", true);

    s.use_everything_search           = root.get_bool("useEverythingSearch", true);
    s.use_windows_search_index        = root.get_bool("useWindowsSearchIndex", true);
    s.default_search_scope            = root.get_string("defaultSearchScope", "subfolders");
    s.default_search_filter           = root.get_string("defaultSearchFilter", "");
    s.search_max_results              = static_cast<int>(root.get_int64("searchMaxResults", 1500));

    s.thumbnail_cache_size_mb         = static_cast<int>(root.get_int64("thumbnailCacheSizeMb", 256));
    s.thumbnail_pregeneration         = root.get_bool("thumbnailPregeneration", true);
    s.folder_composite_thumbnails     = root.get_bool("folderCompositeThumbnails", true);
    s.lazy_folder_sizes               = root.get_bool("lazyFolderSizes", true);
    s.show_home_drive_sizes           = root.get_bool("showHomeDriveSizes", true);
    s.cache_location_mode             = root.get_string("cacheLocationMode", "portable");
    s.startup_prewarm                 = root.get_bool("startupPrewarm", true);

    s.plugins_enabled                 = root.get_bool("pluginsEnabled", true);
    s.plugin_developer_mode           = root.get_bool("pluginDeveloperMode", false);
    s.plugin_timeout_ms               = static_cast<int>(root.get_int64("pluginTimeoutMs", 15));

    s.default_file_manager_per_user   = root.get_bool("defaultFileManagerPerUser", false);
    s.intercept_win_e_hotkey          = root.get_bool("interceptWinEHotkey", false);
    s.replace_folder_double_click     = root.get_bool("replaceFolderDoubleClick", false);
    s.add_folder_context_verb         = root.get_bool("addFolderContextVerb", false);
    s.background_tray_mode            = root.get_bool("backgroundTrayMode", false);
    s.system_ifeo_redirect            = root.get_bool("systemIfeoRedirect", false);
    s.replace_file_dialogs            = root.get_bool("replaceFileDialogs", false);
    s.replace_file_dialogs_injection  = root.get_bool("replaceFileDialogsInjection", false);
    s.file_dialog_scope               = root.get_string("fileDialogScope", "open-and-save");
    s.dual_pane                       = root.get_bool("dualPane", false);
    s.always_on_top                   = root.get_bool("alwaysOnTop", false);
    s.enable_global_hotkey            = root.get_bool("enableGlobalHotkey", false);
    s.global_hotkey                   = root.get_string("globalHotkey", "Win+Shift+E");

    s.logging_enabled                 = root.get_bool("loggingEnabled", true);
    s.log_level                       = root.get_string("logLevel", "INFO");
    s.customize_mode_overlay          = root.get_bool("customizeModeOverlay", false);

    for (const auto& v : root.get("pinnedFolders").as_array()) {
        if (v.is_string()) s.pinned_folders.push_back(v.as_string());
    }
    for (const auto& v : root.get("recentFolders").as_array()) {
        if (v.is_string()) s.recent_folders.push_back(v.as_string());
    }
    for (const auto& v : root.get("homeCardOrder").as_array()) {
        if (v.is_string()) s.home_card_order.push_back(v.as_string());
    }
    for (const auto& v : root.get("homeHiddenCards").as_array()) {
        if (v.is_string()) s.home_hidden_cards.push_back(v.as_string());
    }
    if (root.contains("toolbarButtons") && root.get("toolbarButtons").is_array()) {
        std::vector<ToolbarButtonSpec> tbs;
        for (const auto& tv : root.get("toolbarButtons").as_array()) {
            if (tv.is_object()) tbs.push_back(ToolbarButtonSpec::from_json(tv));
        }
        if (!tbs.empty()) s.toolbar_buttons = std::move(tbs);
    }
    if (root.contains("sftpProfiles") && root.get("sftpProfiles").is_array()) {
        for (const auto& sv : root.get("sftpProfiles").as_array()) {
            if (sv.is_object()) s.sftp_profiles.push_back(remote::SftpProfile::from_json(sv));
        }
    }
    if (root.contains("approvedPluginHashes") && root.get("approvedPluginHashes").is_object()) {
        for (const auto& [k, v] : root.get("approvedPluginHashes").as_object()) {
            if (v.is_string()) s.approved_plugin_hashes[k] = v.as_string();
        }
    }
    if (root.contains("customSidebarGroups") && root.get("customSidebarGroups").is_array()) {
        // §10 (v0.0.7): user-created sidebar groups.
        for (const auto& v : root.get("customSidebarGroups").as_array()) {
            if (!v.is_object()) continue;
            CustomSidebarGroup g;
            g.id        = v.get_string("id", "");
            g.title     = v.get_string("title", "Custom Group");
            g.icon      = v.get_string("icon", "folder");
            g.visible   = v.get_bool("visible", true);
            g.collapsed = v.get_bool("collapsed", false);
            if (v.contains("paths") && v.get("paths").is_array()) {
                for (const auto& pth : v.get("paths").as_array()) {
                    if (pth.is_string()) g.paths.push_back(pth.as_string());
                }
            }
            if (g.id.empty()) {
                static uint64_t restored_seq = 0;
                g.id = std::string("cg-restored-") + std::to_string(++restored_seq);
            }
            s.custom_sidebar_groups.push_back(std::move(g));
        }
    }
    if (root.contains("folderMemory") && root.get("folderMemory").is_object()) {
        for (const auto& [k, v] : root.get("folderMemory").as_object()) {
            if (!v.is_object()) continue;
            FolderMemoryEntry e;
            e.column     = v.get_string("column", "");
            e.ascending  = v.get_bool("ascending", true);
            e.filter     = v.get_string("filter", "");
            e.view       = v.get_string("view", "");
            e.touched_ms = v.get_int64("touched", 0);
            if (!e.column.empty() || !e.filter.empty() || !e.view.empty()) s.folder_memory[k] = std::move(e);
        }
    } else if (root.contains("perFolderFilters") && root.get("perFolderFilters").is_object()) {
        // §3.8 (0.0.7): migrate the legacy filter-only map (v <= 0.0.6) into folder_memory.
        for (const auto& [k, v] : root.get("perFolderFilters").as_object()) {
            if (v.is_string()) {
                FolderMemoryEntry e;
                e.filter = v.as_string();
                s.folder_memory[k] = std::move(e);
            }
        }
    }
    if (root.contains("folderIconOverrides") && root.get("folderIconOverrides").is_object()) {
        for (const auto& [k, v] : root.get("folderIconOverrides").as_object()) {
            if (v.is_string()) s.folder_icon_overrides[k] = v.as_string();
        }
    }
    out = std::move(s);
    return true;
}

std::string AppSettings::to_json_string(int indent) const {
    JsonValue root = JsonValue::Object{};
    root["schemaVersion"]              = static_cast<int64_t>(schema_version);
    root["firstRunCompleted"]          = first_run_completed;
    root["language"]                   = language;
    root["startupBehavior"]            = startup_behavior;
    root["restoreLastSession"]         = restore_last_session;
    root["singleInstance"]             = single_instance;
    root["singleInstanceDefaultedOn"]   = true;
    root["defaultStartFolder"]         = default_start_folder;
    root["startupSplash"]              = startup_splash;

    root["themeId"]                    = theme_id;
    root["density"]                    = density;
    root["chromeSpacing"]              = chrome_spacing;
    root["tabWidthMode"]               = tab_width_mode;
    root["tabPosition"]                = tab_position;
    root["sidebarPosition"]            = sidebar_position;
    root["sidebarWidthPx"]             = static_cast<int64_t>(sidebar_width_px);
    root["previewPosition"]            = preview_position;
    root["previewWidthPx"]             = static_cast<int64_t>(preview_width_px);
    root["fontOverride"]               = font_override;
    root["fontSizeOverride"]           = static_cast<int64_t>(font_size_override);
    root["iconSet"]                    = icon_set;
    root["backdropMode"]               = backdrop_mode;
    root["showSidebar"]                = show_sidebar;
    root["showSidebarSystem"]          = show_sidebar_system;
    root["showSidebarNetwork"]         = show_sidebar_network;
    root["showStatusBar"]              = show_status_bar;
    root["showToolbar"]                = show_toolbar;
    root["customWindowChrome"]         = custom_window_chrome;
    root["roundedWindowCorners"]       = rounded_window_corners;
    root["uiScalePercent"]             = static_cast<int64_t>(ui_scale_percent);
    root["toolbarLabelMode"]           = toolbar_label_mode;
    root["animationsEnabled"]          = animations_enabled;
    root["animationSpeedPct"]          = static_cast<int64_t>(animation_speed_pct);
    root["terminalScanlines"]          = terminal_scanlines;
    root["terminalBlinkingCursor"]     = terminal_blinking_cursor;
    root["accentColorOverride"]        = accent_color_override;
    root["adaptiveSeedHex"]            = adaptive_seed_hex;
    root["adaptivePreset"]             = adaptive_preset;
    root["iconRecolorEnabled"]          = icon_recolor_enabled;
    root["iconRecolorSource"]           = icon_recolor_source;
    root["iconRecolorHex"]              = icon_recolor_hex;

    root["foldersFirst"]               = folders_first;
    root["showHiddenFiles"]            = show_hidden_files;
    root["showSystemFiles"]            = show_system_files;
    root["showFileExtensions"]         = show_file_extensions;
    root["showFullPathInTitle"]        = show_full_path_in_title;
    root["singleClickToOpen"]          = single_click_to_open;
    root["backspaceGoesUp"]            = backspace_goes_up;
    root["deleteToRecycleBin"]         = delete_to_recycle_bin;
    root["askBeforePermanentDelete"]   = ask_before_permanent_delete;
    root["multiDeleteConfirmThreshold"]= static_cast<int64_t>(multi_delete_confirm_threshold);
    root["treeAutoExpand"]             = tree_auto_expand;
    root["spacebarQuickView"]          = spacebar_quick_view;
    root["spacebarAction"]             = spacebar_action;
    root["defaultOpenFilter"]          = default_open_filter;
    root["rememberLastFilter"]         = remember_last_filter;
    root["typeToSearch"]               = type_to_search;

    root["defaultConflictPolicy"]      = default_conflict_policy;
    root["autoCheckUpdates"]          = auto_check_updates;
    root["updateSnoozedVersion"]      = update_snoozed_version;
    root["updateChannel"]            = update_channel;
    root["useWindowsFileDialogs"]      = use_windows_file_dialogs;
    root["copyOnDragSameDrive"]        = copy_on_drag_same_drive;
    root["undoHistoryLimit"]           = static_cast<int64_t>(undo_history_limit);
    root["verifyCopyChecksum"]         = verify_copy_checksum;
    root["autoApplyFolderTemplates"]   = auto_apply_folder_templates;

    root["enableNativeShellMenu"]      = enable_native_shell_menu;
    root["runShellExtensionsOutOfProc"]= run_shell_extensions_out_of_proc;
    root["submenuOpenMode"]            = submenu_open_mode;
    root["submenuHoverDelayMs"]        = static_cast<int64_t>(submenu_hover_delay_ms);
    root["contextMenuMaxWidthPx"]      = static_cast<int64_t>(context_menu_max_width_px);
    root["showShellMenuIcons"]         = show_shell_menu_icons;

    root["showPreviewPane"]            = show_preview_pane;
    root["previewSizeLimitMb"]         = static_cast<int64_t>(preview_size_limit_mb);
    root["previewImages"]              = preview_images;
    root["previewTextAndLrc"]          = preview_text_and_lrc;
    root["previewVideo"]               = preview_video;
    root["previewAudioWaveform"]       = preview_audio_waveform;
    root["previewPdf"]                 = preview_pdf;
    root["previewFonts"]               = preview_fonts;
    root["previewArchives"]            = preview_archives;
    root["outOfProcPreviewService"]    = out_of_proc_preview_service;

    root["useEverythingSearch"]        = use_everything_search;
    root["useWindowsSearchIndex"]      = use_windows_search_index;
    root["defaultSearchScope"]         = default_search_scope;
    root["defaultSearchFilter"]        = default_search_filter;
    root["searchMaxResults"]           = static_cast<int64_t>(search_max_results);

    root["thumbnailCacheSizeMb"]       = static_cast<int64_t>(thumbnail_cache_size_mb);
    root["thumbnailPregeneration"]     = thumbnail_pregeneration;
    root["folderCompositeThumbnails"]  = folder_composite_thumbnails;
    root["lazyFolderSizes"]            = lazy_folder_sizes;
    root["showHomeDriveSizes"]         = show_home_drive_sizes;
    root["cacheLocationMode"]          = cache_location_mode;
    root["startupPrewarm"]             = startup_prewarm;

    root["pluginsEnabled"]             = plugins_enabled;
    root["pluginDeveloperMode"]        = plugin_developer_mode;
    root["pluginTimeoutMs"]            = static_cast<int64_t>(plugin_timeout_ms);

    root["defaultFileManagerPerUser"]  = default_file_manager_per_user;
    root["interceptWinEHotkey"]        = intercept_win_e_hotkey;
    root["replaceFolderDoubleClick"]   = replace_folder_double_click;
    root["addFolderContextVerb"]       = add_folder_context_verb;
    root["backgroundTrayMode"]         = background_tray_mode;
    root["systemIfeoRedirect"]         = system_ifeo_redirect;
    root["replaceFileDialogs"]         = replace_file_dialogs;
    root["replaceFileDialogsInjection"] = replace_file_dialogs_injection;
    root["fileDialogScope"]            = file_dialog_scope;
    root["dualPane"]                   = dual_pane;
    root["alwaysOnTop"]                = always_on_top;
    root["enableGlobalHotkey"]         = enable_global_hotkey;
    root["globalHotkey"]               = global_hotkey;

    root["loggingEnabled"]             = logging_enabled;
    root["logLevel"]                   = log_level;
    root["customizeModeOverlay"]       = customize_mode_overlay;

    JsonValue::Array pinned;
    for (const auto& p : pinned_folders) pinned.emplace_back(p);
    root["pinnedFolders"] = std::move(pinned);

    JsonValue::Array recent;
    for (const auto& r : recent_folders) recent.emplace_back(r);
    root["recentFolders"] = std::move(recent);

    JsonValue::Array hco;
    for (const auto& r : home_card_order) hco.emplace_back(r);
    root["homeCardOrder"] = std::move(hco);
    JsonValue::Array hhc;
    for (const auto& r : home_hidden_cards) hhc.emplace_back(r);
    root["homeHiddenCards"] = std::move(hhc);

    JsonValue::Array tbs;
    for (const auto& b : toolbar_buttons) tbs.push_back(b.to_json());
    root["toolbarButtons"] = std::move(tbs);

    JsonValue::Array sftps;
    for (const auto& sp : sftp_profiles) sftps.push_back(sp.to_json());
    root["sftpProfiles"] = std::move(sftps);

    JsonValue aph = JsonValue::Object{};
    for (const auto& [k, v] : approved_plugin_hashes) aph[k] = v;
    root["approvedPluginHashes"] = std::move(aph);

    // §3.8 (0.0.7): persist the per-folder memory. The map is capped at kFolderMemoryCap at touch
    // time (see MainViewModel::touch_folder_memory_), so to_json_string stays const-clean.
    JsonValue fm = JsonValue::Object{};
    for (const auto& [k, v] : folder_memory) {
        JsonValue e = JsonValue::Object{};
        e["column"]    = v.column;
        e["ascending"] = v.ascending;
        e["filter"]    = v.filter;
        e["view"]      = v.view;
        e["touched"]   = v.touched_ms;
        fm[k] = std::move(e);
    }
    root["folderMemory"] = std::move(fm);

    JsonValue::Array csg;
    for (const auto& g : custom_sidebar_groups) {
        JsonValue j = JsonValue::Object{};
        j["id"]        = g.id;
        j["title"]     = g.title;
        j["icon"]      = g.icon;
        j["visible"]   = g.visible;
        j["collapsed"] = g.collapsed;
        JsonValue::Array pa;
        for (const auto& pth : g.paths) pa.emplace_back(pth);
        j["paths"] = std::move(pa);
        csg.push_back(std::move(j));
    }
    root["customSidebarGroups"] = std::move(csg);

    JsonValue fio = JsonValue::Object{};
    for (const auto& [k, v] : folder_icon_overrides) fio[k] = v;
    root["folderIconOverrides"] = std::move(fio);

    return root.dump(indent);
}

} // namespace expstrap::core
