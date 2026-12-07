#include "Expstrap/Core/Rename/MultiRename.hpp"
#include "Expstrap/Core/PathUtils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace expstrap::core::rename {

namespace {

std::string lower_ascii_str(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(sv[i]);
        out[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
    }
    return out;
}

std::string format_date_ymd(int64_t unix_sec) {
    if (unix_sec <= 0) return "1970-01-01";
    const std::time_t tt = static_cast<std::time_t>(unix_sec);
    std::tm tm_buf{};
#if defined(_WIN32)
    gmtime_s(&tm_buf, &tt);
#else
    gmtime_r(&tt, &tm_buf);
#endif
    char buf[48]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday);
    return buf;
}

std::string pad_counter(int value, int width) {
    char fmt[16]{};
    std::snprintf(fmt, sizeof(fmt), "%%0%dd", std::clamp(width, 1, 10));
    char out[32]{};
    std::snprintf(out, sizeof(out), fmt, value);
    return out;
}

void replace_all_substr(std::string& s, std::string_view from, std::string_view to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

/// @summary Translate named group syntax `(?<name>...)` / `(?P<name>...)` to standard positional ECMAScript groups
///          while recording `name -> group_index` so `${name}` works cleanly across MSVC, libstdc++, and libc++!
std::string normalize_named_groups(
    std::string_view raw_pattern,
    std::unordered_map<std::string, size_t>& named_map_out) {
    std::string out;
    out.reserve(raw_pattern.size());
    size_t group_idx = 0;

    for (size_t i = 0; i < raw_pattern.size(); ++i) {
        if (raw_pattern[i] == '\\' && i + 1 < raw_pattern.size()) {
            out.push_back(raw_pattern[i]);
            out.push_back(raw_pattern[i + 1]);
            ++i;
            continue;
        }
        if (raw_pattern[i] == '(') {
            // Check non-capturing `(?:` or lookaround `(?=`, `(?!`
            if (i + 2 < raw_pattern.size() && raw_pattern[i + 1] == '?') {
                const char next = raw_pattern[i + 2];
                if (next == '<' || (next == 'P' && i + 3 < raw_pattern.size() && raw_pattern[i + 3] == '<')) {
                    const size_t name_start = (next == '<') ? (i + 3) : (i + 4);
                    const size_t gt = raw_pattern.find('>', name_start);
                    if (gt != std::string_view::npos) {
                        ++group_idx;
                        const std::string gname(raw_pattern.substr(name_start, gt - name_start));
                        named_map_out[gname] = group_idx;
                        out.push_back('(');
                        i = gt;
                        continue;
                    }
                }
                out.push_back('(');
                continue;
            }
            ++group_idx;
            out.push_back('(');
            continue;
        }
        out.push_back(raw_pattern[i]);
    }
    return out;
}

std::string expand_named_replacements(
    std::string_view repl,
    const std::unordered_map<std::string, size_t>& named_map) {
    if (named_map.empty()) return std::string(repl);
    std::string out(repl);
    for (const auto& [name, idx] : named_map) {
        replace_all_substr(out, "${" + name + "}", "$" + std::to_string(idx));
    }
    return out;
}

std::string expand_tokens(
    std::string_view text,
    const FileEntry& entry,
    std::string_view stem,
    std::string_view ext_no_dot,
    int counter_val,
    int default_pad) {
    std::string out;
    out.reserve(text.size() + 32);

    const std::string parent_dir = PathUtils::file_name(PathUtils::parent_path(entry.full_path));
    const std::string created_s  = format_date_ymd(entry.created_unix_sec);
    const std::string modified_s = format_date_ymd(entry.modified_unix_sec);

    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 1 < text.size() && text[i + 1] == 'n') {
            out += pad_counter(counter_val, default_pad);
            ++i;
            continue;
        }
        if (text[i] == '{') {
            const size_t rb = text.find('}', i + 1);
            if (rb != std::string_view::npos) {
                const std::string_view tok = text.substr(i + 1, rb - i - 1);
                if (tok == "name") {
                    out += stem;
                    i = rb; continue;
                } else if (tok == "ext") {
                    out += ext_no_dot;
                    i = rb; continue;
                } else if (tok == "parent") {
                    out += parent_dir;
                    i = rb; continue;
                } else if (tok == "created") {
                    out += created_s;
                    i = rb; continue;
                } else if (tok == "modified") {
                    out += modified_s;
                    i = rb; continue;
                } else if (tok == "counter") {
                    out += pad_counter(counter_val, default_pad);
                    i = rb; continue;
                } else if (tok.rfind("counter:", 0) == 0) {
                    const int w = std::atoi(std::string(tok.substr(8)).c_str());
                    out += pad_counter(counter_val, w > 0 ? w : default_pad);
                    i = rb; continue;
                }
            }
        }
        out.push_back(text[i]);
    }
    return out;
}

