// SPDX-License-Identifier: GPL-3.0-or-later
#include "xc1de_voice_renderer.h"

#include <algorithm>
#include <cmath>

namespace xc1de::voice {
namespace {

constexpr uint32_t kAether = 0x56C8FA00u, kGold = 0xE8D28C00u, kNight = 0x06101C00u, kWhite = 0xF8FAFC00u, kBlack = 0u;
constexpr float kOpacity = 0.92f;
constexpr float kBattleBottom = 0.91f;   // of the height: under it the game shows its button help
constexpr float kBanterBottom = 0.86f;
constexpr float kMargin = 0.012f;        // of the width

uint32_t fade(uint32_t rgba, float a) {
    return (rgba & 0xFFFFFF00u) | static_cast<uint32_t>(std::clamp(a, 0.f, 1.f) * 255.f + 0.5f);
}

float smooth(float t) {
    const float u = 1.f - std::clamp(t, 0.f, 1.f);
    return 1.f - u * u * u;
}

// The portrait sheet: one row of three 136x120 pictures per character (shouting, eyes closed, calm).
constexpr float kFaceW = 136.f, kFaceH = 120.f, kFaceHalf = 46.f;
struct FaceCenter {
    uint8_t row, x, y;
};
constexpr FaceCenter kFaces[] = {{0, 68, 56}, {1, 70, 56}, {2, 70, 60}, {3, 66, 54}, {4, 68, 58}, {5, 70, 60}, {6, 70, 60},
                                 {7, 70, 54}, {8, 76, 58}, {9, 70, 56}, {10, 68, 56}, {13, 68, 70}, {14, 68, 66}};

// The row is the character number - 1. One character is number 3, then 8 later in the story, with the voice of 3 all along:
// the picture follows the number that is in the party, and stays the early one when the party is not known.
const FaceCenter* face_row(uint16_t speaker, bool late) {
    const int row = speaker == 3 && late ? 7 : speaker - 1;
    for (const FaceCenter& f : kFaces)
        if (f.row == row) return &f;
    return nullptr;
}

// Draws one plate, mirrored for a right-to-left pack.
struct Pen {
    const nxrt::gfx::HudCanvas& c;
    float x0, x1, alpha;
    bool mirror;

