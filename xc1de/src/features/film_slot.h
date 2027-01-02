// SPDX-License-Identifier: GPL-3.0-or-later
// The pre-rendered film's picture slot (features/film_slot.cpp).
#pragma once

#include <cstdint>

namespace xc1de_film_slot {

// [xc1de] film_slot_fix (default on): the film draws the newest complete picture of the game's three-slot ring instead of the
// slot the game is about to overwrite. Checks main's code first; another build of main is left alone.
void install(uint64_t main_base);

}  // namespace xc1de_film_slot
