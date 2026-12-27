// SPDX-License-Identifier: GPL-3.0-or-later
// Locks XC1 DE NS2's internal dynamic resolution controller (main+0x65c520) at rung 0 (top rung) when resolution lock is on.
#pragma once

#include <cstdint>

namespace xc1de_dynres_lock {

// lock_render_size: resolved boot-time render-size lock decision (xc1de_lock_render_size()).
// Can be overridden off with [xc1de] dynres_lock = 0 (controls this game-side hook only).
void install(uint64_t main_base, bool lock_render_size);

}  // namespace xc1de_dynres_lock