bool has_illegal_windows_filename_chars(std::string_view leaf) noexcept {
    if (leaf.empty() || leaf == "." || leaf == "..") return true;
    for (char c : leaf) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 32) return true;
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
            return true;
        }
    }
    return false;
}

std::vector<std::string> split_words_for_case(std::string_view input) {
    std::vector<std::string> words;
    std::string cur;
    for (size_t i = 0; i < input.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c == ' ' || c == '_' || c == '-' || c == '.') {
            if (!cur.empty()) { words.push_back(std::move(cur)); cur.clear(); }
            continue;
        }
        if (i > 0 && std::isupper(c) && !cur.empty() && std::islower(static_cast<unsigned char>(cur.back()))) {
            words.push_back(std::move(cur));
            cur.clear();
        }
        cur.push_back(static_cast<char>(c));
    }
    if (!cur.empty()) words.push_back(std::move(cur));
    return words;
}

} // namespace

std::string MultiRenameEngine::transform_case(std::string_view input, CaseTransform mode) {
    switch (mode) {
        case CaseTransform::None:
            return std::string(input);
        case CaseTransform::Lowercase:
            return lower_ascii_str(input);
        case CaseTransform::Uppercase: {
            std::string out(input);
            for (char& c : out) {
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
            }
            return out;
        }
        case CaseTransform::TitleCase: {
            std::string out(input);
            bool cap_next = true;
            for (char& c : out) {
                const unsigned char uc = static_cast<unsigned char>(c);
                if (uc == ' ' || uc == '_' || uc == '-' || uc == '.') {
                    cap_next = true;
                } else if (cap_next) {
                    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
                    cap_next = false;
                } else {
                    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
                }
            }
            return out;
        }
        case CaseTransform::KebabCase: {
            const auto words = split_words_for_case(input);
            std::string out;
            for (size_t i = 0; i < words.size(); ++i) {
                if (i > 0) out.push_back('-');
                out += lower_ascii_str(words[i]);
            }
            return out.empty() ? lower_ascii_str(input) : out;
        }
        case CaseTransform::SnakeCase: {
            const auto words = split_words_for_case(input);
            std::string out;
            for (size_t i = 0; i < words.size(); ++i) {
                if (i > 0) out.push_back('_');
                out += lower_ascii_str(words[i]);
            }
            return out.empty() ? lower_ascii_str(input) : out;
        }
    }
    return std::string(input);
}

