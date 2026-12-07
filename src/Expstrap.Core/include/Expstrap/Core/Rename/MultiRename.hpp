#pragma once
/// @file MultiRename.hpp
/// @brief Batch Multi-Rename engine (§3.1) with ECMAScript regex capture groups (`$1`, `$2`, `${name}`),
///        counter numbering (`%n`, `{counter:03}`, custom start/step), metadata tokens
///        (`{name}`, `{ext}`, `{parent}`, `{created}`, `{modified}`), case transforms
///        (unchanged, upper, lower, title, kebab, snake), prefix/suffix, find/replace,
///        live conflict detection, per-row skip toggles, two-way regex filter sync, and atomic Undo map.

#include "Expstrap/Core/FileModel.hpp"
#include "Expstrap/Core/FileOperations.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace expstrap::core::rename {

enum class CaseTransform {
    None = 0,
    Lowercase,
    Uppercase,
    TitleCase,
    KebabCase,
    SnakeCase
};

struct MultiRenameSpec {
    std::string find_pattern;       // Regex or literal find string
    std::string replace_template;   // Supports $1..$9, ${group}, %n, {counter:03}, {name}, {ext}, {parent}, {created}, {modified}
    bool        use_regex     = true;
    bool        case_sensitive = false;
    std::string prefix;
    std::string suffix;
    CaseTransform case_mode   = CaseTransform::None;
    int         counter_start = 1;
    int         counter_step  = 1;
    int         counter_pad   = 2;
};

struct MultiRenamePreviewRow {
    std::string original_full_path;
    std::string original_name;
    std::string proposed_name;
    bool        skip = false;
    bool        changed = false;
    bool        has_conflict = false;
    std::string conflict_reason;
};

struct BatchRenameUndoEntry {
    std::string directory;
    std::vector<std::pair<std::string, std::string>> old_to_new_leaf_names;
};

class MultiRenameEngine {
public:
    /// @summary Apply case transformation (`upper`, `lower`, `title`, `kebab`, `snake`) to the stem of a filename.
    static std::string transform_case(std::string_view input, CaseTransform mode);

    /// @summary Preview all affected names side-by-side with live duplicate/invalid-character conflict detection.
    static std::vector<MultiRenamePreviewRow> compute_preview(
        const std::vector<FileEntry>& selected_entries,
        const MultiRenameSpec& spec,
        const std::vector<bool>& skip_mask = {},
        std::string* regex_error_out = nullptr);

    /// @summary Execute non-skipped, conflict-free renames via `IFileOperationBackend` and return undo record.
    static FileOpResult execute_batch(
        IFileOperationBackend& backend,
        const std::vector<MultiRenamePreviewRow>& preview_rows,
        BatchRenameUndoEntry* undo_out = nullptr);

    /// @summary Reverse a previously recorded `BatchRenameUndoEntry`.
    static FileOpResult undo_batch(
        IFileOperationBackend& backend,
        const BatchRenameUndoEntry& undo_record);
};

} // namespace expstrap::core::rename