    float x(float v) const { return mirror ? x0 + x1 - v : v; }
    void hgrad(float a, float y, float b, float bottom, uint32_t rgb, float la, float ra) const {
        if (b <= a) return;
        const uint32_t l = fade(rgb, la * alpha), r = fade(rgb, ra * alpha);
        if (mirror) c.rect_filled_hgrad(x(b), y, x(a), bottom, r, l);
        else c.rect_filled_hgrad(a, y, b, bottom, l, r);
    }
    void poly_hgrad(const float* xy, int n, float a, float b, uint32_t rgb, float la, float ra) const {
        float p[16];
        for (int i = 0; i < n; ++i) {
            p[i * 2] = x(xy[i * 2]);
            p[i * 2 + 1] = xy[i * 2 + 1];
        }
        const uint32_t l = fade(rgb, la * alpha), r = fade(rgb, ra * alpha);
        if (mirror) c.convex_poly_hgrad(p, n, x(b), x(a), r, l);
        else c.convex_poly_hgrad(p, n, a, b, l, r);
    }
    void diamond(float cx, float cy, float q, uint32_t rgb, float a) const {
        c.quad_filled(cx, cy - q, cx + q, cy, cx, cy + q, cx - q, cy, fade(rgb, a * alpha));
    }
    // `at` is the side the line starts from: its left end, or its right end when mirrored.
    void text(float at, float y, float size, float w, uint32_t rgb, const std::string& s) const {
        c.text_outlined(mirror ? x(at) - w : at, y, size, fade(rgb, alpha), fade(kBlack, 0.84f * alpha), s.c_str());
    }
};

float text_width(const nxrt::gfx::HudCanvas& c, float size, const std::string& s) {
    float w = 0.f;
    c.measure_text(size, s.c_str(), &w, nullptr);
    return w;
}

struct Layout {
    float s, name_size, text_size, left, wing, top, plate_w, plate_h, head, line_h, width, height;
};

Layout measure_card(const nxrt::gfx::HudCanvas& c, const Card& card, const Style& style, bool banter) {
    Layout l;
    l.s = static_cast<float>(c.height) / 1080.f;
    // the font's size is its full line height here, about 1.3 times the size of the letters
    l.name_size = (banter ? 25.f : 23.f) * l.s * style.text_scale;
    l.text_size = (banter ? 32.f : 28.5f) * l.s * style.text_scale;
    l.line_h = l.text_size;
    l.left = (banter ? 96.f : 80.f) * l.s;
    l.wing = (banter ? 48.f : 4.f) * l.s;
    l.top = 8.f * l.s;
    const float max_w = (banter ? 860.f : 372.f) * l.s;
    if (card.wrap_size != l.text_size || card.wrap_width != max_w) {
        const auto measure = [&](const std::string& t) { return text_width(c, l.text_size, t); };
        card.lines = wrap_text(card.cue->text, max_w, style.max_lines, measure);
        card.widest = 0.f;
        for (const auto& t : card.lines) card.widest = std::max(card.widest, measure(t));
        card.wrap_size = l.text_size;
        card.wrap_width = max_w;
    }
    const float text_w = std::max(card.widest, text_width(c, l.name_size, card.speaker->name) + 36.f * l.s);
    l.plate_w = banter ? std::clamp(l.left + text_w + 54.f * l.s, 730.f * l.s, 1010.f * l.s) : 470.f * l.s;
    l.head = (banter ? 5.f : 3.f) * l.s + l.name_size;
    l.plate_h = std::max((banter ? 84.f : 73.f) * l.s, l.head + 4.f * l.s + l.line_h * static_cast<float>(card.lines.size()) + 8.f * l.s);
    l.width = l.plate_w + 2.f * l.wing;
    l.height = l.plate_h + l.top + 4.f * l.s;
    return l;
}

void draw_portrait(const Pen& pen, float cx, float cy, float r, const Card& card, uint32_t ring, const Style& style, bool banter) {
    const auto& c = pen.c;
    const float a = pen.alpha, s = r / (banter ? 36.f : 29.f);
    c.circle_filled(cx, cy, r + 3.f * s, fade(0x040A1200u, 0.85f * a));
    c.circle_filled(cx, cy, r, fade(0x0A162400u, 0.94f * a));
    const FaceCenter* face = style.faces ? face_row(card.cue->speaker, style.late_portrait) : nullptr;
    if (face && face->row < style.face_rows) {
        const float in = r - s, sheet_h = kFaceH * static_cast<float>(style.face_rows);
        const float fx = (banter ? 2.f : 0.f) * kFaceW + face->x, fy = static_cast<float>(face->row) * kFaceH + face->y;
        c.image_rounded(style.faces, cx - in, cy - in, cx + in, cy + in, (fx - kFaceHalf) / (3.f * kFaceW), (fy - kFaceHalf) / sheet_h,
                        (fx + kFaceHalf) / (3.f * kFaceW), (fy + kFaceHalf) / sheet_h, in, fade(0xFFFFFF00u, a));
    } else if (const std::string& name = card.speaker->name; !name.empty()) {
        uint32_t cp = 0;
        // the first letter; a right-to-left name starts at its right end
        size_t at = 0, n = utf8_next(name, 0, cp);
        if (is_rtl(name)) {
            at = name.size() - 1;
            while (at > 0 && (static_cast<unsigned char>(name[at]) & 0xC0) == 0x80) --at;
            n = name.size() - at;
        }
        const std::string initial = name.substr(at, n);
        float w = 0.f, h = 0.f;
        c.measure_text(r * 1.4f, initial.c_str(), &w, &h);
        c.text(cx - w * 0.5f, cy - h * 0.5f, r * 1.4f, fade(ring, a), initial.c_str());
    }
    const float k = std::max(2.f, r * 0.085f);
    c.circle(cx, cy, r, fade(ring, 0.95f * a), k);
    pen.diamond(cx, cy - r, std::max(2.6f, r * 0.14f), ring, 1.f);
}

// `x`, `y`: the top left corner of the card.
void draw_card(const nxrt::gfx::HudCanvas& c, const Card& card, const Layout& l, float x, float y, const Style& style, bool banter,
               float alpha) {
    const float s = l.s, op = kOpacity;
    const float x0 = x + l.wing, y0 = y + l.top, x1 = x0 + l.plate_w, y1 = y0 + l.plate_h;
    const float ch = 11.f * s, rail = std::max(1.5f, 1.8f * s);
    const uint32_t color = card.speaker->color & 0xFFFFFF00u;
    const Pen pen{c, x0, x1, alpha, is_rtl(card.cue->text)};
    if (banter) {
        const float body = 0.96f * op;
        pen.hgrad(x0 - l.wing, y0, x0, y1, kNight, 0.f, body);
        pen.hgrad(x1, y0, x1 + l.wing, y1, kNight, body, 0.f);
        pen.hgrad(x0, y0, x1, y1, kNight, body, body);
        // two rails that fade out on both sides: blue above, pale gold below
        const float mid = (x0 + x1) * 0.5f, reach = 0.8f * l.wing;
        pen.hgrad(x0 - reach, y0, mid, y0 + rail, kAether, 0.f, 0.93f);
        pen.hgrad(mid, y0, x1 + reach, y0 + rail, kAether, 0.93f, 0.f);
        pen.hgrad(x0 - reach, y1 - rail, mid, y1, kGold, 0.f, 0.7f);
        pen.hgrad(mid, y1 - rail, x1 + reach, y1, kGold, 0.7f, 0.f);
        pen.diamond(pen.x(x1 - 14.f * s), (y0 + y1) * 0.5f, 4.2f * s, kAether, 0.66f);
    } else {
        // the plate fades out towards the middle of the screen
        const float half = x0 + l.plate_w * 0.5f, far_x = x0 + l.plate_w * 0.85f;
        const float body[] = {x0 + ch, y0, half, y0, half, y1, x0, y1, x0, y0 + ch};
        pen.poly_hgrad(body, 5, x0, half, kNight, op, op * 0.86f);
        pen.hgrad(half, y0, far_x, y1, kNight, op * 0.86f, op * 0.42f);
        pen.hgrad(far_x, y0, x1, y1, kNight, op * 0.42f, 0.f);
        const float rise = x0 + ch + l.plate_w * 0.48f;
        pen.hgrad(x0 + ch, y0, rise, y0 + rail, kAether, 0.92f, 0.85f);
        pen.hgrad(rise, y0, x0 + ch + l.plate_w * 0.8f, y0 + rail, kAether, 0.85f, 0.f);
        pen.hgrad(x0, y1 - rail, x1 - ch, y1, kAether, 0.78f, 0.f);
        const float h = rail * 0.5f;
        const float frame[] = {pen.x(x0 + ch), y0 + h, pen.x(x0 + h), y0 + ch, pen.x(x0 + h), y1};
        c.polyline(frame, 3, fade(kAether, 0.92f * alpha), false, rail);
        pen.hgrad(x0 + 2.5f * s, y0 + ch + 2.f * s, x0 + 5.5f * s, y1 - 4.f * s, color, 0.85f, 0.85f);
    }
    draw_portrait(pen, pen.x(x0 + (banter ? 44.f : 34.f) * s), y0 + std::min(l.plate_h * 0.5f, 46.f * s), (banter ? 36.f : 29.f) * s,
                  card, banter ? color : kAether, style, banter);
    const float tx = x0 + l.left, sep = y0 + l.head;
    pen.hgrad(tx, sep, x1 - 24.f * s, sep + std::max(1.f, s), banter ? color : kAether, 0.5f, 0.f);
    pen.text(tx, y0 + (banter ? 3.f : 2.f) * s, l.name_size, text_width(c, l.name_size, card.speaker->name), color, card.speaker->name);
    for (size_t i = 0; i < card.lines.size(); ++i)
        pen.text(tx, sep + 3.f * s + static_cast<float>(i) * l.line_h, l.text_size, text_width(c, l.text_size, card.lines[i]), kWhite,
                 card.lines[i]);
}

}  // namespace

void render(const nxrt::gfx::HudCanvas& c, const Director& d, const Style& style) {
    if (!c.width || !c.height) return;
    const float w = static_cast<float>(c.width), h = static_cast<float>(c.height), gap = 8.f * h / 1080.f;
    for (int zone = 0; zone < 3; ++zone) {   // left, right, banter bar
        const bool banter = zone == 2;
        const auto& cards = banter ? d.banter() : d.cards();
        float bottom = h * (banter ? kBanterBottom : kBattleBottom), newest = 0.f;
        // the newest card is at the bottom, the others have moved up
        for (auto it = cards.rbegin(); it != cards.rend(); ++it) {
            if (!banter && d.side(it->cue->speaker) != zone) continue;
            const Layout l = measure_card(c, *it, style, banter);
            const float x = banter ? (w - l.width) * 0.5f : zone == 0 ? w * kMargin : w * (1.f - kMargin) - l.width;
            const float shift = newest > 0.f && !banter ? (1.f - smooth(it->slide)) * newest : 0.f;
            draw_card(c, *it, l, x, bottom - l.height + shift, style, banter, banter ? it->alpha(0.16f, 0.35f) : it->alpha(0.12f, 0.25f));
            bottom -= l.height + gap;
            if (newest == 0.f) newest = l.height + gap;
        }
    }
}

void render_log(const nxrt::gfx::HudCanvas& c, const std::deque<LogEntry>& log) {
    const float s = static_cast<float>(c.height) / 1080.f, w = static_cast<float>(c.width);
    const float x0 = (w - 1100.f * s) * 0.5f, x1 = x0 + 1100.f * s, y0 = 130.f * s, y1 = 900.f * s, size = 26.f * s, pad = 24.f * s;
    c.rect_filled(x0, y0, x1, y1, fade(kNight, 0.94f), 6.f * s);
    c.rect(x0, y0, x1, y1, fade(kAether, 0.8f), 6.f * s, std::max(1.f, 1.5f * s));
    c.text(x0 + pad, y0 + 14.f * s, 28.f * s, fade(kAether, 1.f), "Voice Log  (Ctrl+F5)");
    float y = y1 - 16.f * s;
    for (auto it = log.rbegin(); it != log.rend(); ++it) {   // newest at the bottom
        const auto lines = wrap_text(it->cue->text, x1 - x0 - 250.f * s - pad, 3, [&](const std::string& t) { return text_width(c, size, t); });
        y -= size * static_cast<float>(lines.size()) + 6.f * s;
        if (y < y0 + 56.f * s) break;
        c.text(x0 + pad, y, size, it->speaker->color, it->speaker->name.c_str());
        for (size_t i = 0; i < lines.size(); ++i) c.text(x0 + 250.f * s, y + size * static_cast<float>(i), size, fade(kWhite, 1.f), lines[i].c_str());
    }
}

void render_toast(const nxrt::gfx::HudCanvas& c, const std::string& text, float alpha) {
    const float s = static_cast<float>(c.height) / 1080.f, size = 24.f * s, w = text_width(c, size, text);
    const float x = (static_cast<float>(c.width) - w) * 0.5f, y = 30.f * s;
    c.rect_filled(x - 14.f * s, y - 6.f * s, x + w + 14.f * s, y + size + 6.f * s, fade(kNight, 0.85f * alpha), 4.f * s);
    c.text(x, y, size, fade(kWhite, alpha), text.c_str());
}

}  // namespace xc1de::voice
