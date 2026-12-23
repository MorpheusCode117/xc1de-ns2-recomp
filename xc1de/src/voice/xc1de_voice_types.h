// SPDX-License-Identifier: GPL-3.0-or-later
// Party voice subtitles: the data shared by the pack loader, the director and the renderer.
// Ported from xc2/src/voice of xc2-ns2-recomp (https://github.com/weile10000/xc2-ns2-recomp, GPL-3.0-or-later).
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace xc1de::voice {

enum class Priority : uint8_t {
    Banter = 0,     // after a battle: the wide bar at the bottom, always shown
    Tactical = 1,   // battle callouts
    Ambient = 2,    // Art names, thanks, encouragement
    Shout = 3,      // one-word shouts
};

enum class Density : uint8_t { Minimal = 0, Balanced = 1, Full = 2 };

struct Speaker {
    std::string name = "???";
    uint32_t color = 0x38BDF8FFu;   // RGBA
};

struct Cue {
    uint16_t speaker = 0;
    Priority priority = Priority::Tactical;
    float duration = 0.f;           // seconds of the recording, 0 = unknown
    std::string text;
};

// One subtitle pack: voice_subtitles/<language>.json, same schema as the XC2 packs. Text only, none ships with the project.
class Pack {
public:
    bool load(const std::string& json, std::string* error);
    const Cue* cue(const std::string& event) const;
    const Speaker& speaker(uint16_t id) const;
    const std::unordered_map<std::string, Cue>& cues() const { return cues_; }

private:
    std::unordered_map<uint16_t, Speaker> speakers_;
    std::unordered_map<std::string, Cue> cues_;
};

// Decodes the code point at `i` (malformed bytes come back one by one) and returns how many bytes it took.
inline size_t utf8_next(const std::string& s, size_t i, uint32_t& cp) {
    const auto at = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned char c = at(i);
    const size_t n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (n == 1 || i + n > s.size()) {
        cp = c;
        return 1;
    }
    cp = c & (0xFFu >> (n + 1));
    for (size_t k = 1; k < n; ++k) cp = (cp << 6) | (at(i + k) & 0x3Fu);
    return n;
}

// Chinese, Japanese and Korean signs: two columns wide.
inline bool is_wide(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) || (cp >= 0xAC00 && cp <= 0xD7A3) ||
           (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFD);
}

inline bool is_hangul(uint32_t cp) { return (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0x1100 && cp <= 0x11FF); }

// A right-to-left pack stores its lines in visual order, already shaped (the convention of the XC2 packs).
inline bool is_rtl(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        i += utf8_next(s, i, cp);
        if ((cp >= 0x0590 && cp <= 0x08FF) || (cp >= 0xFB1D && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF)) return true;
    }
    return false;
}

}  // namespace xc1de::voice
