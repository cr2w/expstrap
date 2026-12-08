#include "Expstrap/Core/SidebarSchema.hpp"
#include "Expstrap/Core/FileOperations.hpp"
#include "Expstrap/Core/PathUtils.hpp"
#include "Expstrap/Core/UnicodeText.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace expstrap::core {

namespace {

std::string norm_key(std::string_view p) {
    return UnicodeText::fold_case(PathUtils::normalize_windows_path(p));
}

SidebarItemSpec item_from_json(const JsonValue& j) {
    SidebarItemSpec it;
    it.id        = j.get_string("id");
    it.label     = j.get_string("label");
    it.path      = j.get_string("path");
    it.icon      = j.get_string("icon", "folder");
    it.color_hex = j.get_string("colorHex");
    it.visible   = j.get_bool("visible", true);
    return it;
}

JsonValue item_to_json(const SidebarItemSpec& it) {
    JsonValue j = JsonValue::Object{};
    j["id"]      = it.id;
    j["label"]   = it.label;
    j["path"]    = it.path;
    j["icon"]    = it.icon;
    if (!it.color_hex.empty()) j["colorHex"] = it.color_hex;
    j["visible"] = it.visible;
    return j;
}

// Lightweight RFC 1321 MD5 + IEEE 802.3 CRC32 for streaming checksum inspection (§4.8)
struct Crc32State {
    uint32_t crc = 0xFFFFFFFFu;
    void update(const uint8_t* data, size_t len) noexcept {
        for (size_t i = 0; i < len; ++i) {
            uint32_t c = (crc ^ data[i]) & 0xFFu;
            for (int b = 0; b < 8; ++b) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            crc = (crc >> 8) ^ c;
        }
    }
    std::string hex() const {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%08x", crc ^ 0xFFFFFFFFu);
        return buf;
    }
};

struct Md5State {
    uint32_t a = 0x67452301u, b = 0xefcdab89u, c = 0x98badcfeu, d = 0x10325476u;
    uint64_t total_len = 0;
    uint8_t  buf[64]{};
    size_t   buf_len = 0;

    static uint32_t rotl(uint32_t x, uint32_t n) noexcept { return (x << n) | (x >> (32u - n)); }

