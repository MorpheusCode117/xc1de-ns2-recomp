// Checks xc1de/src/features/film_slot_pick.h (run by tools/tests/test_film_slot_pick.py). Prints "ok" and exits 0 when every case holds.
#include <cstdio>

#include "features/film_slot_pick.h"

using xc1de_film_slot::SlotState;
using xc1de_film_slot::pick_slot;

static int g_fail = 0;
#define CHECK(expr, want)                                                                                    \
    do {                                                                                                     \
        const int got = (expr);                                                                              \
        if (got != (want)) {                                                                                 \
            std::printf("FAIL %s:%d: %s = %d, want %d\n", __FILE__, __LINE__, #expr, got, static_cast<int>(want)); \
            ++g_fail;                                                                                        \
        }                                                                                                    \
    } while (0)

// {known, film, start, done, busy}
int main() {
    {   // nothing seen yet: the draw binds what the game asked for
        const SlotState s[3] = {};
        CHECK(pick_slot(s, 0), -1);
    }
    {   // one completed copy
        const SlotState s[3] = {{}, {true, 7, 5, 5, 0}, {}};
        CHECK(pick_slot(s, 0), 1);
        CHECK(pick_slot(s, 4), 1);
        CHECK(pick_slot(s, 5), -1);   // not newer than what the node saw when it first drew
    }
    {   // the newest completed copy wins, whichever slot it is in
        const SlotState s[3] = {{true, 7, 3, 3, 0}, {true, 7, 5, 5, 0}, {true, 7, 4, 4, 0}};
        CHECK(pick_slot(s, 0), 1);
        const SlotState t[3] = {{true, 7, 9, 9, 0}, {true, 7, 5, 5, 0}, {true, 7, 4, 4, 0}};
        CHECK(pick_slot(t, 0), 0);
    }
    {   // a slot a copy is running into is never taken; the next newest is
        const SlotState s[3] = {{true, 7, 6, 3, 0}, {true, 7, 8, 5, 1}, {true, 7, 4, 4, 0}};
        CHECK(pick_slot(s, 0), 2);
        const SlotState t[3] = {{true, 7, 6, 3, 1}, {true, 7, 8, 5, 1}, {true, 7, 4, 4, 1}};
        CHECK(pick_slot(t, 0), -1);
    }
    {   // a call that only cleared the slot (done 0) leaves no picture there
        const SlotState s[3] = {{true, 7, 6, 0, 0}, {true, 7, 5, 5, 0}, {}};
        CHECK(pick_slot(s, 0), 1);
        const SlotState t[3] = {{true, 7, 6, 0, 0}, {true, 7, 5, 0, 0}, {}};
        CHECK(pick_slot(t, 0), -1);
    }
    {   // a new film (the last copy started into any slot decides the film): the previous film's pictures are not shown
        const SlotState s[3] = {{true, 7, 3, 3, 0}, {true, 8, 10, 0, 1}, {true, 7, 4, 4, 0}};
        CHECK(pick_slot(s, 0), -1);   // film 8 has no completed copy yet: the draw keeps the game's slot
        const SlotState t[3] = {{true, 7, 3, 3, 0}, {true, 8, 10, 11, 0}, {true, 7, 4, 4, 0}};
        CHECK(pick_slot(t, 0), 1);
    }
    {   // an unusable slot (not a film slot) is ignored, even with a newer start
        const SlotState s[3] = {{false, 9, 99, 99, 0}, {true, 7, 5, 5, 0}, {}};
        CHECK(pick_slot(s, 0), 1);
    }
    if (!g_fail) std::printf("ok\n");
    return g_fail ? 1 : 0;
}
