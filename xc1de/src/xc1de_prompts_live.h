// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from the Xenoblade 3 build (xc3/src/xc3_prompts_live.h, itself taken from oakosb/xc3-ns2-recomp, GPL-3.0-or-later, at 8d09d1d).
// Live Xbox / PlayStation / Switch button prompt icon swapping for Xenoblade Chronicles: Definitive Edition (Switch 2 Edition).
//
// The game draws its button prompts from one HD BC7 atlas, /menu/image/icon_button.wilay (1024x512, 128x128 cells; the same pixels as
// Xenoblade 3's), and from a second copy of it where the cells it highlights (plus, Y, L, R, ZL, ZR) are drawn dark with a lime outline.
// Row 0: minus, plus (cols 2, 3) and X (North), Y (West), A (East), B (South) (cols 4..7). Row 1, cols 4..7: L, R, ZL, ZR.
//
// Each atlas is identified live in GPU texture memory by (NVN_FORMAT_BPTC_UNORM, width, height) + FNV-1a 64 hash
// of its first 4096 bytes of tiled storage (no game data shipped). Original Switch BC7 blocks are snapshotted across
// all mip levels before patching so F1 Settings -> Controls -> Controller / Prompts hot-swaps cleanly at runtime.#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

#include <nxrt/input.h>
#include <nxrt/log.h>
#include <nxrt/play.h>
#include <nxrt/tex_patch.h>

