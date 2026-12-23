// SPDX-License-Identifier: GPL-3.0-or-later
// Subtitle pack loader. The JSON reader comes from xc2-ns2-recomp (xc2/src/voice/xc2_voice_db.cpp, GPL-3.0-or-later), with a
// nesting limit added: a pack is a file somebody downloaded.
#include <algorithm>
#include <cstdlib>
#include <utility>

#include "xc1de_voice_types.h"

namespace xc1de::voice {
namespace {

constexpr int kMaxDepth = 32;
constexpr size_t kMaxText = 1200;   // bytes: no real line comes near it

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    double num = 0.0;
    std::string str;
    std::vector<std::pair<std::string, Json>> obj;   // array items are read and dropped: a pack has none that matter

    const Json* get(const char* key) const {
        for (const auto& [k, v] : obj)
            if (k == key) return &v;
        return nullptr;
    }
    std::string text(const char* key) const {
        const Json* v = get(key);
        return v && v->type == String ? v->str : std::string();
    }
    double number(const char* key, double def) const {
        const Json* v = get(key);
        return v && v->type == Number ? v->num : def;
    }
};

class Reader {
public:
    explicit Reader(const std::string& s) : s_(s) {
        if (s_.compare(0, 3, "\xEF\xBB\xBF") == 0) p_ = 3;
    }

    bool value(Json& out, int depth = 0) {
        if (depth > kMaxDepth) return false;
        ws();
        if (p_ >= s_.size()) return false;
        const char c = s_[p_];
        if (c == '{' || c == '[') {
            const bool object = c == '{';
            const char end = object ? '}' : ']';
            out.type = object ? Json::Object : Json::Array;
            ++p_;
            ws();
            if (eat(end)) return true;
            for (;;) {
                std::string key;
                if (object) {
                    ws();
                    if (!string(key)) return false;
                    ws();
                    if (!eat(':')) return false;
                }
                Json v;
                if (!value(v, depth + 1)) return false;
                if (object) out.obj.emplace_back(std::move(key), std::move(v));
                ws();
                if (eat(',')) continue;
                return eat(end);
            }
        }
        if (c == '"') {
            out.type = Json::String;
            return string(out.str);
        }
        if (word("true") || word("false")) {
            out.type = Json::Bool;
            return true;
        }
        if (word("null")) return true;
        char* end = nullptr;
        out.num = std::strtod(s_.c_str() + p_, &end);
        if (end == s_.c_str() + p_) return false;
        p_ = static_cast<size_t>(end - s_.c_str());
        out.type = Json::Number;
        return true;
    }

private:
    const std::string& s_;
    size_t p_ = 0;

    void ws() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) ++p_;
    }
    bool eat(char c) {
        if (p_ >= s_.size() || s_[p_] != c) return false;
        ++p_;
        return true;
    }
    bool word(const char* w) {
        const std::string k(w);
        if (s_.compare(p_, k.size(), k) != 0) return false;
        p_ += k.size();
        return true;
    }
    bool hex4(uint32_t& out) {
        if (p_ + 4 > s_.size()) return false;
        const std::string h = s_.substr(p_, 4);
        char* end = nullptr;
        out = static_cast<uint32_t>(std::strtoul(h.c_str(), &end, 16));
        p_ += 4;
        return end == h.c_str() + 4;
    }
    static void put_utf8(std::string& d, uint32_t cp) {
        if (cp < 0x80) {
            d.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            d.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            d.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            d.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            d.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            d.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            d.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            d.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            d.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            d.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    bool string(std::string& out) {
        if (!eat('"')) return false;
        while (p_ < s_.size()) {
            const char c = s_[p_++];
            if (c == '"') return true;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (p_ >= s_.size()) return false;
            const char e = s_[p_++];
            if (e == 'u') {
                uint32_t cp = 0, lo = 0;
                if (!hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF && s_.compare(p_, 2, "\\u") == 0) {
                    p_ += 2;
                    if (!hex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                put_utf8(out, cp);
            } else if (e == 'n' || e == 'r' || e == 't' || e == 'b' || e == 'f') {
                out.push_back(' ');   // a subtitle is one paragraph
            } else {
                out.push_back(e);     // \" \\ \/
            }
        }
        return false;
    }
};

uint32_t parse_color(const std::string& s, uint32_t def) {
    if (s.size() != 7 || s[0] != '#') return def;
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str() + 1, &end, 16);
    return end == s.c_str() + 7 ? (static_cast<uint32_t>(v) << 8) | 0xFFu : def;
}

}  // namespace

bool Pack::load(const std::string& json, std::string* error) {
    Json root;
    if (!Reader(json).value(root) || root.type != Json::Object) {
        if (error) *error = "not a JSON object";
        return false;
    }
    std::unordered_map<uint16_t, Speaker> speakers;
    std::unordered_map<std::string, Cue> cues;
    if (const Json* list = root.get("speakers")) {
        for (const auto& [k, v] : list->obj) {
            Speaker s;
            if (std::string n = v.text("name"); !n.empty()) s.name = std::move(n);
            s.color = parse_color(v.text("color_hex"), s.color);
            speakers[static_cast<uint16_t>(std::strtoul(k.c_str(), nullptr, 10))] = std::move(s);
        }
    }
    if (const Json* list = root.get("cues")) {
        for (const auto& [k, v] : list->obj) {
            Cue c;
            c.text = v.text("text_full");
            if (c.text.empty() || c.text.size() > kMaxText) continue;
            c.speaker = static_cast<uint16_t>(std::clamp(v.number("speaker_id", 0), 0.0, 65535.0));
            c.priority = static_cast<Priority>(static_cast<int>(std::clamp(v.number("priority", 1), 0.0, 3.0)));
            c.duration = static_cast<float>(std::clamp(v.number("duration_sec", 0), 0.0, 20.0));
            cues[k] = std::move(c);
        }
    }
    if (cues.empty()) {
        if (error) *error = "no usable entry in \"cues\"";
        return false;
    }
    speakers_ = std::move(speakers);
    cues_ = std::move(cues);
    return true;
}

const Cue* Pack::cue(const std::string& event) const {
    const auto it = cues_.find(event);
    return it == cues_.end() ? nullptr : &it->second;
}

const Speaker& Pack::speaker(uint16_t id) const {
    static const Speaker unknown;
    const auto it = speakers_.find(id);
    return it == speakers_.end() ? unknown : it->second;
}

}  // namespace xc1de::voice
