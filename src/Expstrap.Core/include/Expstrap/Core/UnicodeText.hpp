#pragma once
/// @file UnicodeText.hpp
/// @brief Full Unicode UTF-8 decoder/encoder + case-folding + natural sort + wildcard glob matching
///        supporting Latin, Cyrillic (Russian/Ukrainian/etc. including Io/yo U+0401/U+0451, I/Yi/Ye/Ghe),
///        Greek, Armenian, Georgian, Hebrew/Arabic RTL, CJK, and multi-codepoint emoji (ZWJ/variation selectors).
///        Zero locale dependency — deterministic across Windows (UTF-8 / CP_ACP) and Linux.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace expstrap::core {

class UnicodeText {
public:
    /// @summary Decode next UTF-8 code point from `sv` starting at `offset` (advances `offset`).
    ///          Malformed bytes yield U+FFFD replacement character and advance by 1 byte safely.
    static uint32_t next_codepoint(std::string_view sv, size_t& offset) noexcept;

    /// @summary Append a Unicode code point encoded as UTF-8 to `out`.
    static void append_utf8(std::string& out, uint32_t cp);

    /// @summary Pop the last complete UTF-8 code point from `utf8_str` (safe for multi-byte Russian & 4-byte emoji!).
    ///          Also strips trailing variation selector (U+FE0F) or ZWJ sequence cleanly when backspacing.
    static void pop_last_codepoint(std::string& utf8_str) noexcept;

    /// @summary Count Unicode scalar values (code points) in `sv`.
    static size_t codepoint_count(std::string_view sv) noexcept;

    /// @summary Truncate `sv` on clean UTF-8 codepoint boundary to at most `max_codepoints`, appending "..." / "\xE2\x80\xA6" if truncated.
    static std::string ellipsize_utf8(std::string_view sv, size_t max_codepoints, std::string_view ellipsis = "\xE2\x80\xA6");

    /// @summary Unicode case-fold a single code point (ASCII, Latin-1/Extended, Cyrillic U+0400..U+052F including Yo/Ye/I/Yi, Greek, Armenian).
    static uint32_t fold_codepoint(uint32_t cp) noexcept;

    /// @summary Case-fold an entire UTF-8 string into normalized lowercase UTF-8 (safe for Cyrillic, Latin, Greek, Emoji, CJK).
    static std::string case_fold_utf8(std::string_view sv);
    static std::string fold_case(std::string_view sv) { return case_fold_utf8(sv); }

    /// @summary Case-insensitive Unicode substring check (`haystack` contains `needle`).
    static bool contains_ci(std::string_view haystack, std::string_view needle);
    static bool contains_folded(std::string_view haystack, std::string_view needle) { return contains_ci(haystack, needle); }

    /// @summary Case-insensitive Unicode equality check.
    static bool equals_ci(std::string_view a, std::string_view b);

    /// @summary Unicode-aware wildcard glob match (`*` matches 0+ code points, `?` matches 1 code point, `;` separates patterns).
    static bool glob_match_utf8(std::string_view pattern_list, std::string_view candidate);

    /// @summary Unicode-aware natural sort comparison (`file2` < `file10`, case-insensitive Cyrillic/Latin/Emoji).
    static int natural_compare_ci(std::string_view a, std::string_view b) noexcept;

    /// @summary Unicode-aware fuzzy subsequence score (`>0` if all non-space code points of `needle` appear in order in `haystack`).
    static int fuzzy_score_utf8(std::string_view needle, std::string_view haystack);
};

} // namespace expstrap::core