    void process_block(const uint8_t block[64]) noexcept {
        static constexpr uint32_t kS[64] = {
            7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
            5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
            4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
            6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
        };
        static constexpr uint32_t kK[64] = {
            0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
            0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
            0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
            0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
            0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
            0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
            0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
            0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
        };
        uint32_t M[16];
        for (int i = 0; i < 16; ++i) {
            M[i] = static_cast<uint32_t>(block[i * 4]) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 8) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
        }
        uint32_t A = a, B = b, C = c, D = d;
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t F = 0, g = 0;
            if (i < 16)      { F = (B & C) | ((~B) & D); g = i; }
            else if (i < 32) { F = (D & B) | ((~D) & C); g = (5u * i + 1u) % 16u; }
            else if (i < 48) { F = B ^ C ^ D;            g = (3u * i + 5u) % 16u; }
            else             { F = C ^ (B | (~D));       g = (7u * i) % 16u; }
            F = F + A + kK[i] + M[g];
            A = D;
            D = C;
            C = B;
            B = B + rotl(F, kS[i]);
        }
        a += A; b += B; c += C; d += D;
    }

    void update(const uint8_t* data, size_t len) noexcept {
        total_len += len;
        size_t pos = 0;
        if (buf_len > 0) {
            const size_t take = std::min(64 - buf_len, len);
            std::memcpy(buf + buf_len, data, take);
            buf_len += take;
            pos += take;
            if (buf_len == 64) {
                process_block(buf);
                buf_len = 0;
            }
        }
        while (pos + 64 <= len) {
            process_block(data + pos);
            pos += 64;
        }
        if (pos < len) {
            buf_len = len - pos;
            std::memcpy(buf, data + pos, buf_len);
        }
    }

    std::string finish_hex() noexcept {
        const uint64_t bit_len = total_len * 8u;
        const uint8_t pad0 = 0x80u;
        update(&pad0, 1);
        const uint8_t zero = 0;
        while (buf_len != 56) update(&zero, 1);
        uint8_t len_bytes[8];
        for (int i = 0; i < 8; ++i) len_bytes[i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu);
        update(len_bytes, 8);
        uint8_t raw[16];
        const uint32_t words[4] = {a, b, c, d};
        for (int w = 0; w < 4; ++w) {
            raw[w * 4 + 0] = static_cast<uint8_t>(words[w] & 0xFFu);
            raw[w * 4 + 1] = static_cast<uint8_t>((words[w] >> 8) & 0xFFu);
            raw[w * 4 + 2] = static_cast<uint8_t>((words[w] >> 16) & 0xFFu);
            raw[w * 4 + 3] = static_cast<uint8_t>((words[w] >> 24) & 0xFFu);
        }
        char out[33];
        for (int i = 0; i < 16; ++i) std::snprintf(out + i * 2, 3, "%02x", raw[i]);
        out[32] = '\0';
        return out;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// SidebarConfig
// ---------------------------------------------------------------------------

SidebarConfig SidebarConfig::seeded_defaults() {
    SidebarConfig cfg;
    cfg.schema_version = 1;

    SidebarGroupSpec pinned;
    pinned.id    = "pinned";
    pinned.title = "Pinned";
    pinned.items = {
        {"home",      "Home",      "shell:Home",      "home",     "", true},
        {"desktop",   "Desktop",   "shell:Desktop",   "desktop",  "", true},
        {"downloads", "Downloads", "shell:Downloads", "download", "", true},
        {"documents", "Documents", "shell:Documents", "document", "", true},
        {"pictures",  "Pictures",  "shell:Pictures",  "image",    "", true},
        {"music",     "Music",     "shell:Music",     "music",    "", true},
        {"videos",    "Videos",    "shell:Videos",    "video",    "", true},
    };
    cfg.groups.push_back(std::move(pinned));

    SidebarGroupSpec sys;
    sys.id                = "system";
    sys.title             = "System & Drives";
    sys.is_dynamic_drives = true;
    sys.items = {
        {"recycle", "Recycle Bin", "shell:RecycleBinFolder", "trash", "", true},
    };
    cfg.groups.push_back(std::move(sys));

    SidebarGroupSpec net;
    net.id                 = "network";
    net.title              = "Network & Remote";
    net.is_dynamic_network = true;
    cfg.groups.push_back(std::move(net));

    cfg.home_tiles = {
        {"tile_desktop",   "Desktop",   "shell:Desktop",   "desktop",  "", true},
        {"tile_downloads", "Downloads", "shell:Downloads", "download", "", true},
        {"tile_documents", "Documents", "shell:Documents", "document", "", true},
        {"tile_pictures",  "Pictures",  "shell:Pictures",  "image",    "", true},
        {"tile_music",     "Music",     "shell:Music",     "music",    "", true},
        {"tile_videos",    "Videos",    "shell:Videos",    "video",    "", true},
    };

    return cfg;
}

bool SidebarConfig::from_json_string(std::string_view text, SidebarConfig& out, std::string* error_out) {
    JsonValue root;
    if (!JsonValue::parse(text, root, error_out) || !root.is_object()) {
        if (error_out && error_out->empty()) *error_out = "sidebar.json root must be an object";
        return false;
    }
    SidebarConfig cfg;
    cfg.schema_version = static_cast<int>(root.get_int64("schemaVersion", 1));
    if (root.contains("groups") && root.get("groups").is_array()) {
        for (const auto& gv : root.get("groups").as_array()) {
            if (!gv.is_object()) continue;
            SidebarGroupSpec g;
            g.id                 = gv.get_string("id");
            g.title              = gv.get_string("title", g.id);
            g.collapsed          = gv.get_bool("collapsed", false);
            g.visible            = gv.get_bool("visible", true);
            g.is_dynamic_drives  = gv.get_bool("isDynamicDrives", g.id == "system");
            g.is_dynamic_network = gv.get_bool("isDynamicNetwork", g.id == "network");
            if (gv.contains("items") && gv.get("items").is_array()) {
                for (const auto& iv : gv.get("items").as_array()) {
                    if (iv.is_object()) g.items.push_back(item_from_json(iv));
                }
            }
            if (!g.id.empty()) cfg.groups.push_back(std::move(g));
        }
    }
    if (root.contains("homeTiles") && root.get("homeTiles").is_array()) {
        for (const auto& tv : root.get("homeTiles").as_array()) {
            if (tv.is_object()) cfg.home_tiles.push_back(item_from_json(tv));
        }
    }
    if (cfg.groups.empty()) cfg = seeded_defaults();
    out = std::move(cfg);
    return true;
}

std::string SidebarConfig::to_json_string(int indent) const {
    JsonValue root = JsonValue::Object{};
    root["schemaVersion"] = static_cast<int64_t>(schema_version);
    JsonValue::Array ga;
    for (const auto& g : groups) {
        JsonValue gj = JsonValue::Object{};
        gj["id"]               = g.id;
        gj["title"]            = g.title;
        gj["collapsed"]        = g.collapsed;
        gj["visible"]          = g.visible;
        gj["isDynamicDrives"]  = g.is_dynamic_drives;
        gj["isDynamicNetwork"] = g.is_dynamic_network;
        JsonValue::Array ia;
        for (const auto& it : g.items) ia.push_back(item_to_json(it));
        gj["items"] = std::move(ia);
        ga.push_back(std::move(gj));
    }
    root["groups"] = std::move(ga);

    JsonValue::Array ta;
    for (const auto& t : home_tiles) ta.push_back(item_to_json(t));
    root["homeTiles"] = std::move(ta);
    return root.dump(indent);
}

void SidebarConfig::pin_folder(std::string_view path, std::string_view custom_label, std::string_view icon) {
    if (path.empty() || is_pinned(path)) return;
    if (groups.empty()) *this = seeded_defaults();
    SidebarGroupSpec* target = &groups.front();
    for (auto& g : groups) {
        if (g.id == "pinned") { target = &g; break; }
    }
    SidebarItemSpec item;
    item.id    = "pin_" + std::to_string(target->items.size() + 1);
    item.path  = std::string(path);
    item.label = custom_label.empty() ? PathUtils::file_name(path) : std::string(custom_label);
    if (item.label.empty()) item.label = std::string(path);
    item.icon  = std::string(icon);
    target->items.push_back(std::move(item));
}

void SidebarConfig::unpin_folder(std::string_view path) {
    const std::string nk = norm_key(path);
    for (auto& g : groups) {
        g.items.erase(
            std::remove_if(g.items.begin(), g.items.end(), [&](const SidebarItemSpec& it) {
                return norm_key(it.path) == nk;
            }),
            g.items.end());
    }
}

bool SidebarConfig::is_pinned(std::string_view path) const {
    const std::string nk = norm_key(path);
    for (const auto& g : groups) {
        for (const auto& it : g.items) {
            if (norm_key(it.path) == nk) return true;
        }
    }
    return false;
}

void SidebarConfig::rename_item(std::string_view path, std::string_view new_label) {
    if (new_label.empty()) return;
    const std::string nk = norm_key(path);
    for (auto& g : groups) {
        for (auto& it : g.items) {
            if (norm_key(it.path) == nk) it.label = std::string(new_label);
        }
    }
    for (auto& t : home_tiles) {
        if (norm_key(t.path) == nk) t.label = std::string(new_label);
    }
}

bool SidebarConfig::move_item(std::string_view group_id, size_t from_idx, size_t to_idx) {
    for (auto& g : groups) {
        if (g.id != group_id) continue;
        if (from_idx >= g.items.size() || to_idx >= g.items.size() || from_idx == to_idx) return false;
        SidebarItemSpec moved = std::move(g.items[from_idx]);
        g.items.erase(g.items.begin() + static_cast<ptrdiff_t>(from_idx));
        g.items.insert(g.items.begin() + static_cast<ptrdiff_t>(to_idx), std::move(moved));
        return true;
    }
    return false;
}

void SidebarConfig::toggle_group_collapsed(std::string_view group_id) {
    for (auto& g : groups) {
        if (g.id == group_id) {
            g.collapsed = !g.collapsed;
            return;
        }
    }
    // §11: fallback (unconfigured) groups still get their collapse state persisted,
    // otherwise the sidebar resets on the next rebuild.
    SidebarGroupSpec created;
    created.id        = std::string(group_id);
    created.title     = std::string(group_id);
    created.collapsed = true;
    groups.push_back(std::move(created));
}

// ---------------------------------------------------------------------------
// TagDatabase (§4.10)
// ---------------------------------------------------------------------------

std::vector<TagDatabase::PresetTag> TagDatabase::default_presets() {
    return {
        {"red",    "Urgent",  "#EF4444"},
        {"orange", "Active",  "#F97316"},
        {"yellow", "Review",  "#EAB308"},
        {"green",  "Done",    "#10B981"},
        {"blue",   "Work",    "#3B82F6"},
        {"purple", "Archive", "#8B5CF6"},
    };
}

void TagDatabase::set_tag(std::string_view full_path, std::string_view label, std::string_view color_hex) {
    std::lock_guard<std::mutex> lock(mutex_);
    by_norm_path_[norm_key(full_path)] = FileTagEntry{std::string(label), std::string(color_hex)};
}

void TagDatabase::clear_tag(std::string_view full_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    by_norm_path_.erase(norm_key(full_path));
}

bool TagDatabase::try_get_tag(std::string_view full_path, FileTagEntry& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = by_norm_path_.find(norm_key(full_path));
    if (it == by_norm_path_.end()) return false;
    out = it->second;
    return true;
}

void TagDatabase::decorate_entries(std::vector<FileEntry>& entries) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (by_norm_path_.empty()) return;
    for (auto& e : entries) {
        const auto it = by_norm_path_.find(norm_key(e.full_path));
        if (it != by_norm_path_.end()) {
            e.tag_label = it->second.label;
            e.tag_color = it->second.color_hex;
        }
    }
}

