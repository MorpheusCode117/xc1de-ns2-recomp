// SPDX-License-Identifier: GPL-3.0-or-later
// Line breaking for the voice cards.
#include <algorithm>

#include "xc1de_voice_renderer.h"

namespace xc1de::voice {
namespace {

// A closing sign never starts a line, an opening one never ends it.
constexpr char32_t kClosing[] =
    U"\u3001\u3002\uFF0C\uFF0E\uFF01\uFF1F\u2026\uFF1A\uFF1B\u300D\u300F\uFF09\u3011\u300B\u3009\u2019\u201D\u3005\u30FC"
    U"\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7"
    U"\u30FB\uFF5E!?.,:;%)";
constexpr char32_t kOpening[] = U"\u300C\u300E\uFF08\u3010\u300A\u3008\u2018\u201C(";

bool one_of(const char32_t* set, uint32_t cp) {
    for (; *set; ++set)
        if (*set == cp) return true;
    return false;
}

// 1 = katakana, 2 = Latin letters and digits, 0 = anything else: a run of one kind stays in one piece.
int run_kind(uint32_t cp) {
    if (cp >= 0x30A1 && cp <= 0x30FC) return 1;
    if ((cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '\'') return 2;
    return 0;
}

std::vector<std::string> split_signs(const std::string& s) {
    std::vector<std::string> out;
    bool glue = false;
    int last = 0;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        const size_t n = utf8_next(s, i, cp);
        const int kind = run_kind(cp);
        if (out.empty() || !(glue || cp == ' ' || one_of(kClosing, cp) || (kind && kind == last))) out.emplace_back();
        out.back().append(s, i, n);
        glue = one_of(kOpening, cp);
        last = kind;
        i += n;
    }
    return out;
}

// Words with the space that follows. French double punctuation and quotes stay with their word.
std::vector<std::string> split_words(const std::string& s) {
    std::vector<std::string> out(1);
    for (size_t i = 0; i < s.size(); ++i) {
        out.back() += s[i];
        if (s[i] != ' ' || i + 1 >= s.size()) continue;
        const bool before = std::string_view("!?:;").find(s[i + 1]) != std::string_view::npos || s.compare(i + 1, 2, "\xC2\xBB") == 0;
        const bool after = i >= 2 && s.compare(i - 2, 2, "\xC2\xAB") == 0;
        if (!before && !after) out.emplace_back();
    }
    return out;
}

std::string trimmed(const std::string& s) {
    const size_t a = s.find_first_not_of(' ');
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(' ') - a + 1);
}

void drop_last_sign(std::string& s) {
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

}  // namespace

std::vector<std::string> wrap_text(const std::string& text, float width, int max_lines,
                                   const std::function<float(const std::string&)>& measure) {
    bool wide = false, hangul = false;
    for (size_t i = 0; i < text.size();) {
        uint32_t cp = 0;
        i += utf8_next(text, i, cp);
        hangul |= is_hangul(cp);
        wide |= is_wide(cp);
    }
    const bool rtl = is_rtl(text);
    std::vector<std::string> parts = wide && !hangul ? split_signs(text) : split_words(text);
    // Visual order: the sentence starts at the right end, so the first line is made of the last words.
    if (rtl) {
        std::reverse(parts.begin(), parts.end());
        for (auto& p : parts)
            if (p.empty() || p.back() != ' ') p += ' ';
    }
    std::vector<std::string> lines;
    std::string cur;
    for (const std::string& p : parts) {
        const std::string next = rtl ? p + cur : cur + p;
        if (!trimmed(cur).empty() && measure(trimmed(next)) > width) {
            lines.push_back(trimmed(cur));
            cur = p;
        } else {
            cur = next;
        }
    }
    if (!trimmed(cur).empty()) lines.push_back(trimmed(cur));
    if (max_lines > 0 && lines.size() > static_cast<size_t>(max_lines)) {
        lines.resize(static_cast<size_t>(max_lines));
        std::string& last = lines.back();
        if (rtl) {
            last = "..." + last;
        } else {
            while (!last.empty() && measure(last + "...") > width) drop_last_sign(last);
            last += "...";
        }
    }
    return lines;
}

}  // namespace xc1de::voice