namespace xc1de::prompts {

namespace detail {

inline std::atomic<bool> g_stop{false};   // set by xc1de::prompts::shutdown(): the watcher thread leaves its loop

constexpr const char *kTag = "xc1de.prompts";
constexpr int kNvnFormatBptcUnorm = 0x4d;  // NVN_FORMAT_BPTC_UNORM (77)
constexpr int kBc7FastQuality = 2;

enum Style : int {
    kStyleSwitch = 0,
    kStyleXbox = 1,
    kStylePlayStation = 2,
};

enum PsGlyph : int {
    kPsTriangle = 0,
    kPsSquare = 1,
    kPsCircle = 2,
    kPsCross = 3,
};

struct AtlasSpec {
    const char *name;
    uint32_t width;
    uint32_t height;
    uint32_t cell;
    uint64_t prefix_hash;
    int look;   // kLookWhite, kLookHighlight (the copy whose highlighted cells are dark with a lime outline) or kLookHud
    int single = -1;   // >= 0: not an atlas but a texture holding one button, this slot's (kSlotRowCol order); the whole texture is drawn
    float ox = 0.0f;   // single: how far right of the cell's centre the game draws the button
};

constexpr int kLookWhite = 0, kLookHighlight = 1, kLookHud = 2;

constexpr size_t kAtlasCount = 5;
constexpr AtlasSpec kAtlases[kAtlasCount] = {
    {"icon_button.wilay",              1024, 512, 128, 0xa5eeb559b9f2c026ull, kLookWhite},
    {"icon_button.wilay (highlight)",  1024, 512, 128, 0x17be40b8071b3accull, kLookHighlight},
    {"icon_button.wilay (HUD)",         768, 384,  96, 0xbe8e1234c5ac1487ull, kLookHud},
    // single-button textures the HUD draws apart from the atlas (an A, the ZR of the "Story" prompt)
    {"A button",                         96,  96,  96, 0x0cc888545580b46full, kLookHud, 2, 0.0f},
    {"ZR button",                        96,  96,  96, 0x17b41db1012dc55eull, kLookHud, 9, 0.031f},
};

// Slots (kSlotRowCol order) drawn in the highlight style in the green copy: Y, plus, L, R, ZL, ZR.
constexpr bool kSlotGreen[10] = {false, true, false, false, false, true, true, true, true, true};

// The cells of the atlas that are patched: the face buttons X, Y, A, B (row 0, cols 4..7), then minus, plus (row 0, cols 2, 3) and
// L, R, ZL, ZR (row 1, cols 4..7).
constexpr int kSlotCount = 10;
constexpr int kSlotRowCol[kSlotCount][2] = {{0, 4}, {0, 5}, {0, 6}, {0, 7}, {0, 2}, {0, 3}, {1, 4}, {1, 5}, {1, 6}, {1, 7}};

struct TrackedAtlas {
    uint32_t tex_id = 0;
    int applied_style = -1;
    bool applied_label_abxy = false;
    bool saved = false;
    int fails = 0;   // consecutive failed writes: the game freed the texture and loaded the atlas again under a new id
    std::array<std::vector<uint8_t>, kSlotCount> orig_blocks{};
};

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline float smoothstep(float e0, float e1, float x) {
    const float t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

inline float sd_segment(float px, float py, float ax, float ay, float bx, float by) {
    const float pax = px - ax, pay = py - ay;
    const float bax = bx - ax, bay = by - ay;
    const float denom = bax * bax + bay * bay;
    const float h = denom > 1e-8f ? clamp01((pax * bax + pay * bay) / denom) : 0.0f;
    return std::hypot(pax - bax * h, pay - bay * h);
}

// Signed distance to a PlayStation face symbol in normalized cell coords [-0.5, +0.5].
inline float sd_ps_symbol(PsGlyph g, float px, float py) {
    constexpr float t = 0.044f;
    switch (g) {
        case kPsCross: {
            constexpr float s = 0.165f;
            return std::min(sd_segment(px, py, -s, -s, s, s), sd_segment(px, py, -s, s, s, -s)) - t;
        }
        case kPsCircle: {
            return std::fabs(std::hypot(px, py) - 0.175f) - t;
        }
        case kPsSquare: {
            constexpr float s = 0.155f;
            const float dx = std::fabs(px) - s;
            const float dy = std::fabs(py) - s;
            const float outer = std::hypot(std::max(dx, 0.0f), std::max(dy, 0.0f)) + std::min(std::max(dx, dy), 0.0f);
            return std::fabs(outer) - t;
        }
        case kPsTriangle: {
            const float ax = 0.0f, ay = -0.185f;
            const float bx = 0.185f, by = 0.145f;
            const float cx = -0.185f, cy = 0.145f;
            const float d0 = sd_segment(px, py, ax, ay, bx, by);
            const float d1 = sd_segment(px, py, bx, by, cx, cy);
            const float d2 = sd_segment(px, py, cx, cy, ax, ay);
            return std::min(d0, std::min(d1, d2)) - t;
        }
    }
    return 1.0f;
}

// Xbox Menu / PlayStation Options (three bars), the plus cell.
inline float sd_menu_bars(float px, float py) {
    const float d1 = sd_segment(px, py, -0.18f, -0.12f, 0.18f, -0.12f) - 0.032f;
    const float d2 = sd_segment(px, py, -0.18f, 0.00f, 0.18f, 0.00f) - 0.032f;
    const float d3 = sd_segment(px, py, -0.18f, 0.12f, 0.18f, 0.12f) - 0.032f;
    return std::min(d1, std::min(d2, d3));
}

inline float sd_round_box(float px, float py, float hx, float hy, float r) {
    const float qx = std::fabs(px) - (hx - r);
    const float qy = std::fabs(py) - (hy - r);
    return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

// Xbox View (two overlapping windows), the minus cell.
inline float sd_view_windows(float px, float py) {
    const float back = std::fabs(sd_round_box(px + 0.06f, py + 0.06f, 0.13f, 0.10f, 0.015f)) - 0.024f;
    const float front = std::fabs(sd_round_box(px - 0.06f, py - 0.06f, 0.13f, 0.10f, 0.015f)) - 0.024f;
    const float front_fill = sd_round_box(px - 0.06f, py - 0.06f, 0.12f, 0.09f, 0.015f);
    return std::min(std::max(back, -front_fill), front);
}

// PlayStation Create / Share (three rays), the minus cell.
inline float sd_ps_create(float px, float py) {
    const float d1 = sd_segment(px, py, -0.13f, 0.11f, -0.19f, -0.10f) - 0.028f;
    const float d2 = sd_segment(px, py, 0.00f, 0.12f, 0.00f, -0.15f) - 0.028f;
    const float d3 = sd_segment(px, py, 0.13f, 0.11f, 0.19f, -0.10f) - 0.028f;
    return std::min(d1, std::min(d2, d3));
}

// Stroke letters for LB RB LT RT L1 R1 L2 R2 and the face letters (y down), w x h box, stroke half-width t.
inline float sd_char(char ch, float px, float py, float w, float h, float t) {
    const float hw = w * 0.5f, hh = h * 0.5f;
    float d = 1e9f;
    auto seg = [&](float x0, float y0, float x1, float y1) {
        d = std::min(d, sd_segment(px, py, x0 * hw, y0 * hh, x1 * hw, y1 * hh) - t);
    };
    switch (ch) {
        case 'A':
            seg(-0.9f, 1.f, 0.f, -1.f);
            seg(0.f, -1.f, 0.9f, 1.f);
            seg(-0.5f, 0.35f, 0.5f, 0.35f);
            break;
        case 'X':
            seg(-0.85f, -1.f, 0.85f, 1.f);
            seg(0.85f, -1.f, -0.85f, 1.f);
            break;
        case 'Y':
            seg(-0.9f, -1.f, 0.f, 0.05f);
            seg(0.9f, -1.f, 0.f, 0.05f);
            seg(0.f, 0.05f, 0.f, 1.f);
            break;
        case 'L':
            seg(-0.85f, -1.f, -0.85f, 1.f);
            seg(-0.85f, 1.f, 0.90f, 1.f);
            break;
        case 'R':
            seg(-0.85f, -1.f, -0.85f, 1.f);
            seg(-0.85f, -1.f, 0.35f, -1.f);
            seg(0.35f, -1.f, 0.80f, -0.72f);
            seg(0.80f, -0.72f, 0.80f, -0.22f);
            seg(0.80f, -0.22f, 0.35f, 0.05f);
            seg(-0.85f, 0.05f, 0.35f, 0.05f);
            seg(0.15f, 0.05f, 0.85f, 1.f);
            break;
        case 'B':
            seg(-0.85f, -1.f, -0.85f, 1.f);
            seg(-0.85f, -1.f, 0.35f, -1.f);
            seg(0.35f, -1.f, 0.78f, -0.74f);
            seg(0.78f, -0.74f, 0.78f, -0.25f);
            seg(0.78f, -0.25f, 0.35f, -0.02f);
            seg(-0.85f, -0.02f, 0.42f, -0.02f);
            seg(0.42f, -0.02f, 0.86f, 0.25f);
            seg(0.86f, 0.25f, 0.86f, 0.74f);
            seg(0.86f, 0.74f, 0.42f, 1.f);
            seg(-0.85f, 1.f, 0.42f, 1.f);
            break;
        case 'T':
            seg(-0.95f, -1.f, 0.95f, -1.f);
            seg(0.f, -1.f, 0.f, 1.f);
            break;
        case '1':
            seg(-0.45f, -0.62f, 0.10f, -1.f);
            seg(0.10f, -1.f, 0.10f, 1.f);
            seg(-0.55f, 1.f, 0.65f, 1.f);
            break;
        case '2':
            seg(-0.78f, -0.58f, -0.42f, -0.96f);
            seg(-0.42f, -0.96f, 0.38f, -0.96f);
            seg(0.38f, -0.96f, 0.78f, -0.58f);
            seg(0.78f, -0.58f, 0.78f, -0.22f);
            seg(0.78f, -0.22f, -0.80f, 1.f);
            seg(-0.80f, 1.f, 0.85f, 1.f);
            break;
        default:
            break;
    }
    return d;
}

inline float sd_two_chars(const char *text, float px, float py) {
    if (!text[1]) return sd_char(text[0], px, py, 0.26f, 0.30f, 0.034f);
    constexpr float w = 0.16f, h = 0.26f, gap = 0.05f, t = 0.028f;
    const float off = (w + gap) * 0.5f;
    return std::min(sd_char(text[0], px + off, py, w, h, t), sd_char(text[1], px - off, py, w, h, t));
}

// What a patched cell shows. shape: 0 round disc, 1 L tab, 2 R tab, 3 ZL tab, 4 ZR tab. glyph: 0..3 PsGlyph, then the system glyphs
// (kArtMenu, kArtView, kArtCreate) or kArtText with the two letters in `text`.
enum ArtGlyph : int { kArtMenu = 4, kArtView = 5, kArtCreate = 6, kArtText = 7 };
struct Art {
    int shape = 0;
    int glyph = 0;
    const char *text = nullptr;
};

inline float sd_art_glyph(const Art &art, float u, float v) {
    switch (art.glyph) {
        case kArtMenu: return sd_menu_bars(u, v);
        case kArtView: return sd_view_windows(u, v);
        case kArtCreate: return sd_ps_create(u, v);
        case kArtText: return sd_two_chars(art.text, u, v);
        default: return sd_ps_symbol(static_cast<PsGlyph>(art.glyph), u, v);
    }
}

// Silhouettes measured on the game's cells (a 128 px cell): the discs, and the L / R / ZL / ZR tabs with one big rounded corner.
// The highlighted (green) cells are about 8 % larger; the HUD copy's discs and tabs are smaller (and its tabs flatter).
inline float sd_art_shape(int shape, float u, float v, int look) {
    if (look == kLookHud) {
        if (shape == 0) return std::hypot(u, v) - 0.281f;
        const float px = u + 0.008f, py = v - (shape <= 2 ? 0.014f : 0.006f);
        const float hx = 0.271f, hy = shape <= 2 ? 0.193f : 0.266f;
        float rtl = 0.013f, rtr = 0.013f;
        if (shape == 1) rtl = 0.152f;
        else if (shape == 2) rtr = 0.152f;
        else if (shape == 3) { rtl = 0.264f; rtr = 0.112f; }
        else { rtl = 0.112f; rtr = 0.264f; }
        const float r = px > 0.0f ? (py > 0.0f ? 0.013f : rtr) : (py > 0.0f ? 0.013f : rtl);
        const float qx = std::fabs(px) - (hx - r);
        const float qy = std::fabs(py) - (hy - r);
        return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
    }
    const float s = look == kLookHighlight ? 1.08f : 1.0f;
    if (shape == 0) return std::hypot(u, v) - 0.395f * s;
    const float px = u / s, py = v / s;
    float hx = 0.41f, hy = shape <= 2 ? 0.355f : 0.41f;
    float rtl = 0.02f, rtr = 0.02f;
    if (shape == 1) rtl = 0.23f;
    else if (shape == 2) rtr = 0.23f;
    else if (shape == 3) { rtl = 0.40f; rtr = 0.17f; }
    else { rtl = 0.17f; rtr = 0.40f; }
    const float r = px > 0.0f ? (py > 0.0f ? 0.02f : rtr) : (py > 0.0f ? 0.02f : rtl);
    const float qx = std::fabs(px) - (hx - r);
    const float qy = std::fabs(py) - (hy - r);
    return (std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r) * s;
}

// Render one 4x-supersampled cell matching the game's button atlas: white with a cut-out glyph, or (green) a dark brown body with a
// lime outline and a lime glyph.
inline std::vector<uint8_t> render_cell(uint32_t cell, const Art &art, int look, float ox = 0.0f) {
    std::vector<uint8_t> rgba(static_cast<size_t>(cell) * cell * 4, 0);
    const float inv = 1.0f / static_cast<float>(cell);
    const float aa = 1.15f * inv;

    for (uint32_t y = 0; y < cell; ++y) {
        for (uint32_t x = 0; x < cell; ++x) {
            float acc_r = 0.0f, acc_g = 0.0f, acc_b = 0.0f, acc_a = 0.0f;
            for (int sy = 0; sy < 2; ++sy) {
                for (int sx = 0; sx < 2; ++sx) {
                    const float u = (static_cast<float>(x) + (sx ? 0.75f : 0.25f)) * inv - 0.5f - ox;
                    const float v = (static_cast<float>(y) + (sy ? 0.75f : 0.25f)) * inv - 0.5f;
                    const float sd_shape = sd_art_shape(art.shape, u, v, look);
                    const float disc = 1.0f - smoothstep(-aa, aa, sd_shape);
                    const float gk = look == kLookHud ? 0.70f : 1.0f;   // the glyph shapes are drawn for a 128 px cell
                    const float sym = 1.0f - smoothstep(-aa, aa, sd_art_glyph(art, u / gk, v / gk) * gk);

                    float cr, cg, cb, ca;
                    if (look == kLookWhite) {
                        cr = cg = cb = 1.0f;
                        ca = disc * (1.0f - sym * 0.92f);
                    } else if (look == kLookHud) {
                        // light grey body, brown glyph, and a soft black shadow around the edge (measured on the game's cells)
                        const float shadow = (1.0f - disc) * 0.42f * std::exp(-std::max(sd_shape, 0.0f) / 0.042f);
                        ca = disc + shadow;
                        const float fr = 0.961f * (1.0f - sym) + 0.482f * sym;
                        const float fg = 0.961f * (1.0f - sym) + 0.427f * sym;
                        const float fb = 0.961f * (1.0f - sym) + 0.376f * sym;
                        cr = fr * disc / std::max(ca, 1e-4f);
                        cg = fg * disc / std::max(ca, 1e-4f);
                        cb = fb * disc / std::max(ca, 1e-4f);
                    } else {
                        // dark body (lighter at the top), 0.055 wide lime outline inside the edge, thin dark rim outside it
                        const float edge = 1.0f - smoothstep(-0.055f - aa, -0.055f + aa, sd_shape);
                        const float k = clamp01(v + 0.5f);
                        const float br = (0.447f * (1.0f - k) + 0.35f * k), bg = (0.396f * (1.0f - k) + 0.31f * k), bb = (0.36f * (1.0f - k) + 0.28f * k);
                        const float body_r = br, body_g = bg, body_b = bb;
                        const float lime_r = 0.745f, lime_g = 0.867f, lime_b = 0.31f;
                        const float inner = 1.0f - edge;   // 1 inside the outline ring
                        float fr = lime_r * (1.0f - inner) + body_r * inner;
                        float fg = lime_g * (1.0f - inner) + body_g * inner;
                        float fb = lime_b * (1.0f - inner) + body_b * inner;
                        fr = fr * (1.0f - sym) + lime_r * sym;
                        fg = fg * (1.0f - sym) + lime_g * sym;
                        fb = fb * (1.0f - sym) + lime_b * sym;
                        const float rim = (1.0f - smoothstep(0.012f - aa, 0.012f + aa, sd_shape)) * (1.0f - disc);
                        cr = fr * disc + 0.16f * rim;
                        cg = fg * disc + 0.16f * rim;
                        cb = fb * disc + 0.14f * rim;
                        ca = std::max(disc, rim * 0.8f);
                        if (ca > 1e-4f) { cr /= std::max(ca, 1e-4f); cg /= std::max(ca, 1e-4f); cb /= std::max(ca, 1e-4f); }
                    }
                    acc_r += cr * ca;
                    acc_g += cg * ca;
                    acc_b += cb * ca;
                    acc_a += ca;
                }
            }
            const float a = acc_a * 0.25f;
            uint8_t *dst = rgba.data() + (static_cast<size_t>(y) * cell + x) * 4;
            if (a > 1e-4f) {
                dst[0] = static_cast<uint8_t>(std::clamp(std::lround((acc_r / acc_a) * 255.0f), 0l, 255l));
                dst[1] = static_cast<uint8_t>(std::clamp(std::lround((acc_g / acc_a) * 255.0f), 0l, 255l));
                dst[2] = static_cast<uint8_t>(std::clamp(std::lround((acc_b / acc_a) * 255.0f), 0l, 255l));
                dst[3] = static_cast<uint8_t>(std::clamp(std::lround(a * 255.0f), 0l, 255l));
            }
        }
    }
    return rgba;
}
// A pad SDL could not type (Other) is still a Nintendo Switch pad when its name says so. Over Bluetooth Windows often
// reports the Pro Controller / Joy-Con without the USB ids SDL matches by, and SDL then types it Standard; the name is
// the fallback that keeps a Switch pad a Switch pad instead of falling back to the Xbox layout.
inline bool is_switch_pad_name(const char *name) {
    if (!name) return false;
    return std::strstr(name, "Joy-Con") != nullptr || std::strstr(name, "Pro Controller") != nullptr;
}

inline Style resolve_style(const nxrt::play::LivePadConfig &pcfg) {
    switch (pcfg.prompt_style) {
        case 0: return kStyleSwitch;
        case 1: return kStyleXbox;
        case 2: return kStylePlayStation;
        case 3: return kStyleSwitch;  // Keyboard: keep Switch face icons on atlas
        default: break;               // Auto (4)
    }
    // Auto: follow the connected pads, the first one that answers. gamepad_kind_of() matches the SDL instance id (always
    // > 0), never the list index: asking for index 0 is "no pad", so the old loop resolved every pad to Xbox and a
    // Switch pad kept the Xbox layout and icons. Read the list and use each pad's own kind and name.
    nxrt::input::GamepadInfo infos[8];
    const size_t n = nxrt::input::gamepad_list(infos, 8);
    for (size_t i = 0; i < n; ++i) {
        const nxrt::input::PadKind k = infos[i].kind;
        if (k == nxrt::input::PadKind::PlayStation) return kStylePlayStation;
        if (k == nxrt::input::PadKind::Switch) return kStyleSwitch;
        if (k == nxrt::input::PadKind::Xbox) return kStyleXbox;
        if (is_switch_pad_name(infos[i].name)) return kStyleSwitch;   // Other, but a Nintendo pad by name
        return kStyleXbox;                                            // the first pad decides, as before
    }
    return kStyleSwitch;
}

// True when a Xbox / PlayStation pad confirms with its bottom button ([prompts] confirm = south): the pad's labels then match the game's
// letters. The pad mapping in xc3_boot.cpp and the icons below read this one answer. A Switch pad keeps the console's diamond.
inline bool confirm_swap(const nxrt::play::LivePadConfig &pcfg) {
    if (pcfg.prompt_confirm != 0) return false;
    if (pcfg.prompt_style == 0) return false;
    if (pcfg.prompt_style == 1 || pcfg.prompt_style == 2 || pcfg.prompt_style == 3) return true;
    return resolve_style(pcfg) != kStyleSwitch;
}

inline const char *style_name(Style s) {
    switch (s) {
        case kStyleXbox: return "Xbox";
        case kStylePlayStation: return "PlayStation";
        default: return "Switch";
    }
}

// Self-contained BC7 Mode 6 encoder (1 subset, 7-bit RGBA endpoints + p-bit, 4-bit indices) so PlayStation
// prompt glyphs work identically even when NXRT_ASTC2BC7=OFF.
inline void encode_bc7_mode6_block(const uint8_t *rgba, uint32_t stride_px, uint8_t out[16]) {
    uint8_t px[16][4];
    int e0[4] = {255, 255, 255, 255};
    int e1[4] = {0, 0, 0, 0};
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const uint8_t *p = rgba + (static_cast<size_t>(y) * stride_px + x) * 4;
            const int i = static_cast<int>(y * 4 + x);
            for (int c = 0; c < 4; ++c) {
                px[i][c] = p[c];
                if (p[c] < e0[c]) e0[c] = p[c];
                if (p[c] > e1[c]) e1[c] = p[c];
            }
        }
    }
    int p0 = 0, p1 = 0;
    for (int c = 0; c < 4; ++c) {
        p0 += (e0[c] & 1);
        p1 += (e1[c] & 1);
    }
    p0 = (p0 >= 2) ? 1 : 0;
    p1 = (p1 >= 2) ? 1 : 0;
    int q0[4], q1[4];
    for (int c = 0; c < 4; ++c) {
        q0[c] = (e0[c] & 0xfe) | p0;
        q1[c] = (e1[c] & 0xfe) | p1;
    }
    static constexpr int kW4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    uint8_t idx[16];
    for (int i = 0; i < 16; ++i) {
        int best_k = 0, best_err = 0x7fffffff;
        for (int k = 0; k < 16; ++k) {
            const int w = kW4[k];
            int err = 0;
            for (int c = 0; c < 4; ++c) {
                const int v = ((64 - w) * q0[c] + w * q1[c] + 32) >> 6;
                const int d = static_cast<int>(px[i][c]) - v;
                err += d * d;
            }
            if (err < best_err) {
                best_err = err;
                best_k = k;
            }
        }
        idx[i] = static_cast<uint8_t>(best_k);
    }
    if (idx[0] >= 8) {
        for (int c = 0; c < 4; ++c) std::swap(q0[c], q1[c]);
        std::swap(p0, p1);
        for (int i = 0; i < 16; ++i) idx[i] = static_cast<uint8_t>(15 - idx[i]);
    }
    std::fill(out, out + 16, uint8_t{0});
    unsigned bitpos = 0;
    auto put = [&](unsigned val, unsigned n) {
        for (unsigned b = 0; b < n; ++b, ++bitpos) {
            if ((val >> b) & 1u) out[bitpos >> 3] |= static_cast<uint8_t>(1u << (bitpos & 7));
        }
    };
    put(0x40u, 7);  // mode 6
    for (int c = 0; c < 4; ++c) {
        put(static_cast<unsigned>(q0[c] >> 1), 7);
        put(static_cast<unsigned>(q1[c] >> 1), 7);
    }
    put(static_cast<unsigned>(p0), 1);
    put(static_cast<unsigned>(p1), 1);
    put(idx[0], 3);
    for (int i = 1; i < 16; ++i) put(idx[i], 4);
}

inline std::vector<uint8_t> encode_bc7_mip_chain(const std::vector<uint8_t> &rgba0, uint32_t cell) {
    std::vector<uint8_t> img = rgba0;
    std::vector<uint8_t> blocks;
    uint32_t dim = cell;
    while (dim >= 4 && (dim & 3u) == 0) {
        const uint32_t nb = dim / 4;
        const size_t base = blocks.size();
        blocks.resize(base + static_cast<size_t>(nb) * nb * 16);
        for (uint32_t by = 0; by < nb; ++by) {
            for (uint32_t bx = 0; bx < nb; ++bx) {
                encode_bc7_mode6_block(img.data() + (static_cast<size_t>(by * 4) * dim + bx * 4) * 4, dim,
                                       blocks.data() + base + (static_cast<size_t>(by) * nb + bx) * 16);
            }
        }
        if ((dim & 7u) != 0) break;
        const uint32_t hdim = dim / 2;
        std::vector<uint8_t> next(static_cast<size_t>(hdim) * hdim * 4, 0);
        for (uint32_t y = 0; y < hdim; ++y) {
            for (uint32_t x = 0; x < hdim; ++x) {
                float a = 0.0f, rgb[3] = {0.0f, 0.0f, 0.0f};
                for (uint32_t dy = 0; dy < 2; ++dy) {
                    for (uint32_t dx = 0; dx < 2; ++dx) {
                        const uint8_t *p = img.data() + (static_cast<size_t>(y * 2 + dy) * dim + x * 2 + dx) * 4;
                        const float pa = static_cast<float>(p[3]);
                        a += pa;
                        for (int c = 0; c < 3; ++c) rgb[c] += static_cast<float>(p[c]) * pa;
                    }
                }
                uint8_t *dst = next.data() + (static_cast<size_t>(y) * hdim + x) * 4;
                for (int c = 0; c < 3; ++c) dst[c] = static_cast<uint8_t>(a > 0.0f ? std::min(255.0f, rgb[c] / a + 0.5f) : 0.0f);
                dst[3] = static_cast<uint8_t>(a * 0.25f + 0.5f);
            }
        }
        img = std::move(next);
        dim = hdim;
    }
    return blocks;
}

inline bool write_slot(const AtlasSpec &spec, TrackedAtlas &tr, int slot, const uint8_t *blocks, size_t size) {
    return nxrt::gfx::texture_write_bc7_mip_blocks(tr.tex_id, static_cast<uint32_t>(kSlotRowCol[slot][1]) * spec.cell,
                                                   static_cast<uint32_t>(kSlotRowCol[slot][0]) * spec.cell, spec.cell, spec.cell,
                                                   blocks, size);
}

inline bool write_art(const AtlasSpec &spec, TrackedAtlas &tr, int slot, const Art &art) {
    const int look = spec.look == kLookHighlight ? (kSlotGreen[slot] ? kLookHighlight : kLookWhite) : spec.look;
    const std::vector<uint8_t> blocks = encode_bc7_mip_chain(render_cell(spec.cell, art, look), spec.cell);
    return write_slot(spec, tr, slot, blocks.data(), blocks.size());
}

inline bool write_original(const AtlasSpec &spec, TrackedAtlas &tr, int slot, int from) {
    return write_slot(spec, tr, slot, tr.orig_blocks[from].data(), tr.orig_blocks[from].size());
}

// A texture that holds one button: the same choices as the atlas cell of that slot, drawn over the whole texture.
inline bool apply_single(const AtlasSpec &spec, TrackedAtlas &tr, Style style, bool label_abxy) {
    if (!tr.saved) {
        if (!nxrt::gfx::texture_read_bc7_mip_blocks(tr.tex_id, 0, 0, spec.cell, spec.cell, &tr.orig_blocks[0])) return false;
        tr.saved = true;
    }
    const int slot = spec.single;
    Art art;
    bool original = style == kStyleSwitch || (style == kStyleXbox && label_abxy && slot < 4);
    if (slot < 4) {
        static const char *const kXboxSwapped[4] = {"Y", "X", "B", "A"};
        constexpr PsGlyph kPos[4] = {kPsTriangle, kPsSquare, kPsCircle, kPsCross};
        constexpr PsGlyph kLab[4] = {kPsSquare, kPsTriangle, kPsCross, kPsCircle};
        if (style == kStyleXbox) art = Art{0, kArtText, kXboxSwapped[slot]};
        else art = Art{0, static_cast<int>((label_abxy ? kLab : kPos)[slot]), nullptr};
    } else {
        const bool xbox = style == kStyleXbox;
        static const char *const kXbox[4] = {"LB", "RB", "LT", "RT"};
        static const char *const kPs[4] = {"L1", "R1", "L2", "R2"};
        art = Art{slot - 5, kArtText, (xbox ? kXbox : kPs)[slot - 6]};
    }
    bool ok;
    if (original) {
        ok = nxrt::gfx::texture_write_bc7_mip_blocks(tr.tex_id, 0, 0, spec.cell, spec.cell, tr.orig_blocks[0].data(), tr.orig_blocks[0].size());
    } else {
        const std::vector<uint8_t> blocks = encode_bc7_mip_chain(render_cell(spec.cell, art, spec.look, spec.ox), spec.cell);
        ok = nxrt::gfx::texture_write_bc7_mip_blocks(tr.tex_id, 0, 0, spec.cell, spec.cell, blocks.data(), blocks.size());
    }
    if (ok) {
        tr.applied_style = static_cast<int>(style);
        tr.applied_label_abxy = label_abxy;
        NXLOG_I(kTag, "patched %s (tex %u) -> %s", spec.name, tr.tex_id, style_name(style));
    }
    return ok;
}

inline bool apply_atlas(const AtlasSpec &spec, TrackedAtlas &tr, Style style, bool label_abxy) {
    if (spec.single >= 0) return apply_single(spec, tr, style, label_abxy);
    if (!tr.saved) {
        for (int k = 0; k < kSlotCount; ++k) {
            const uint32_t cx = static_cast<uint32_t>(kSlotRowCol[k][1]) * spec.cell;
            const uint32_t cy = static_cast<uint32_t>(kSlotRowCol[k][0]) * spec.cell;
            if (!nxrt::gfx::texture_read_bc7_mip_blocks(tr.tex_id, cx, cy, spec.cell, spec.cell, &tr.orig_blocks[k])) {
                return false;
            }
        }
        tr.saved = true;
    }

    bool ok = true;
    if (style == kStyleSwitch || (style == kStyleXbox && label_abxy)) {
        // Restore native Switch letters (X, Y, A, B): also matches Xbox when label_abxy=true.
        for (int k = 0; k < 4 && ok; ++k) ok = write_original(spec, tr, k, k);
    } else if (style == kStyleXbox) {
        // Positional Xbox swap: col4(North X)->Y(1), col5(West Y)->X(0), col6(East A)->B(3), col7(South B)->A(2). The highlight copy has
        // one lime cell among the white ones, so there the letters are drawn instead of copied.
        constexpr int kSwap[4] = {1, 0, 3, 2};
        static const char *const kLetter[4] = {"Y", "X", "B", "A"};
        for (int k = 0; k < 4 && ok; ++k) {
            ok = spec.look == kLookHighlight ? write_art(spec, tr, k, Art{0, kArtText, kLetter[k]}) : write_original(spec, tr, k, kSwap[k]);
        }
    } else {
        // PlayStation glyphs: positional [Triangle, Square, Circle, Cross], or label-matched [Square, Triangle, Cross, Circle].
        constexpr PsGlyph kPos[4] = {kPsTriangle, kPsSquare, kPsCircle, kPsCross};
        constexpr PsGlyph kLab[4] = {kPsSquare, kPsTriangle, kPsCross, kPsCircle};
        const PsGlyph *map = label_abxy ? kLab : kPos;
        for (int k = 0; k < 4 && ok; ++k) ok = write_art(spec, tr, k, Art{0, static_cast<int>(map[k]), nullptr});
    }

    // Minus, plus and the shoulder / trigger cells: the console's own for Switch, the pad's names otherwise (Xbox Menu / View and
    // LB RB LT RT, PlayStation Options / Create and L1 R1 L2 R2).
    if (style == kStyleSwitch) {
        for (int k = 4; k < kSlotCount && ok; ++k) ok = write_original(spec, tr, k, k);
    } else {
        const bool xbox = style == kStyleXbox;
        const Art arts[kSlotCount - 4] = {
            {0, xbox ? kArtView : kArtCreate, nullptr},
            {0, kArtMenu, nullptr},
            {1, kArtText, xbox ? "LB" : "L1"},
            {2, kArtText, xbox ? "RB" : "R1"},
            {3, kArtText, xbox ? "LT" : "L2"},
            {4, kArtText, xbox ? "RT" : "R2"},
        };
        for (int k = 4; k < kSlotCount && ok; ++k) ok = write_art(spec, tr, k, arts[k - 4]);
    }

    if (ok) {
        tr.applied_style = static_cast<int>(style);
        tr.applied_label_abxy = label_abxy;
        NXLOG_I(kTag, "patched %s (tex %u) -> %s%s", spec.name, tr.tex_id, style_name(style),
                label_abxy ? " (label_abxy)" : "");
    }
    return ok;
}

}  // namespace detail

inline void start_watcher() {
    static std::atomic<bool> started{false};
    if (started.exchange(true, std::memory_order_relaxed)) return;
    std::thread([] {
        std::array<std::vector<detail::TrackedAtlas>, detail::kAtlasCount> tracked;
        std::array<std::vector<uint32_t>, detail::kAtlasCount> seen_ids;
        int last_logged_style = -1;
        uint32_t tick = 0;
        for (; !detail::g_stop.load(std::memory_order_relaxed);) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            if (detail::g_stop.load(std::memory_order_relaxed)) break;
            ++tick;
            const nxrt::play::LivePadConfig pcfg = nxrt::play::live_pad_config();
            const detail::Style style = detail::resolve_style(pcfg);
            const bool label_abxy = detail::confirm_swap(pcfg);
            if (static_cast<int>(style) != last_logged_style) {
                last_logged_style = static_cast<int>(style);
                NXLOG_I(detail::kTag, "active prompt style -> %s (req=%d, label_abxy=%d)",
                        detail::style_name(style), pcfg.prompt_style, label_abxy ? 1 : 0);
            }
            // Look for atlases not seen before once a second: the game frees its UI textures when a screen goes away and loads them again under a
            // new id, and the copy it draws from is then the unpatched one.
            const bool do_scan = (tick % 4u == 0u);
            for (size_t i = 0; i < detail::kAtlasCount; ++i) {
                const auto &spec = detail::kAtlases[i];
                if (do_scan) {
                    const std::vector<uint32_t> found = nxrt::gfx::texture_find_by_hash(
                        detail::kNvnFormatBptcUnorm, spec.width, spec.height, spec.prefix_hash, 4096, &seen_ids[i]);
                    for (uint32_t id : found) {
                        seen_ids[i].push_back(id);
                        detail::TrackedAtlas tr;
                        tr.tex_id = id;
                        tracked[i].push_back(std::move(tr));
                        NXLOG_I(detail::kTag, "tracked %s as live texture %u (%ux%u)", spec.name, id, spec.width, spec.height);
                    }
                }
                for (auto &tr : tracked[i]) {
                    if (tr.applied_style == static_cast<int>(style) && tr.applied_label_abxy == label_abxy) continue;
                    // Avoid writing untouched Switch blocks on initial discovery when Switch is selected.
                    if (tr.applied_style == -1 && style == detail::kStyleSwitch) {
                        tr.applied_style = static_cast<int>(style);
                        tr.applied_label_abxy = label_abxy;
                        continue;
                    }
                    if (detail::apply_atlas(spec, tr, style, label_abxy)) tr.fails = 0;
                    else ++tr.fails;
                }
                const size_t before = tracked[i].size();
                tracked[i].erase(std::remove_if(tracked[i].begin(), tracked[i].end(), [](const detail::TrackedAtlas &a) { return a.fails >= 3; }),
                                 tracked[i].end());
                if (tracked[i].size() != before) NXLOG_I(detail::kTag, "dropped %zu freed copy(ies) of %s", before - tracked[i].size(), spec.name);
            }
        }
    }).detach();
}

}  // namespace xc1de::prompts