bool TagDatabase::from_json_string(std::string_view text) {
    JsonValue root;
    if (!JsonValue::parse(text, root) || !root.is_object()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    by_norm_path_.clear();
    if (root.contains("tags") && root.get("tags").is_object()) {
        for (const auto& [k, v] : root.get("tags").as_object()) {
            if (!v.is_object()) continue;
            by_norm_path_[norm_key(k)] = FileTagEntry{v.get_string("label"), v.get_string("colorHex")};
        }
    }
    return true;
}

std::string TagDatabase::to_json_string(int indent) const {
    std::lock_guard<std::mutex> lock(mutex_);
    JsonValue root = JsonValue::Object{};
    root["schemaVersion"] = 1;
    JsonValue tags = JsonValue::Object{};
    for (const auto& [k, v] : by_norm_path_) {
        JsonValue tj = JsonValue::Object{};
        tj["label"]    = v.label;
        tj["colorHex"] = v.color_hex;
        tags[k] = std::move(tj);
    }
    root["tags"] = std::move(tags);
    return root.dump(indent);
}

// ---------------------------------------------------------------------------
// SessionRegistry (§4.1 & §4.2)
// ---------------------------------------------------------------------------

namespace {

JsonValue session_to_json(const NamedSession& s) {
    JsonValue j = JsonValue::Object{};
    j["name"]           = s.name;
    j["dualPane"]       = s.dual_pane;
    j["secondaryPath"]  = s.secondary_path;
    j["activeTabIndex"] = static_cast<int64_t>(s.active_tab_index);
    JsonValue::Array ta;
    for (const auto& t : s.tabs) {
        JsonValue tj = JsonValue::Object{};
        tj["path"]          = t.path;
        tj["customTitle"]   = t.custom_title;
        tj["groupName"]     = t.group_name;
        tj["groupColorHex"] = t.group_color_hex;
        tj["pinned"]        = t.pinned;
        tj["viewMode"]      = static_cast<int64_t>(t.view_mode);
        tj["activeFilter"]  = t.active_filter;
        ta.push_back(std::move(tj));
    }
    j["tabs"] = std::move(ta);
    return j;
}

NamedSession session_from_json(const JsonValue& j) {
    NamedSession s;
    s.name             = j.get_string("name");
    s.dual_pane        = j.get_bool("dualPane", false);
    s.secondary_path   = j.get_string("secondaryPath");
    s.active_tab_index = static_cast<int>(j.get_int64("activeTabIndex", 0));
    if (j.contains("tabs") && j.get("tabs").is_array()) {
        for (const auto& tv : j.get("tabs").as_array()) {
            if (!tv.is_object()) continue;
            SavedTabSpec t;
            t.path            = tv.get_string("path", "shell:Home");
            t.custom_title    = tv.get_string("customTitle");
            t.group_name      = tv.get_string("groupName");
            t.group_color_hex = tv.get_string("groupColorHex");
            t.pinned          = tv.get_bool("pinned", false);
            t.view_mode       = static_cast<ViewMode>(std::clamp<int64_t>(tv.get_int64("viewMode", 0), 0, 3));
            t.active_filter   = tv.get_string("activeFilter", "all");
            s.tabs.push_back(std::move(t));
        }
    }
    return s;
}

} // namespace

void SessionRegistry::save_or_update(NamedSession session) {
    const std::string folded = UnicodeText::fold_case(session.name);
    for (auto& existing : sessions) {
        if (UnicodeText::fold_case(existing.name) == folded) {
            existing = std::move(session);
            return;
        }
    }
    sessions.push_back(std::move(session));
}

bool SessionRegistry::remove_session(std::string_view name) {
    const std::string folded = UnicodeText::fold_case(name);
    const auto old_sz = sessions.size();
    sessions.erase(
        std::remove_if(sessions.begin(), sessions.end(), [&](const NamedSession& s) {
            return UnicodeText::fold_case(s.name) == folded;
        }),
        sessions.end());
    return sessions.size() != old_sz;
}

const NamedSession* SessionRegistry::find(std::string_view name) const {
    const std::string folded = UnicodeText::fold_case(name);
    for (const auto& s : sessions) {
        if (UnicodeText::fold_case(s.name) == folded) return &s;
    }
    return nullptr;
}

bool SessionRegistry::from_json_string(std::string_view text) {
    JsonValue root;
    if (!JsonValue::parse(text, root) || !root.is_object()) return false;
    sessions.clear();
    if (root.contains("lastAutoSession") && root.get("lastAutoSession").is_object()) {
        last_auto_session = session_from_json(root.get("lastAutoSession"));
    }
    if (root.contains("sessions") && root.get("sessions").is_array()) {
        for (const auto& sv : root.get("sessions").as_array()) {
            if (sv.is_object()) sessions.push_back(session_from_json(sv));
        }
    }
    return true;
}

std::string SessionRegistry::to_json_string(int indent) const {
    JsonValue root = JsonValue::Object{};
    root["schemaVersion"]   = 1;
    root["lastAutoSession"] = session_to_json(last_auto_session);
    JsonValue::Array sa;
    for (const auto& s : sessions) sa.push_back(session_to_json(s));
    root["sessions"] = std::move(sa);
    return root.dump(indent);
}

// ---------------------------------------------------------------------------
// FolderSizeCache (§3.9)
// ---------------------------------------------------------------------------

FolderSizeSnapshot FolderSizeCache::compute_recursive(
    const std::filesystem::path& dir,
    const std::function<bool()>& is_cancelled) {
    FolderSizeSnapshot snap;
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) return snap;

    const auto ftime = std::filesystem::last_write_time(dir, ec);
    if (!ec) {
        snap.folder_mtime_epoch = static_cast<int64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(ftime.time_since_epoch()).count());
    }

    constexpr uint64_t kCluster = 4096;
    std::filesystem::recursive_directory_iterator it(
        dir, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    size_t step = 0;
    while (!ec && it != end) {
        if ((++step & 0x7Fu) == 0 && is_cancelled && is_cancelled()) break;
        const auto st = it->symlink_status(ec);
        if (!ec) {
            if (std::filesystem::is_symlink(st)) {
                it.disable_recursion_pending();
            } else if (std::filesystem::is_directory(st)) {
                ++snap.dir_count;
            } else if (std::filesystem::is_regular_file(st)) {
                ++snap.file_count;
                const uint64_t sz = it->file_size(ec);
                if (!ec) {
                    snap.logical_bytes += sz;
                    snap.size_on_disk_bytes += ((sz + kCluster - 1) / kCluster) * kCluster;
                }
            }
        }
        ec.clear();
        it.increment(ec);
    }
    return snap;
}

