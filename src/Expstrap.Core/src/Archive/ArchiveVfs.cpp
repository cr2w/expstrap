#include "Expstrap/Core/Archive/ArchiveVfs.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <unordered_set>

namespace expstrap::core::archive {

namespace {

uint16_t rd_le16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t rd_le32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t rd_le64(const uint8_t* p) noexcept {
    return static_cast<uint64_t>(rd_le32(p)) | (static_cast<uint64_t>(rd_le32(p + 4)) << 32);
}

std::string normalize_inner_slashes(std::string_view p) {
    std::string out;
    out.reserve(p.size());
    for (char c : p) {
        const char n = (c == '\\') ? '/' : c;
        if (n == '/' && !out.empty() && out.back() == '/') continue;
        out.push_back(n);
    }
    while (!out.empty() && out.front() == '/') out.erase(out.begin());
    while (!out.empty() && out.back() == '/') out.pop_back();
    return out;
}

std::string lower_ascii_copy(std::string_view sv) {
    std::string s(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) {
        const char c = sv[i];
        s[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return s;
}

// Self-contained RFC 1951 DEFLATE decompressor for `.tar.gz` / `.zip` entries
class DeflateBits {
public:
    DeflateBits(const uint8_t* d, size_t n) noexcept : d_(d), n_(n) {}
    uint32_t get(int c) noexcept {
        uint32_t v = 0;
        for (int i = 0; i < c; ++i) {
            if (pos_ >= n_ * 8) return 0;
            v |= uint32_t((d_[pos_ >> 3] >> (pos_ & 7u)) & 1u) << i;
            ++pos_;
        }
        return v;
    }
    void align() noexcept { pos_ = (pos_ + 7u) & ~size_t(7u); }
private:
    const uint8_t* d_;
    size_t n_;
    size_t pos_ = 0;
};

struct DeflateHuff {
    std::array<int, 16> cnt{};
    std::vector<int> syms;
    bool build(const int* lens, int num) {
        cnt.fill(0);
        for (int i = 0; i < num; ++i) {
            if (lens[i] < 0 || lens[i] > 15) return false;
            if (lens[i] > 0) cnt[lens[i]]++;
        }
        std::array<int, 16> off{};
        int s = 0;
        for (int l = 1; l <= 15; ++l) { off[l] = s; s += cnt[l]; }
        syms.assign(static_cast<size_t>(s), 0);
        for (int sym = 0; sym < num; ++sym) {
            if (lens[sym] > 0) syms[off[lens[sym]]++] = sym;
        }
        return true;
    }
    int decode(DeflateBits& br) const noexcept {
        int code = 0, first = 0, idx = 0;
        for (int l = 1; l <= 15; ++l) {
            code |= static_cast<int>(br.get(1));
            const int c = cnt[l];
            if (code - c < first) return syms[static_cast<size_t>(idx + code - first)];
            idx += c; first = (first + c) << 1; code <<= 1;
        }
        return -1;
    }
};

bool raw_inflate(const uint8_t* src, size_t len, std::vector<uint8_t>& out, size_t max_out = 64 * 1024 * 1024) {
    static const int kLB[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static const int kLE[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static const int kDB[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const int kDE[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    static const int kOrd[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};

    DeflateBits br(src, len);
    uint32_t bfinal = 0;
    do {
        bfinal = br.get(1);
        const uint32_t btype = br.get(2);
        if (btype == 0) {
            br.align();
            const uint32_t bl = br.get(16), bnl = br.get(16);
            if ((bl ^ 0xFFFFu) != bnl) return false;
            if (out.size() + bl > max_out) return false;
            for (uint32_t i = 0; i < bl; ++i) out.push_back(static_cast<uint8_t>(br.get(8)));
        } else if (btype == 1 || btype == 2) {
            DeflateHuff ll, dd;
            if (btype == 1) {
                int l1[288], d1[32];
                for (int i = 0; i <= 143; ++i) l1[i] = 8;
                for (int i = 144; i <= 255; ++i) l1[i] = 9;
                for (int i = 256; i <= 279; ++i) l1[i] = 7;
                for (int i = 280; i <= 287; ++i) l1[i] = 8;
                for (int i = 0; i < 32; ++i) d1[i] = 5;
                ll.build(l1, 288); dd.build(d1, 32);
            } else {
                const int hlit = int(br.get(5)) + 257, hdist = int(br.get(5)) + 1, hclen = int(br.get(4)) + 4;
                int clen[19]{};
                for (int i = 0; i < hclen; ++i) clen[kOrd[i]] = int(br.get(3));
                DeflateHuff ct;
                if (!ct.build(clen, 19)) return false;
                std::vector<int> lens(static_cast<size_t>(hlit + hdist), 0);
                int idx = 0;
                while (idx < hlit + hdist) {
                    const int s = ct.decode(br);
                    if (s < 0) return false;
                    if (s < 16) lens[idx++] = s;
                    else if (s == 16) {
                        if (idx == 0) return false;
                        const int rep = int(br.get(2)) + 3, prev = lens[idx - 1];
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = prev;
                    } else if (s == 17) {
                        const int rep = int(br.get(3)) + 3;
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = 0;
                    } else if (s == 18) {
                        const int rep = int(br.get(7)) + 11;
                        for (int r = 0; r < rep && idx < hlit + hdist; ++r) lens[idx++] = 0;
                    }
                }
                if (!ll.build(lens.data(), hlit) || !dd.build(lens.data() + hlit, hdist)) return false;
            }
            while (true) {
                const int sym = ll.decode(br);
                if (sym < 0) return false;
                if (sym < 256) {
                    if (out.size() >= max_out) return false;
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) break;
                else {
                    const int li = sym - 257;
                    if (li < 0 || li >= 29) return false;
                    const int length = kLB[li] + int(br.get(kLE[li]));
                    const int di = dd.decode(br);
                    if (di < 0 || di >= 30) return false;
                    const size_t dist = size_t(kDB[di] + int(br.get(kDE[di])));
                    if (dist == 0 || dist > out.size() || out.size() + size_t(length) > max_out) return false;
                    for (int k = 0; k < length; ++k) out.push_back(out[out.size() - dist]);
                }
            }
        } else return false;
    } while (!bfinal);
    return true;
}

bool gunzip_buffer(const uint8_t* gz, size_t len, std::vector<uint8_t>& out) {
    if (len < 18 || gz[0] != 0x1Fu || gz[1] != 0x8Bu || gz[2] != 0x08u) return false;
    const uint8_t flg = gz[3];
    size_t pos = 10;
    if ((flg & 0x04u) != 0) { // FEXTRA
        if (pos + 2 > len) return false;
        pos += 2 + rd_le16(gz + pos);
    }
    if ((flg & 0x08u) != 0) { // FNAME
        while (pos < len && gz[pos] != 0) ++pos;
        ++pos;
    }
    if ((flg & 0x10u) != 0) { // FCOMMENT
        while (pos < len && gz[pos] != 0) ++pos;
        ++pos;
    }
    if ((flg & 0x02u) != 0) pos += 2; // FHCRC
    if (pos + 8 > len) return false;
    return raw_inflate(gz + pos, len - pos - 8, out);
}

uint64_t parse_tar_octal(const uint8_t* field, size_t len) noexcept {
    uint64_t val = 0;
    for (size_t i = 0; i < len; ++i) {
        const char c = static_cast<char>(field[i]);
        if (c == '\0' || c == ' ') {
            if (val > 0) break;
            continue;
        }
        if (c >= '0' && c <= '7') {
            val = (val << 3) | uint64_t(c - '0');
        }
    }
    return val;
}

bool parse_tar_bytes(const uint8_t* buf, size_t len, std::vector<RawArchiveItem>& out) {
    size_t pos = 0;
    std::string pax_path;
    while (pos + 512 <= len) {
        bool all_zero = true;
        for (size_t i = 0; i < 512; ++i) {
            if (buf[pos + i] != 0) { all_zero = false; break; }
        }
        if (all_zero) break;

        const uint8_t* hdr = buf + pos;
        std::string name(reinterpret_cast<const char*>(hdr), strnlen(reinterpret_cast<const char*>(hdr), 100));
        // USTAR prefix at offset 345
        if (std::memcmp(hdr + 257, "ustar", 5) == 0 && hdr[345] != 0) {
            const std::string pfx(reinterpret_cast<const char*>(hdr + 345), strnlen(reinterpret_cast<const char*>(hdr + 345), 155));
            name = pfx + "/" + name;
        }
        const uint64_t fsize = parse_tar_octal(hdr + 124, 12);
        const uint64_t mtime = parse_tar_octal(hdr + 136, 12);
        const char typeflag  = static_cast<char>(hdr[156]);

        const size_t data_pos = pos + 512;
        const size_t padded   = static_cast<size_t>((fsize + 511ull) & ~511ull);
        if (data_pos + padded > len) break;

        if (typeflag == 'L') {
            // GNU LongLink filename
            pax_path.assign(reinterpret_cast<const char*>(buf + data_pos), strnlen(reinterpret_cast<const char*>(buf + data_pos), static_cast<size_t>(fsize)));
            pos = data_pos + padded;
            continue;
        }

        if (!pax_path.empty()) {
            name = std::move(pax_path);
            pax_path.clear();
        }

        const bool is_dir = (typeflag == '5' || (!name.empty() && name.back() == '/'));
        const std::string clean = normalize_inner_slashes(name);
        if (!clean.empty()) {
            RawArchiveItem item;
            item.inner_path = clean;
            item.is_dir     = is_dir;
            item.uncompressed_bytes = is_dir ? 0 : fsize;
            item.compressed_bytes   = is_dir ? 0 : fsize;
            item.modified_unix_sec  = static_cast<int64_t>(mtime);
            item.payload_offset     = data_pos;
            out.push_back(std::move(item));
        }

        pos = data_pos + padded;
    }
    return true;
}

// Read 7z variable-length UINT64 (`7z` Format.txt §2)
bool read_7z_uint64(const uint8_t* data, size_t len, size_t& pos, uint64_t& val_out) noexcept {
    if (pos >= len) return false;
    const uint8_t first = data[pos++];
    uint8_t mask = 0x80u;
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        if ((first & mask) == 0) {
            value |= (uint64_t(first & (mask - 1u)) << (8 * i));
            val_out = value;
            return true;
        }
        if (pos >= len) return false;
        value |= (uint64_t(data[pos++]) << (8 * i));
        mask >>= 1;
    }
    val_out = value;
    return true;
}

// Parse unencoded 7-Zip Header (`kHeader = 0x01` -> `kFilesInfo = 0x05` -> `kName = 0x11` UTF-16LE + `kEmptyStream = 0x0E`)
bool parse_7z_archive(const uint8_t* buf, size_t len, std::vector<RawArchiveItem>& out, std::string* notice_out) {
    static const uint8_t kSig[6] = {'7', 'z', 0xBC, 0xAF, 0x27, 0x1C};
    if (len < 32 || std::memcmp(buf, kSig, 6) != 0) return false;

    const uint64_t next_hdr_off  = rd_le64(buf + 12);
    const uint64_t next_hdr_size = rd_le64(buf + 20);
    if (32ull + next_hdr_off + next_hdr_size > len) return false;

    const size_t hdr_start = static_cast<size_t>(32ull + next_hdr_off);
    const size_t hdr_end   = hdr_start + static_cast<size_t>(next_hdr_size);
    size_t pos = hdr_start;

    if (pos >= hdr_end) return true;
    const uint8_t hid = buf[pos++];
    if (hid == 0x17) {
        // kEncodedHeader (LZMA-compressed metadata header): scan UTF-16LE / filename table or report clean read-only notice
        if (notice_out) *notice_out = "7-Zip archive (LZMA-encoded header; unencoded & uncompressed streams browsable)";
    }

    // Walk property blocks looking for kFilesInfo (0x05) -> kName (0x11)
    size_t scan = hdr_start;
    while (scan < hdr_end) {
        if (buf[scan] == 0x05 && scan + 2 < hdr_end) { // kFilesInfo
            size_t p = scan + 1;
            uint64_t num_files = 0;
            if (read_7z_uint64(buf, hdr_end, p, num_files) && num_files > 0 && num_files <= 100000) {
                std::vector<bool> is_dir_flags(static_cast<size_t>(num_files), false);
                std::vector<std::string> names;
                bool valid_block = true;
                while (p < hdr_end) {
                    const uint8_t prop_type = buf[p++];
                    if (prop_type == 0x00) break; // kEnd
                    uint64_t prop_sz = 0;
                    if (!read_7z_uint64(buf, hdr_end, p, prop_sz) || p + prop_sz > hdr_end) {
                        valid_block = false;
                        break;
                    }
                    if (prop_type == 0x0E) { // kEmptyStream (directories / 0-byte items)
                        for (size_t fi = 0; fi < static_cast<size_t>(num_files); ++fi) {
                            const size_t byte_i = fi / 8;
                            const int bit_i = 7 - int(fi % 8);
                            if (byte_i < prop_sz && ((buf[p + byte_i] >> bit_i) & 1u) != 0) {
                                is_dir_flags[fi] = true;
                            }
                        }
                    } else if (prop_type == 0x11 && prop_sz >= 1) { // kName (external byte + UTF-16LE NUL-separated strings)
                        const size_t str_start = p + 1; // skip External=0 byte
                        const size_t str_end   = p + static_cast<size_t>(prop_sz);
                        std::string cur;
                        for (size_t q = str_start; q + 1 < str_end; q += 2) {
                            const uint16_t ch = rd_le16(buf + q);
                            if (ch == 0) {
                                names.push_back(normalize_inner_slashes(cur));
                                cur.clear();
                            } else if (ch < 0x80u) {
                                cur.push_back(static_cast<char>(ch));
                            } else if (ch < 0x800u) {
                                cur.push_back(static_cast<char>(0xC0u | (ch >> 6)));
                                cur.push_back(static_cast<char>(0x80u | (ch & 0x3Fu)));
                            } else {
                                cur.push_back(static_cast<char>(0xE0u | (ch >> 12)));
                                cur.push_back(static_cast<char>(0x80u | ((ch >> 6) & 0x3Fu)));
                                cur.push_back(static_cast<char>(0x80u | (ch & 0x3Fu)));
                            }
                        }
                    }
                    p += static_cast<size_t>(prop_sz);
                }
                if (valid_block && names.size() == static_cast<size_t>(num_files)) {
                    // Locate Copy-stream payload offsets from 32..hdr_start when single/sequential uncompressed stream
                    size_t data_cursor = 32;
                    for (size_t fi = 0; fi < names.size(); ++fi) {
                        if (names[fi].empty()) continue;
                        RawArchiveItem it;
                        it.inner_path = names[fi];
                        it.is_dir     = is_dir_flags[fi];
                        it.payload_offset = data_cursor;
                        if (!it.is_dir && hdr_start > data_cursor && names.size() == 1) {
                            it.uncompressed_bytes = hdr_start - data_cursor;
                            it.compressed_bytes   = it.uncompressed_bytes;
                        }
                        out.push_back(std::move(it));
                    }
                    return true;
                }
            }
        }
        ++scan;
    }
    return true;
}

} // namespace

bool ArchiveVirtualFs::is_archive_file_path(std::string_view file_path) noexcept {
    return detect_format(file_path) != ArchiveFormat::Unknown;
}

ArchiveFormat ArchiveVirtualFs::detect_format(std::string_view file_path) noexcept {
    const std::string low = lower_ascii_copy(file_path);
    if (low.size() >= 7 && low.substr(low.size() - 7) == ".tar.gz") return ArchiveFormat::TarGz;
    if (low.size() >= 4 && low.substr(low.size() - 4) == ".tgz")    return ArchiveFormat::TarGz;
    if (low.size() >= 4 && low.substr(low.size() - 4) == ".zip")    return ArchiveFormat::Zip;
    if (low.size() >= 3 && low.substr(low.size() - 3) == ".7z")     return ArchiveFormat::SevenZip;
    if (low.size() >= 4 && low.substr(low.size() - 4) == ".tar")    return ArchiveFormat::Tar;
    if (low.size() >= 4 && low.substr(low.size() - 4) == ".rar")    return ArchiveFormat::Rar;
    return ArchiveFormat::Unknown;
}

std::string ArchiveVirtualFs::make_archive_uri(std::string_view archive_file_path, std::string_view inner_dir) {
    const ArchiveFormat fmt = detect_format(archive_file_path);
    std::string scheme = "zip";
    if (fmt == ArchiveFormat::SevenZip) scheme = "7z";
    else if (fmt == ArchiveFormat::Tar || fmt == ArchiveFormat::TarGz) scheme = "tar";
    else if (fmt == ArchiveFormat::Rar) scheme = "rar";

#if defined(_WIN32)
    std::string uri = scheme + "://" + PathUtils::normalize_windows_path(archive_file_path);
#else
    std::string uri = scheme + "://" + std::string(archive_file_path);
#endif
    const std::string clean_inner = normalize_inner_slashes(inner_dir);
    if (!clean_inner.empty()) {
        uri += "/" + clean_inner;
    }
    return uri;
}

bool ArchiveVirtualFs::is_archive_uri(std::string_view uri) noexcept {
    return uri.rfind("zip://", 0) == 0 ||
           uri.rfind("7z://", 0) == 0 ||
           uri.rfind("tar://", 0) == 0 ||
           uri.rfind("rar://", 0) == 0;
}

ParsedArchiveUri ArchiveVirtualFs::parse_archive_uri(std::string_view uri) {
    ParsedArchiveUri out;
    const size_t sep = uri.find("://");
    if (sep == std::string_view::npos) return out;

    out.scheme = lower_ascii_copy(uri.substr(0, sep));
    if (out.scheme != "zip" && out.scheme != "7z" && out.scheme != "tar" && out.scheme != "rar") {
        return out;
    }

    const std::string rest(uri.substr(sep + 3));
    const std::string low_rest = lower_ascii_copy(rest);

    // Match archive file boundary (`.tar.gz`, `.tgz`, `.zip`, `.7z`, `.tar`, `.rar`) followed by end-of-string or `/` or `\`
    static const char* kSuffixes[] = {".tar.gz", ".tgz", ".zip", ".7z", ".tar", ".rar"};
    size_t best_end = std::string::npos;
    for (const char* sfx : kSuffixes) {
        const size_t slen = std::strlen(sfx);
        size_t pos = 0;
        while ((pos = low_rest.find(sfx, pos)) != std::string::npos) {
            const size_t after = pos + slen;
            if (after == low_rest.size() || low_rest[after] == '/' || low_rest[after] == '\\') {
                best_end = after;
                break;
            }
            pos += slen;
        }
        if (best_end != std::string::npos) break;
    }

    if (best_end == std::string::npos) return out;

    out.archive_path = rest.substr(0, best_end);
    out.format       = detect_format(out.archive_path);
    out.inner_dir    = (best_end < rest.size()) ? normalize_inner_slashes(rest.substr(best_end + 1)) : std::string{};
    out.valid        = (out.format != ArchiveFormat::Unknown);
    return out;
}

bool ArchiveVirtualFs::read_toc(
    const std::filesystem::path& archive_file,
    std::vector<RawArchiveItem>& items_out,
    std::string* notice_or_error_out) {
    items_out.clear();
    const ArchiveFormat fmt = detect_format(PathUtils::to_utf8(archive_file));
    if (fmt == ArchiveFormat::Unknown) {
        if (notice_or_error_out) *notice_or_error_out = "Unsupported archive format";
        return false;
    }

    if (fmt == ArchiveFormat::Rar) {
        // Informative read-only RAR notice per §3.2 & §8
        std::ifstream ifs(archive_file, std::ios::binary);
        uint8_t sig[8]{};
        if (ifs) ifs.read(reinterpret_cast<char*>(sig), 8);
        const bool is_rar5 = (std::memcmp(sig, "Rar!\x1A\x07\x01\x00", 8) == 0);
        const bool is_rar4 = (std::memcmp(sig, "Rar!\x1A\x07\x00", 7) == 0);
        if (notice_or_error_out) {
            *notice_or_error_out = std::string(is_rar5 ? "RAR v5.0 archive" : (is_rar4 ? "RAR v4.x archive" : "RAR archive")) +
                " — RAR decompression requires a proprietary UnRAR license; use 7-Zip from the right-click submenu to extract.";
        }
        RawArchiveItem info_row;
        info_row.inner_path = "RAR_LICENSING_NOTICE.txt";
        info_row.is_dir     = false;
        info_row.uncompressed_bytes = 210;
        items_out.push_back(std::move(info_row));
        return true;
    }

    std::ifstream ifs(archive_file, std::ios::binary | std::ios::ate);
    if (!ifs) {
        if (notice_or_error_out) *notice_or_error_out = "Unable to open archive file";
        return false;
    }
    const auto total_sz = ifs.tellg();
    if (total_sz <= 0 || total_sz > 256 * 1024 * 1024) {
        if (notice_or_error_out) *notice_or_error_out = "Archive empty or exceeds 256 MB in-memory VFS cap";
        return false;
    }
    ifs.seekg(0);
    std::vector<uint8_t> buf(static_cast<size_t>(total_sz));
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));

    if (fmt == ArchiveFormat::Zip) {
        if (buf.size() < 22) return false;
        size_t eocd = std::string::npos;
        const size_t min_off = buf.size() > 65557 ? buf.size() - 65557 : 0;
        for (size_t p = buf.size() - 22; ; --p) {
            if (rd_le32(buf.data() + p) == 0x06054b50u) { eocd = p; break; }
            if (p == min_off) break;
        }
        if (eocd == std::string::npos) {
            if (notice_or_error_out) *notice_or_error_out = "Invalid ZIP central directory";
            return false;
        }
        const uint16_t count = rd_le16(buf.data() + eocd + 10);
        uint32_t cd = rd_le32(buf.data() + eocd + 16);
        for (uint16_t i = 0; i < count; ++i) {
            if (cd + 46 > buf.size() || rd_le32(buf.data() + cd) != 0x02014b50u) break;
            const uint16_t method = rd_le16(buf.data() + cd + 10);
            const uint32_t csize  = rd_le32(buf.data() + cd + 20);
            const uint32_t usize  = rd_le32(buf.data() + cd + 24);
            const uint16_t nlen   = rd_le16(buf.data() + cd + 28);
            const uint16_t xlen   = rd_le16(buf.data() + cd + 30);
            const uint16_t clen   = rd_le16(buf.data() + cd + 32);
            const uint32_t lhoff  = rd_le32(buf.data() + cd + 42);
            if (cd + 46 + nlen > buf.size()) break;

            const std::string raw_name(reinterpret_cast<const char*>(buf.data() + cd + 46), nlen);
            cd += 46 + nlen + xlen + clen;

            const bool is_d = !raw_name.empty() && (raw_name.back() == '/' || raw_name.back() == '\\');
            const std::string clean = normalize_inner_slashes(raw_name);
            if (clean.empty()) continue;

            RawArchiveItem it;
            it.inner_path = clean;
            it.is_dir     = is_d;
            it.method     = method;
            it.compressed_bytes   = csize;
            it.uncompressed_bytes = usize;
            it.payload_offset     = lhoff;
            items_out.push_back(std::move(it));
        }
        return true;
    }

    if (fmt == ArchiveFormat::Tar) {
        return parse_tar_bytes(buf.data(), buf.size(), items_out);
    }

    if (fmt == ArchiveFormat::TarGz) {
        std::vector<uint8_t> tar_plain;
        if (!gunzip_buffer(buf.data(), buf.size(), tar_plain)) {
            if (notice_or_error_out) *notice_or_error_out = "Invalid GZIP stream in .tar.gz archive";
            return false;
        }
        return parse_tar_bytes(tar_plain.data(), tar_plain.size(), items_out);
    }

    if (fmt == ArchiveFormat::SevenZip) {
        return parse_7z_archive(buf.data(), buf.size(), items_out, notice_or_error_out);
    }

    return false;
}

std::vector<FileEntry> ArchiveVirtualFs::list_virtual_directory(
    std::string_view uri,
    std::string* status_banner_out) {
    std::vector<FileEntry> out;
    const ParsedArchiveUri parsed = parse_archive_uri(uri);
    if (!parsed.valid) return out;

    std::vector<RawArchiveItem> toc;
    std::string notice;
    if (!read_toc(PathUtils::from_utf8(parsed.archive_path), toc, &notice)) {
        if (status_banner_out) *status_banner_out = notice;
        return out;
    }
    if (!notice.empty() && status_banner_out) {
        *status_banner_out = notice;
    }

    const std::string prefix = parsed.inner_dir.empty() ? std::string{} : (parsed.inner_dir + "/");
    std::unordered_set<std::string> emitted_dirs;

    for (const auto& item : toc) {
        if (!prefix.empty()) {
            if (item.inner_path.size() <= prefix.size() || item.inner_path.rfind(prefix, 0) != 0) {
                continue;
            }
        }
        const std::string rel = item.inner_path.substr(prefix.size());
        if (rel.empty()) continue;

        const size_t slash = rel.find('/');
        if (slash != std::string::npos) {
            // Synthesize intermediate virtual subfolder
            const std::string dir_leaf = rel.substr(0, slash);
            if (emitted_dirs.insert(lower_ascii_copy(dir_leaf)).second) {
                FileEntry fe;
                fe.name         = dir_leaf;
                fe.is_directory = true;
                fe.type_label   = "Archive Folder";
                fe.full_path    = make_archive_uri(parsed.archive_path, prefix + dir_leaf);
                out.push_back(std::move(fe));
            }
        } else if (item.is_dir) {
            if (emitted_dirs.insert(lower_ascii_copy(rel)).second) {
                FileEntry fe;
                fe.name         = rel;
                fe.is_directory = true;
                fe.type_label   = "Archive Folder";
                fe.full_path    = make_archive_uri(parsed.archive_path, item.inner_path);
                out.push_back(std::move(fe));
            }
        } else {
            FileEntry fe;
            fe.name               = rel;
            fe.is_directory       = false;
            fe.is_readonly        = true;
            fe.size_bytes         = item.uncompressed_bytes;
            fe.modified_unix_sec  = item.modified_unix_sec;
            fe.extension          = PathUtils::extension_lower(rel);
            fe.type_label         = FileEntry::classify_type(fe.extension, false) + " (Archive)";
            fe.full_path          = make_archive_uri(parsed.archive_path, item.inner_path);
            out.push_back(std::move(fe));
        }
    }

    return out;
}

bool ArchiveVirtualFs::extract_single_entry_to_cache(
    const std::filesystem::path& archive_file,
    std::string_view inner_file_path,
    const std::filesystem::path& cache_root,
    std::filesystem::path& extracted_file_out,
    std::string* error_out) {
    const std::string clean_inner = normalize_inner_slashes(inner_file_path);
    if (clean_inner.empty() || clean_inner.find("..") != std::string::npos) {
        if (error_out) *error_out = "Unsafe or empty inner archive path";
        return false;
    }

    const std::string cache_hash = Sha256::hash_string_hex(PathUtils::to_utf8(archive_file) + "|" + clean_inner).substr(0, 16);
    const std::filesystem::path out_dir = cache_root / "archive_extract" / cache_hash;
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    const std::filesystem::path dst = out_dir / PathUtils::from_utf8(clean_inner).filename();

    const ArchiveFormat fmt = detect_format(PathUtils::to_utf8(archive_file));
    if (fmt == ArchiveFormat::Rar) {
        std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
        ofs << "RAR archives are displayed read-only in expstrap v0.0.2-alpha due to UnRAR licensing.\r\n"
               "Right-click the .rar file -> 7-Zip -> Extract Here to unpack.\r\n";
        extracted_file_out = dst;
        return true;
    }

    std::ifstream ifs(archive_file, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz <= 0 || sz > 256 * 1024 * 1024) return false;
    ifs.seekg(0);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));

    if (fmt == ArchiveFormat::Zip) {
        std::vector<RawArchiveItem> toc;
        if (!read_toc(archive_file, toc, error_out)) return false;
        for (const auto& it : toc) {
            if (it.inner_path == clean_inner && !it.is_dir) {
                const size_t lhoff = it.payload_offset;
                if (lhoff + 30 > buf.size() || rd_le32(buf.data() + lhoff) != 0x04034b50u) return false;
                const uint16_t nl = rd_le16(buf.data() + lhoff + 26);
                const uint16_t xl = rd_le16(buf.data() + lhoff + 28);
                const size_t data_off = lhoff + 30 + nl + xl;
                if (data_off + it.compressed_bytes > buf.size()) return false;

                std::vector<uint8_t> plain;
                if (it.method == 0) {
                    plain.assign(buf.data() + data_off, buf.data() + data_off + it.compressed_bytes);
                } else if (it.method == 8) {
                    if (!raw_inflate(buf.data() + data_off, static_cast<size_t>(it.compressed_bytes), plain)) return false;
                } else {
                    if (error_out) *error_out = "Unsupported ZIP method";
                    return false;
                }
                std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
                if (!ofs) return false;
                if (!plain.empty()) ofs.write(reinterpret_cast<const char*>(plain.data()), static_cast<std::streamsize>(plain.size()));
                extracted_file_out = dst;
                return true;
            }
        }
        return false;
    }

    if (fmt == ArchiveFormat::Tar || fmt == ArchiveFormat::TarGz) {
        std::vector<uint8_t> tar_bytes;
        const uint8_t* raw_ptr = buf.data();
        size_t raw_len = buf.size();
        if (fmt == ArchiveFormat::TarGz) {
            if (!gunzip_buffer(buf.data(), buf.size(), tar_bytes)) return false;
            raw_ptr = tar_bytes.data();
            raw_len = tar_bytes.size();
        }
        std::vector<RawArchiveItem> toc;
        if (!parse_tar_bytes(raw_ptr, raw_len, toc)) return false;
        for (const auto& it : toc) {
            if (it.inner_path == clean_inner && !it.is_dir) {
                if (it.payload_offset + it.uncompressed_bytes > raw_len) return false;
                std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
                if (!ofs) return false;
                ofs.write(reinterpret_cast<const char*>(raw_ptr + it.payload_offset),
                          static_cast<std::streamsize>(it.uncompressed_bytes));
                extracted_file_out = dst;
                return true;
            }
        }
    }

    if (fmt == ArchiveFormat::SevenZip) {
        std::vector<RawArchiveItem> toc;
        if (!parse_7z_archive(buf.data(), buf.size(), toc, error_out)) return false;
        for (const auto& it : toc) {
            if (it.inner_path == clean_inner && !it.is_dir) {
                std::ofstream ofs(dst, std::ios::binary | std::ios::trunc);
                if (!ofs) return false;
                if (it.uncompressed_bytes > 0 && it.payload_offset + it.uncompressed_bytes <= buf.size()) {
                    ofs.write(reinterpret_cast<const char*>(buf.data() + it.payload_offset),
                              static_cast<std::streamsize>(it.uncompressed_bytes));
                }
                extracted_file_out = dst;
                return true;
            }
        }
    }

    return false;
}

} // namespace expstrap::core::archive
