#include "Expstrap/Core/UnicodeText.hpp"

#include <vector>

namespace expstrap::core {

uint32_t UnicodeText::next_codepoint(std::string_view sv, size_t& offset) noexcept {
    if (offset >= sv.size()) return 0;
    const uint8_t b0 = static_cast<uint8_t>(sv[offset]);
    if (b0 < 0x80u) {
        ++offset;
        return b0;
    }
    if ((b0 & 0xE0u) == 0xC0u) {
        if (offset + 1 < sv.size()) {
            const uint8_t b1 = static_cast<uint8_t>(sv[offset + 1]);
            if ((b1 & 0xC0u) == 0x80u) {
                const uint32_t cp = ((uint32_t(b0 & 0x1Fu) << 6) | uint32_t(b1 & 0x3Fu));
                if (cp >= 0x80u) {
                    offset += 2;
                    return cp;
                }
            }
        }
        ++offset;
        return 0xFFFDu;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if (offset + 2 < sv.size()) {
            const uint8_t b1 = static_cast<uint8_t>(sv[offset + 1]);
            const uint8_t b2 = static_cast<uint8_t>(sv[offset + 2]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                const uint32_t cp = (uint32_t(b0 & 0x0Fu) << 12) |
                                    (uint32_t(b1 & 0x3Fu) << 6)  |
                                     uint32_t(b2 & 0x3Fu);
                if (cp >= 0x800u && (cp < 0xD800u || cp > 0xDFFFu)) {
                    offset += 3;
                    return cp;
                }
            }
        }
        ++offset;
        return 0xFFFDu;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if (offset + 3 < sv.size()) {
            const uint8_t b1 = static_cast<uint8_t>(sv[offset + 1]);
            const uint8_t b2 = static_cast<uint8_t>(sv[offset + 2]);
            const uint8_t b3 = static_cast<uint8_t>(sv[offset + 3]);
            if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
                const uint32_t cp = (uint32_t(b0 & 0x07u) << 18) |
                                    (uint32_t(b1 & 0x3Fu) << 12) |
                                    (uint32_t(b2 & 0x3Fu) << 6)  |
                                     uint32_t(b3 & 0x3Fu);
                if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                    offset += 4;
                    return cp;
                }
            }
        }
        ++offset;
        return 0xFFFDu;
    }
    ++offset;
    return 0xFFFDu;
}