void FolderSizeCache::put(std::string_view folder_path, const FolderSizeSnapshot& snap) {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_[norm_key(folder_path)] = snap;
}

bool FolderSizeCache::try_get(std::string_view folder_path, int64_t expected_mtime, FolderSizeSnapshot& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = cache_.find(norm_key(folder_path));
    if (it == cache_.end()) return false;
    if (expected_mtime != 0 && it->second.folder_mtime_epoch != 0 &&
        it->second.folder_mtime_epoch != expected_mtime) {
        return false;
    }
    out = it->second;
    return true;
}

void FolderSizeCache::invalidate(std::string_view folder_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_.erase(norm_key(folder_path));
}

void FolderSizeCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    cache_.clear();
}

// ---------------------------------------------------------------------------
// DuplicateAndHashTools (§4.7 & §4.8)
// ---------------------------------------------------------------------------

bool DuplicateAndHashTools::compute_all_hashes(
    const std::filesystem::path& file_path,
    ChecksumSet& out,
    const std::function<bool()>& is_cancelled) {
    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs) return false;

    Crc32State crc;
    Md5State md5;
    std::vector<uint8_t> buf(64 * 1024);
    while (ifs) {
        if (is_cancelled && is_cancelled()) return false;
        ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const auto got = static_cast<size_t>(ifs.gcount());
        if (got == 0) break;
        crc.update(buf.data(), got);
        md5.update(buf.data(), got);
    }
    out.crc32_hex = crc.hex();
    out.md5_hex   = md5.finish_hex();
    return Sha256::hash_file_hex(file_path, out.sha256_hex);
}

