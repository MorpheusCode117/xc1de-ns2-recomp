// SPDX-License-Identifier: GPL-3.0-or-later
// Party voice subtitles: the entry points xc1de_boot.cpp calls. docs/VOICE-SUBTITLES.md describes the feature.
#pragma once
#include <cstdint>

#include "nxrt/overlay.h"

namespace xc1de::voice {

// Starts the worker that follows the [xc1de] voice_* settings, the subtitle pack and the party.
void init(uint64_t main_base);

// F5, Shift+F5 and Ctrl+F5. The first two are saved to nxrt.ini, so the F1 menu and the launcher show the same state.
void toggle();
void cycle_density();
void toggle_log();
bool enabled();

// [xc1de] voice_debug: F6 / F7 / F8 show a line of the loaded pack (0 = after battle, 1 = callout, 3 = shout).
bool debug_enabled();
void trigger_sample(int priority);

// Once per presented frame, from the HUD callback.
void draw(const nxrt::gfx::HudCanvas& c);

}  // namespace xc1de::voice