void UnicodeText::append_utf8(std::string& out, uint32_t cp) {
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

void UnicodeText::pop_last_codepoint(std::string& utf8_str) noexcept {
    if (utf8_str.empty()) return;
    auto pop_one_scalar = [&]() -> uint32_t {
        size_t pos = utf8_str.size();
        while (pos > 0 && (static_cast<uint8_t>(utf8_str[pos - 1]) & 0xC0u) == 0x80u) {
            --pos;
        }
        if (pos > 0) --pos;
        size_t tmp = pos;
        const uint32_t cp = next_codepoint(utf8_str, tmp);
        utf8_str.resize(pos);
        return cp;
    };

    uint32_t removed = pop_one_scalar();
    // If we popped an emoji variation selector (U+FE0E/U+FE0F) or skin-tone modifier (U+1F3FB..U+1F3FF),
    // pop the base glyph too so Backspace deletes the whole visible emoji in one keypress!
    if ((removed == 0xFE0Eu || removed == 0xFE0Fu || (removed >= 0x1F3FBu && removed <= 0x1F3FFu)) && !utf8_str.empty()) {
        removed = pop_one_scalar();
    }
    (void)removed;
}

size_t UnicodeText::codepoint_count(std::string_view sv) noexcept {
    size_t off = 0;
    size_t count = 0;
    while (off < sv.size()) {
        next_codepoint(sv, off);
        ++count;
    }
    return count;
}

std::string UnicodeText::ellipsize_utf8(std::string_view sv, size_t max_codepoints, std::string_view ellipsis) {
    if (max_codepoints == 0) return std::string(ellipsis);
    size_t off = 0;
    size_t count = 0;
    size_t cut_byte = sv.size();
    const size_t keep = max_codepoints > 1 ? (max_codepoints - 1) : 1;
    while (off < sv.size()) {
        if (count == keep) cut_byte = off;
        next_codepoint(sv, off);
        ++count;
        if (count > max_codepoints) {
            std::string out(sv.substr(0, cut_byte));
            out.append(ellipsis);
            return out;
        }
    }
    return std::string(sv);
}

uint32_t UnicodeText::fold_codepoint(uint32_t cp) noexcept {
    // 1. Basic ASCII
    if (cp >= 'A' && cp <= 'Z') return cp + 32u;

    // 2. Latin-1 Supplement (U+00C0..U+00D6, U+00D8..U+00DE -> +32)
    if ((cp >= 0x00C0u && cp <= 0x00D6u) || (cp >= 0x00D8u && cp <= 0x00DEu)) {
        return cp + 32u;
    }
    if (cp == 0x0178u) return 0x00FFu; // Y with diaeresis

    // 3. Latin Extended-A (U+0100..U+0177 alternating even/odd pairs)
    if (cp >= 0x0100u && cp <= 0x012Eu && (cp % 2u == 0u)) return cp + 1u;
    if (cp == 0x0130u) return 'i'; // Turkish dotted capital I -> i
    if (cp >= 0x0132u && cp <= 0x0136u && (cp % 2u == 0u)) return cp + 1u;
    if (cp >= 0x0139u && cp <= 0x0147u && (cp % 2u == 1u)) return cp + 1u;
    if (cp >= 0x014Au && cp <= 0x0176u && (cp % 2u == 0u)) return cp + 1u;
    if (cp >= 0x0179u && cp <= 0x017Du && (cp % 2u == 1u)) return cp + 1u;

    // 4. Cyrillic (Russian, Ukrainian, Belarusian, Serbian, Bulgarian, Kazakh, etc.)
    //    - U+0400..U+040F (Io/Yo U+0401, Dje, Gje, Ukrainian Ye U+0404, Yi U+0407, I U+0406, Je, Lje, Nje, Tshe, Kje, Dzhe) -> +0x50 (U+0450..U+045F)
    if (cp >= 0x0400u && cp <= 0x040Fu) return cp + 0x50u;
    //    - Standard Russian/Cyrillic uppercase А..Я (U+0410..U+042F) -> а..я (U+0430..U+044F)
    if (cp >= 0x0410u && cp <= 0x042Fu) return cp + 0x20u;
    //    - Extended Cyrillic U+0460..U+0480 (even -> odd)
    if (cp >= 0x0460u && cp <= 0x0480u && (cp % 2u == 0u)) return cp + 1u;
    //    - Extended Cyrillic U+048A..U+04BE (even -> odd, includes Ukrainian Ghe with upturn Ґ U+0490 -> ґ U+0491)
    if (cp >= 0x048Au && cp <= 0x04BEu && (cp % 2u == 0u)) return cp + 1u;
    if (cp == 0x04C0u) return 0x04CFu;
    if (cp >= 0x04C1u && cp <= 0x04CDu && (cp % 2u == 1u)) return cp + 1u;
    if (cp >= 0x04D0u && cp <= 0x052Eu && (cp % 2u == 0u)) return cp + 1u;

    // 5. Greek & Coptic (U+0391..U+03A1, U+03A3..U+03AB -> +0x20)
    if ((cp >= 0x0391u && cp <= 0x03A1u) || (cp >= 0x03A3u && cp <= 0x03ABu)) return cp + 0x20u;
    if (cp == 0x03C2u) return 0x03C3u; // Final sigma -> sigma

    // 6. Armenian (U+0531..U+0556 -> +0x30)
    if (cp >= 0x0531u && cp <= 0x0556u) return cp + 0x30u;

    // 7. Georgian Mtavruli (U+1C90..U+1CBA -> U+10D0..U+10FA)
    if (cp >= 0x1C90u && cp <= 0x1CBAu) return cp - 0xBC0u;

    // 8. Fullwidth ASCII (U+FF21..U+FF3A -> +0x20)
    if (cp >= 0xFF21u && cp <= 0xFF3Au) return cp + 0x20u;

    return cp;
}

std::string UnicodeText::case_fold_utf8(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    size_t off = 0;
    while (off < sv.size()) {
        const uint32_t cp = next_codepoint(sv, off);
        // Strip invisible Variation Selector-16 (U+FE0F) during search folding so emoji with/without VS16 match identically!
        if (cp == 0xFE0Fu || cp == 0xFE0Eu) continue;
        append_utf8(out, fold_codepoint(cp));
    }
    return out;
}

bool UnicodeText::contains_ci(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    const std::string h = case_fold_utf8(haystack);
    const std::string n = case_fold_utf8(needle);
    if (n.empty()) return true;
    return h.find(n) != std::string::npos;
}

bool UnicodeText::equals_ci(std::string_view a, std::string_view b) {
    return case_fold_utf8(a) == case_fold_utf8(b);
}

namespace {

std::vector<uint32_t> decode_folded_cps(std::string_view sv) {
    std::vector<uint32_t> cps;
    cps.reserve(sv.size());
    size_t off = 0;
    while (off < sv.size()) {
        const uint32_t cp = UnicodeText::next_codepoint(sv, off);
        if (cp == 0xFE0Fu || cp == 0xFE0Eu) continue;
        cps.push_back(UnicodeText::fold_codepoint(cp));
    }
    return cps;
}

bool glob_single_cps(const std::vector<uint32_t>& pat, const std::vector<uint32_t>& str) noexcept {
    size_t p = 0, s = 0;
    size_t star_p = static_cast<size_t>(-1);
    size_t match_s = 0;

    while (s < str.size()) {
        if (p < pat.size() && (pat[p] == '?' || pat[p] == str[s])) {
            ++p;
            ++s;
        } else if (p < pat.size() && pat[p] == '*') {
            star_p = p++;
            match_s = s;
        } else if (star_p != static_cast<size_t>(-1)) {
            p = star_p + 1;
            s = ++match_s;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}

} // namespace

bool UnicodeText::glob_match_utf8(std::string_view pattern_list, std::string_view candidate) {
    if (pattern_list.empty()) return false;
    const std::vector<uint32_t> cand_cps = decode_folded_cps(candidate);

    size_t pos = 0;
    while (pos <= pattern_list.size()) {
        const size_t sep = pattern_list.find(';', pos);
        std::string_view pat = (sep == std::string_view::npos)
            ? pattern_list.substr(pos)
            : pattern_list.substr(pos, sep - pos);
        while (!pat.empty() && pat.front() == ' ') pat.remove_prefix(1);
        while (!pat.empty() && pat.back() == ' ') pat.remove_suffix(1);
        if (!pat.empty()) {
            const std::vector<uint32_t> pat_cps = decode_folded_cps(pat);
            if (glob_single_cps(pat_cps, cand_cps)) return true;
        }
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return false;
}

int UnicodeText::natural_compare_ci(std::string_view a, std::string_view b) noexcept {
    size_t ia = 0, ib = 0;
    while (ia < a.size() && ib < b.size()) {
        const uint8_t ba = static_cast<uint8_t>(a[ia]);
        const uint8_t bb = static_cast<uint8_t>(b[ib]);
        if (ba >= '0' && ba <= '9' && bb >= '0' && bb <= '9') {
            size_t za = ia;
            while (za < a.size() && a[za] == '0') ++za;
            size_t zb = ib;
            while (zb < b.size() && b[zb] == '0') ++zb;

            size_t ea = za;
            while (ea < a.size() && a[ea] >= '0' && a[ea] <= '9') ++ea;
            size_t eb = zb;
            while (eb < b.size() && b[eb] >= '0' && b[eb] <= '9') ++eb;

            const size_t len_a = ea - za;
            const size_t len_b = eb - zb;
            if (len_a != len_b) return (len_a < len_b) ? -1 : 1;
            for (size_t k = 0; k < len_a; ++k) {
                if (a[za + k] != b[zb + k]) return (a[za + k] < b[zb + k]) ? -1 : 1;
            }
            if ((za - ia) != (zb - ib)) return ((za - ia) > (zb - ib)) ? -1 : 1;
            ia = ea;
            ib = eb;
            continue;
        }
        const uint32_t cpa = fold_codepoint(next_codepoint(a, ia));
        const uint32_t cpb = fold_codepoint(next_codepoint(b, ib));
        if (cpa != cpb) return (cpa < cpb) ? -1 : 1;
    }
    if (ia == a.size() && ib == b.size()) return 0;
    return (ia == a.size()) ? -1 : 1;
}

int UnicodeText::fuzzy_score_utf8(std::string_view needle, std::string_view haystack) {
    if (needle.empty()) return 1;
    const std::vector<uint32_t> n_cps = decode_folded_cps(needle);
    const std::vector<uint32_t> h_cps = decode_folded_cps(haystack);

    size_t ni = 0;
    int total = 0;
    int streak = 0;
    for (size_t hi = 0; hi < h_cps.size() && ni < n_cps.size(); ++hi) {
        while (ni < n_cps.size() && n_cps[ni] == ' ') ++ni;
        if (ni >= n_cps.size()) break;

        if (n_cps[ni] == h_cps[hi]) {
            int bonus = 10 + streak * 6;
            if (hi == 0 || h_cps[hi - 1] == ' ' || h_cps[hi - 1] == ':' ||
                h_cps[hi - 1] == '-' || h_cps[hi - 1] == '/' || h_cps[hi - 1] == '\\' || h_cps[hi - 1] == '_') {
                bonus += 15;
            }
            total += bonus;
            ++streak;
            ++ni;
        } else {
            streak = 0;
        }
    }
    while (ni < n_cps.size() && n_cps[ni] == ' ') ++ni;
    if (ni < n_cps.size()) return 0;
    return total;
}

} // namespace expstrap::core