std::vector<MultiRenamePreviewRow> MultiRenameEngine::compute_preview(
    const std::vector<FileEntry>& selected_entries,
    const MultiRenameSpec& spec,
    const std::vector<bool>& skip_mask,
    std::string* regex_error_out) {
    if (regex_error_out) regex_error_out->clear();
    std::vector<MultiRenamePreviewRow> rows;
    rows.reserve(selected_entries.size());

    std::unordered_map<std::string, size_t> named_groups;
    std::regex compiled_rx;
    bool rx_valid = false;
    if (spec.use_regex && !spec.find_pattern.empty()) {
        try {
            const std::string norm_pat = normalize_named_groups(spec.find_pattern, named_groups);
            auto flags = std::regex_constants::ECMAScript;
            if (!spec.case_sensitive) flags |= std::regex_constants::icase;
            compiled_rx = std::regex(norm_pat, flags);
            rx_valid = true;
        } catch (const std::regex_error& re) {
            if (regex_error_out) *regex_error_out = re.what();
        }
    }

    int counter = spec.counter_start;
    for (size_t idx = 0; idx < selected_entries.size(); ++idx) {
        const auto& ent = selected_entries[idx];
        MultiRenamePreviewRow row;
        row.original_full_path = ent.full_path;
        row.original_name      = ent.name;
        row.skip               = (idx < skip_mask.size()) ? skip_mask[idx] : false;

        if (row.skip) {
            row.proposed_name = ent.name;
            rows.push_back(std::move(row));
            continue;
        }

        // Split stem + extension for clean case transforms while still allowing full-name regex matching
        std::string stem = ent.name;
        std::string dot_ext;
        if (!ent.is_directory) {
            const size_t dot = ent.name.find_last_of('.');
            if (dot != std::string::npos && dot > 0) {
                stem    = ent.name.substr(0, dot);
                dot_ext = ent.name.substr(dot);
            }
        }
        const std::string ext_no_dot = dot_ext.empty() ? std::string{} : dot_ext.substr(1);

        std::string working = ent.name;
        if (!spec.find_pattern.empty()) {
            const std::string expanded_repl = expand_tokens(
                expand_named_replacements(spec.replace_template, named_groups),
                ent, stem, ext_no_dot, counter, spec.counter_pad);
            if (spec.use_regex) {
                if (rx_valid) {
                    working = std::regex_replace(working, compiled_rx, expanded_repl);
                }
            } else {
                replace_all_substr(working, spec.find_pattern, expanded_repl);
            }
        } else if (!spec.replace_template.empty()) {
            // Pure template rename (e.g. "photo_{counter:03}.{ext}")
            working = expand_tokens(spec.replace_template, ent, stem, ext_no_dot, counter, spec.counter_pad);
        }

        // Apply case transform to stem portion
        if (spec.case_mode != CaseTransform::None) {
            const size_t wdot = (!ent.is_directory) ? working.find_last_of('.') : std::string::npos;
            if (wdot != std::string::npos && wdot > 0) {
                working = transform_case(std::string_view(working).substr(0, wdot), spec.case_mode) +
                          lower_ascii_str(std::string_view(working).substr(wdot));
            } else {
                working = transform_case(working, spec.case_mode);
            }
        }

        // Apply prefix & suffix around stem
        const std::string pfx = expand_tokens(spec.prefix, ent, stem, ext_no_dot, counter, spec.counter_pad);
        const std::string sfx = expand_tokens(spec.suffix, ent, stem, ext_no_dot, counter, spec.counter_pad);
        if (!pfx.empty() || !sfx.empty()) {
            const size_t wdot = (!ent.is_directory) ? working.find_last_of('.') : std::string::npos;
            if (wdot != std::string::npos && wdot > 0) {
                working = pfx + working.substr(0, wdot) + sfx + working.substr(wdot);
            } else {
                working = pfx + working + sfx;
            }
        }

        row.proposed_name = working;
        row.changed       = (row.proposed_name != row.original_name);
        counter += spec.counter_step;
        rows.push_back(std::move(row));
    }

    // Detect conflicts: invalid chars, intra-batch case-insensitive collisions, and existing disk siblings
    std::unordered_map<std::string, size_t> batch_counts;
    std::unordered_set<std::string> originals_in_batch;
    for (const auto& r : rows) {
        originals_in_batch.insert(lower_ascii_str(r.original_name));
        batch_counts[lower_ascii_str(r.proposed_name)]++;
    }

    for (auto& r : rows) {
        if (r.skip) continue;
        if (has_illegal_windows_filename_chars(r.proposed_name)) {
            r.has_conflict    = true;
            r.conflict_reason = "Invalid filename characters";
            continue;
        }
        const std::string key = lower_ascii_str(r.proposed_name);
        if (batch_counts[key] > 1) {
            r.has_conflict    = true;
            r.conflict_reason = "Duplicate target name in batch";
            continue;
        }
        if (r.changed && originals_in_batch.count(key) == 0) {
            std::error_code ec;
            const std::filesystem::path cand = PathUtils::from_utf8(r.original_full_path).parent_path() / PathUtils::from_utf8(r.proposed_name);
            if (std::filesystem::exists(cand, ec)) {
                r.has_conflict    = true;
                r.conflict_reason = "Target file already exists on disk";
            }
        }
    }

    return rows;
}

FileOpResult MultiRenameEngine::execute_batch(
    IFileOperationBackend& backend,
    const std::vector<MultiRenamePreviewRow>& preview_rows,
    BatchRenameUndoEntry* undo_out) {
    FileOpResult overall;
    if (undo_out) {
        undo_out->directory.clear();
        undo_out->old_to_new_leaf_names.clear();
    }

    for (const auto& r : preview_rows) {
        if (r.skip || !r.changed) continue;
        if (r.has_conflict) {
            overall.success = false;
            overall.error_message = "Conflict on " + r.proposed_name + ": " + r.conflict_reason;
            return overall;
        }
    }

    for (const auto& r : preview_rows) {
        if (r.skip || !r.changed) continue;
        const auto res = backend.rename_item(r.original_full_path, r.proposed_name);
        if (!res.success) {
            overall.success = false;
            overall.error_message = res.error_message;
            return overall;
        }
        if (undo_out) {
            if (undo_out->directory.empty()) {
                undo_out->directory = PathUtils::to_utf8(PathUtils::from_utf8(r.original_full_path).parent_path());
            }
            undo_out->old_to_new_leaf_names.push_back({r.original_name, r.proposed_name});
        }
        const auto dst_path = PathUtils::to_utf8(PathUtils::from_utf8(r.original_full_path).parent_path() / PathUtils::from_utf8(r.proposed_name));
        overall.produced_paths.push_back(dst_path);
    }

    return overall;
}

FileOpResult MultiRenameEngine::undo_batch(
    IFileOperationBackend& backend,
    const BatchRenameUndoEntry& undo_record) {
    FileOpResult overall;
    if (undo_record.directory.empty()) return overall;

    // Reverse in LIFO order to avoid stepping on chained renames
    for (auto it = undo_record.old_to_new_leaf_names.rbegin();
         it != undo_record.old_to_new_leaf_names.rend();
         ++it) {
        const auto cur_path = PathUtils::to_utf8(PathUtils::from_utf8(undo_record.directory) / PathUtils::from_utf8(it->second));
        const auto res = backend.rename_item(cur_path, it->first);
        if (!res.success) {
            overall.success = false;
            overall.error_message = res.error_message;
            return overall;
        }
    }
    return overall;
}

} // namespace expstrap::core::rename
