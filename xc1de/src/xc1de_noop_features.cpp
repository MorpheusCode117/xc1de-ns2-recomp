// SPDX-License-Identifier: GPL-3.0-or-later
// No-op implementation of the party voice subtitles. It keeps the API of the original module (archived in
// xc1de/reference-xc1de-only/, not built) so xc1de_boot.cpp compiles until XC1 DE has its own.
#include <cstdint>

#include "voice/xc1de_voice_overlay.h"

namespace xc1de::voice {
void init(uint64_t) {}
void shutdown() {}
void toggle() {}
void toggle_log() {}
void cycle_density() {}
bool enabled() { return false; }
bool debug_enabled() { return false; }
void trigger_mock(int) {}
void toggle_mock_combat_mode() {}
void draw(const nxrt::gfx::HudCanvas&) {}
}  // namespace xc1de::voice