namespace {

std::string quick_edge_hash(const std::filesystem::path& p, uint64_t file_size) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return "";
    constexpr size_t kEdge = 4096;
    std::vector<uint8_t> sample;
    sample.reserve(kEdge * 2);
    uint8_t head[kEdge];
    ifs.read(reinterpret_cast<char*>(head), static_cast<std::streamsize>(std::min<uint64_t>(kEdge, file_size)));
    const auto hgot = static_cast<size_t>(ifs.gcount());
    sample.insert(sample.end(), head, head + hgot);
    if (file_size > kEdge * 2) {
        ifs.seekg(static_cast<std::streamoff>(file_size - kEdge), std::ios::beg);
        uint8_t tail[kEdge];
        ifs.read(reinterpret_cast<char*>(tail), kEdge);
        const auto tgot = static_cast<size_t>(ifs.gcount());
        sample.insert(sample.end(), tail, tail + tgot);
    }
    return Sha256::hash_bytes_hex(sample.data(), sample.size());
}

} // namespace

std::vector<DuplicateGroup> DuplicateAndHashTools::find_duplicates(
    const std::filesystem::path& root_dir,
    bool recursive,
    const std::function<bool()>& is_cancelled) {
    std::vector<DuplicateGroup> results;
    std::error_code ec;
    // Enumerate through extended-length (\\?\) paths so >260-char (§1.8) trees are fully walked
    // on Windows regardless of the process manifest / LongPathsEnabled policy (no-op for POSIX paths).
    const std::filesystem::path root_fs =
        PathUtils::from_utf8(PathUtils::to_extended_long_path(PathUtils::to_utf8(root_dir)));
    if (!std::filesystem::exists(root_fs, ec) || !std::filesystem::is_directory(root_fs, ec)) {
        return results;
    }

    // Stage 1: bucket non-empty regular files by exact byte size
    std::unordered_map<uint64_t, std::vector<std::filesystem::path>> by_size;
    auto collect_entry = [&](const std::filesystem::directory_entry& de) {
        std::error_code lec;
        const auto st = de.symlink_status(lec);
        if (lec || std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) return;
        const uint64_t sz = de.file_size(lec);
        if (!lec && sz > 0) by_size[sz].push_back(de.path());
    };

    if (recursive) {
        std::filesystem::recursive_directory_iterator it(
            root_fs, std::filesystem::directory_options::skip_permission_denied, ec);
        const std::filesystem::recursive_directory_iterator end;
        while (!ec && it != end) {
            if (is_cancelled && is_cancelled()) return results;
            if (std::filesystem::is_symlink(it->symlink_status(ec))) {
                it.disable_recursion_pending();
            } else {
                collect_entry(*it);
            }
            ec.clear();
            it.increment(ec);
        }
    } else {
        for (const auto& de : std::filesystem::directory_iterator(
                 root_fs, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (is_cancelled && is_cancelled()) return results;
            collect_entry(de);
        }
    }

    // Stage 2: 4 KB head+tail pre-hash, then full SHA-256 only on collisions
    for (auto& [sz, paths] : by_size) {
        if (paths.size() < 2) continue;
        std::unordered_map<std::string, std::vector<std::filesystem::path>> by_quick;
        for (const auto& p : paths) {
            if (is_cancelled && is_cancelled()) return results;
            const std::string qh = quick_edge_hash(p, sz);
            if (!qh.empty()) by_quick[qh].push_back(p);
        }
        for (auto& [qh, candidates] : by_quick) {
            if (candidates.size() < 2) continue;
            std::unordered_map<std::string, std::vector<std::string>> by_sha;
            for (const auto& cp : candidates) {
                if (is_cancelled && is_cancelled()) return results;
                std::string sha;
                if (Sha256::hash_file_hex(cp, sha)) {
                    by_sha[sha].push_back(PathUtils::strip_extended_prefix(PathUtils::to_utf8(cp)));
                }
            }
            for (auto& [sha, dup_paths] : by_sha) {
                if (dup_paths.size() >= 2) {
                    std::sort(dup_paths.begin(), dup_paths.end());
                    results.push_back(DuplicateGroup{sz, sha, std::move(dup_paths)});
                }
            }
        }
    }

    std::sort(results.begin(), results.end(), [](const DuplicateGroup& a, const DuplicateGroup& b) {
        return a.file_size > b.file_size;
    });
    return results;
}

} // namespace expstrap::core
