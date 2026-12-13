// SPDX-License-Identifier: GPL-3.0-or-later
// Which slot of the film's picture ring the draw binds (features/film_slot.cpp), as a function of the copy bookkeeping
// alone, so it can be tested without the game (tools/tests/test_film_slot_pick.py).
#pragma once

#include <cstdint>

namespace xc1de_film_slot {

// What is known about one slot of the ring: the film of the last copy started into it, that start's sequence number, the sequence
// number of its last completed copy of a picture of that film (0: none, or the last call only cleared it), and whether a copy is
// running into it. `known` is false for a slot that is not usable (not a film picture slot, or no copy ever seen into it).
struct SlotState {
    bool known = false;
    uint64_t film = 0, start = 0, done = 0;
    int busy = 0;
};

// The node's film is the one that last started a copy into its slots; the target is its newest completed copy since the node (with
// these slots) first drew (`since`), in a slot no copy is running into. That may be the slot the game writes next: after its copy
// completed and before the tick moves the index on, and at the end of a film when the index comes round to the slot of the last
// picture. Returns the slot index 0..2, or -1 when no slot qualifies (the draw then binds what the game asked for).
inline int pick_slot(const SlotState (&s)[3], uint64_t since) {
    uint64_t film = 0, last = 0, best = 0;
    int t = -1;
    for (int k = 0; k < 3; ++k)
        if (s[k].known && s[k].start > last) last = s[k].start, film = s[k].film;
    for (int k = 0; k < 3; ++k)
        if (s[k].known && s[k].film == film && !s[k].busy && s[k].done > since && s[k].done > best) best = s[k].done, t = k;
    return t;
}

}  // namespace xc1de_film_slot
