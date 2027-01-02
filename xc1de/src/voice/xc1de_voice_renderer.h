// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the voice cards. The look (bevelled plate, thin frame, round portrait) is the one of the XC2 overlay
// (xc2/src/voice/xc2_voice_renderer.cpp of xc2-ns2-recomp, GPL-3.0-or-later); the places are chosen for the XC1 DE battle HUD.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "nxrt/overlay.h"
#include "xc1de_voice_director.h"

namespace xc1de::voice {

struct Style {
    float text_scale = 1.f;       // [xc1de] voice_scale
    int max_lines = 5;            // [xc1de] voice_max_lines
    uint64_t faces = 0;           // HUD texture of the portrait sheet, 0 = initials only
    uint32_t face_rows = 0;
    bool late_portrait = false;   // see face_row()
};

// Splits `text` into lines no wider than `width` as told by `measure`. Latin and Korean at spaces, Chinese and Japanese between
// signs (closing punctuation never starts a line), right-to-left packs from the right end. The last line is cut with "...".
std::vector<std::string> wrap_text(const std::string& text, float width, int max_lines,
                                   const std::function<float(const std::string&)>& measure);

void render(const nxrt::gfx::HudCanvas& c, const Director& d, const Style& style);
void render_log(const nxrt::gfx::HudCanvas& c, const std::deque<LogEntry>& log);
void render_toast(const nxrt::gfx::HudCanvas& c, const std::string& text, float alpha);

}  // namespace xc1de::voice
