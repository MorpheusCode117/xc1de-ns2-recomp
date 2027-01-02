// SPDX-License-Identifier: GPL-3.0-or-later
// ---- the film picture's slot, XC1 DE NS2 2.0.0 ---------------------------------------------------------------------
// A pre-rendered film (AV1 through nn::codec) is drawn by a layout node (vtable main+0xbbc998, draw virtual main+0x7ac890 ->
// main+0x7ac570). Its picture lives in a ring of 4K NV12 storage buffers, one descriptor per UI ring slot at node+0x910 + i*0x28
// (+0x08 size s32, +0x10 address; read by main+0x76e2e0). The draw binds the slot of the UI *write* index main+0xc10360 (GOT
// main+0xbe4ab0), which advances on the game's 30 Hz tick: 0/1 at 30 fps, 0/1/2 otherwise.
// The game copies each new picture into that same slot near the end of its tick, then the tick advances the index. So with one
// present per tick (30 fps) every frame shows the picture just copied, but at 60 fps one present of two, and at 120 fps three of
// four, show what the slot held three ticks earlier: the film alternates between the current picture and a much older one
// (measured by reading back the bound buffer at each present: GPU pictures B365 B365 B365 B368 C366 C366 C366 C368 A367 ..., 810 steps back in 3404
// presents). The game itself reads its other per-slot descriptor (node+0x988) at the *read* index main+0xbf7c18 when not at 30 fps
// (main+0x7ac6a0..0x7ac6bc), but not the picture.
// The copy: the film's player thread decodes into one of two picture buffers (player+0x348/+0x350, index player+0x340, ready flag
// player+0x358 + index; main+0x640220..0x64024c), and the node's picture source copies the newest of them row by row into a slot of
// the ring: virtual main+0x6367e0 (its pointer at main+0xbb8300) (this, x1 = destination slot, w2 = pitch, w3 = rows, w4 = mode,
// w5 bit 0 = do it), reading the player through main+0x63c580 / 0x63c5a0 (found with a memcpy probe and the disassembly). It runs
// on another thread than the draw, at the end of the slot's tick, and its writes are complete when it returns.
// Fix: that function is wrapped and every call is recorded per slot address: the film it copies (player and picture buffers), its
// start, and on return a sequence number if it copied a picture (the function's own readiness test, read just before the call; a call
// with no picture ready only clears the slot and leaves none). While the draw runs, the picture's storage binds of every slot are
// recorded from the slot that holds the node's newest completed copy: of the film that last started a copy into the node's slots,
// completed since the node (with these slot addresses) first drew, with no copy running into it. Each picture is then shown from the
// first present after its copy, for one tick, in order, with no more delay than the console's 30 fps (one present per tick); at the
// end of a film, when the game stops copying, the last copied picture stays whichever slot the write index points at. All three
// slots are remapped, not only the w read here, because the draw reloads the index itself (main+0x7ac59c) and the tick may have
// advanced it in between; how far the index moved between two draws (a hitch) does not matter. A new film (another player, other
// picture buffers, another node or other slot addresses) does not use the previous film's copies, and a copy of the previous film
// that completes after the new film's first copy started is not taken: until the new film's first copy completes, the draw binds w as
// the game does. Slots and nodes are tracked per address, so two films drawn at once (not seen in this game) keep apart. At 30 fps
// (two slots) nothing changes.
#include "features/film_slot.h"
#include "features/film_slot_pick.h"

#include <cstring>
#include <mutex>

#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/nvn_backend.h"

namespace xc1de_film_slot {
namespace {

constexpr const char *kTag = "xc1de";

constexpr uint64_t kDrawVirtual = 0x7ac890;   // vtable main+0xbbc998: bl 0x7ac570 (the draw), then the node's flags
constexpr uint64_t kCopyVirtual = 0x6367e0;   // pointer at main+0xbb8300: copy the player's newest picture into a slot
constexpr uint64_t kWriteSlot = 0xc10360;     // UI write index (s32)
constexpr uint64_t kNominalFps = 0xbf8660;    // the game's nominal rate (s32): 30 -> two-slot ring
constexpr uint64_t kDescs = 0x910, kDescStride = 0x28, kDescSize = 0x08, kDescAddr = 0x10;
constexpr uint64_t kNv12Bytes = 3840ull * 2160 * 3 / 2;   // what the film's slots hold (the only size this applies to)

struct Word {
    uint64_t off;
    uint32_t word;
};
// The code this module relies on, as found in XC1 DE NS2 2.0.0's main.
constexpr Word kWords[] = {
    {0x7ac58c, 0x900021d7},   // adrp x23, 0xbe4000
    {0x7ac598, 0xf9455af7},   // ldr x23, [x23, #0xab0]     (&main+0xc10360, the write index)
    {0x7ac59c, 0xb98002e8},   // ldrsw x8, [x23]
    {0x7ac624, 0x52800508},   // mov w8, #0x28
    {0x7ac62c, 0x9ba85315},   // umaddl x21, w24, w8, x20   (node + w * 0x28)
    {0x7ac630, 0x912442a0},   // add x0, x21, #0x910        (the picture's descriptor)
    {0x7ac634, 0x97ff072b},   // bl 0x76e2e0                (bind it: storage binding 0, then 1 through 0x76e3c0)
    {0x7ac8a4, 0x97ffff33},   // bl 0x7ac570                (from the draw virtual)
    {0x76e350, 0xf9400814},   // ldr x20, [x0, #0x10]       (descriptor: address)
    {0x76e360, 0xb9800815},   // ldrsw x21, [x0, #8]        (descriptor: size)
    {0x6367e0, 0xd503237f},   // pacibsp                    (the copy)
    {0x636804, 0x36002b65},   // tbz w5, #0, 0x636d70       (w5 bit 0 clear: nothing written)
    {0x636820, 0x94001758},   // bl 0x63c580                (the player's newest picture)
    {0x636838, 0x9400175a},   // bl 0x63c5a0                (is it ready)
    {0x63683c, 0x360018e0},   // tbz w0, #0, 0x636b58       (not ready: the slot is only cleared)
    {0x636840, 0x71000b1f},   // cmp w24, #2                (mode 2: nothing written)
    {0x63c580, 0xf9409c08},   // ldr x8, [x0, #0x138]       (the player)
    {0x63c588, 0x398d0109},   // ldrb w9, [x8, #0x340]      (the newest picture's index)
    {0x63c590, 0xf941a500},   // ldr x0, [x8, #0x348]       (its picture buffers, + 8 * index)
    {0x63c5b0, 0x394d6108},   // ldrb w8, [x8, #0x358]      (ready flag, + index; bit 0)
};

uint64_t g_main = 0;
nxrt::GuestFn g_orig_draw = nullptr, g_orig_copy = nullptr;

template <class T> T rd(uint64_t a) {
    T v{};
    std::memcpy(&v, reinterpret_cast<const void *>(a), sizeof(T));
    return v;
}

// The copies, per slot address (a slot belongs to one node's ring, so two films drawn by two nodes keep apart): the film of the
// last copy started into it (player and picture buffers), that start's sequence number, the sequence number of its last completed
// copy of a picture of that film (0: none yet, or the last call only cleared it), and whether a copy is running.
struct Slot {
    uint64_t addr = 0, film = 0, start = 0, done = 0;
    int busy = 0;
};
// The film nodes seen drawing: a node seen for the first time, or with other slot addresses, takes only copies completed after that.
struct Node {
    uint64_t node = 0, a[3] = {}, since = 0, used = 0;
};
std::mutex g_mu;
Slot g_slots[12];
Node g_nodes[4];
uint64_t g_seq = 0, g_draws = 0;

Slot *slot_of(uint64_t addr, bool make) {   // g_mu held
    Slot *old = nullptr;
    for (Slot &s : g_slots) {
        if (s.addr == addr) return &s;
        if (!s.busy && (!old || s.start < old->start)) old = &s;   // a free (start 0) or the least recently copied entry
    }
    return make && old ? &(*old = Slot{addr}) : nullptr;
}

void wrap_copy(::Ctx *c) {
    const uint64_t self = c->x[0], dst = c->x[1];
    const uint32_t mode = static_cast<uint32_t>(c->x[4]);
    if (!(c->x[5] & 1) || mode == 2 || !dst) {   // the function returns without writing
        g_orig_copy(c);
        return;
    }
    // The film: the player object and its two picture buffers. Whether a picture is ready, as the function itself tests it
    // (main+0x63c580 / 0x63c5a0: buffer player+0x348 + 8 * index, flag bit 0 of player+0x358 + index, index the byte player+0x340):
    // if not, it only clears the slot. Read just before the call; the player thread may change it in between, and a picture that
    // becomes ready there is taken for a clear, which only holds the previous picture one tick longer.
    uint64_t film = 0;
    bool ready = false;
    const uint64_t src = nxrt::mem::is_mapped(self + 8, 8) ? rd<uint64_t>(self + 8) : 0;
    const uint64_t player = src && nxrt::mem::is_mapped(src + 0x138, 8) ? rd<uint64_t>(src + 0x138) : 0;
    if (player && nxrt::mem::is_mapped(player + 0x340, 0x20)) {
        film = player ^ (rd<uint64_t>(player + 0x348) * 0x9e3779b97f4a7c15ull) ^ (rd<uint64_t>(player + 0x350) * 0xc2b2ae3d27d4eb4full);
        const uint8_t i = rd<uint8_t>(player + 0x340) & 1;
        ready = rd<uint64_t>(player + 0x348 + 8 * i) && (rd<uint8_t>(player + 0x358 + i) & 1);
    }
    uint64_t start = 0;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (Slot *s = slot_of(dst, true)) {
            if (s->film != film) s->done = 0;
            s->film = film;
            s->start = start = ++g_seq;
            ++s->busy;
        }
    }
    g_orig_copy(c);
    {
        std::lock_guard<std::mutex> lock(g_mu);
        Slot *s = start ? slot_of(dst, false) : nullptr;
        if (s && s->busy) --s->busy;
        // Only the last copy started into the slot, of the film it was started for, counts (a copy of the previous film still running
        // when the next film starts is not taken). A call that only cleared the slot leaves no picture there.
        if (s && s->start == start && s->film == film) {
            s->done = ready ? ++g_seq : 0;
        }
    }
}

void wrap_draw(::Ctx *c) {
    const uint64_t node = c->x[0];
    const int32_t w = rd<int32_t>(g_main + kWriteSlot);
    thread_local nxrt::nvn::StorageBindRemap remap;
    bool on = false;
    if (w >= 0 && w <= 2 && rd<int32_t>(g_main + kNominalFps) != 30 && node && nxrt::mem::is_mapped(node + kDescs, 3 * kDescStride)) {
        uint64_t a[3];
        bool ok[3];
        for (int k = 0; k < 3; ++k) {
            const uint64_t d = node + kDescs + static_cast<uint64_t>(k) * kDescStride;
            a[k] = rd<uint64_t>(d + kDescAddr);
            ok[k] = a[k] && static_cast<uint64_t>(rd<int32_t>(d + kDescSize)) == kNv12Bytes;
        }
        // pick_slot (film_slot_pick.h): the newest completed copy of this node's film since the node first drew, in a slot no copy is
        // running into.
        int t = -1;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            Node *n = nullptr, *lru = &g_nodes[0];
            for (Node &e : g_nodes) {
                if (e.node == node) n = &e;
                if (e.used < lru->used) lru = &e;
            }
            if (!n || std::memcmp(n->a, a, sizeof a) != 0) {   // a new node, or its slots changed: a new film
                n = n ? n : lru;
                *n = Node{node, {a[0], a[1], a[2]}, g_seq, 0};
            }
            n->used = ++g_draws;
            SlotState s[3];
            for (int k = 0; k < 3; ++k)
                if (const Slot *e = ok[k] ? slot_of(a[k], false) : nullptr) s[k] = {true, e->film, e->start, e->done, e->busy};
            t = pick_slot(s, n->since);
        }
        if (t >= 0 && !nxrt::mem::is_mapped(a[t], kNv12Bytes)) t = -1;
        remap.count = 0;
        for (int k = 0; k < 3 && t >= 0; ++k)
            if (k != t && ok[k] && a[k] != a[t]) remap.ranges[remap.count++] = {a[k], kNv12Bytes, a[t]};
        if (remap.count) {
            nxrt::nvn::set_storage_bind_remap(&remap);
            on = true;
            static bool told = false;
            if (!told) {
                told = true;
                NXLOG_I(kTag, "film slot: the film draws the newest slot the game completed a copy into (first: 0x%llx instead of 0x%llx)",
                        static_cast<unsigned long long>(a[t]), static_cast<unsigned long long>(a[w]));
            }
        }
    }
    g_orig_draw(c);
    if (on) nxrt::nvn::set_storage_bind_remap(nullptr);
}

}  // namespace

void install(uint64_t main_base) {
    if (!nxrt::config_get_bool("xc1de", "film_slot_fix", true)) {
        NXLOG_I(kTag, "film slot: [xc1de] film_slot_fix = 0: the film draws the slot the game is writing (flickers above 30 fps)");
        return;
    }
    for (const Word &w : kWords) {
        uint32_t v = 0;
        if (!nxrt::mem::is_mapped(main_base + w.off, 4) ||
            (std::memcpy(&v, reinterpret_cast<const void *>(main_base + w.off), 4), v != w.word)) {
            NXLOG_W(kTag, "film slot: main+0x%llx is not the expected code (another build?): not armed", static_cast<unsigned long long>(w.off));
            return;
        }
    }
    g_orig_draw = nxrt::fn_lookup(main_base + kDrawVirtual);
    g_orig_copy = nxrt::fn_lookup(main_base + kCopyVirtual);
    if (!g_orig_draw || !g_orig_copy) {
        NXLOG_W(kTag, "film slot: main+0x%llx / 0x%llx are not lifted functions of this build: not armed",
                static_cast<unsigned long long>(kDrawVirtual), static_cast<unsigned long long>(kCopyVirtual));
        return;
    }
    g_main = main_base;
    nxrt::fn_register(main_base + kCopyVirtual, wrap_copy);
    nxrt::fn_register(main_base + kDrawVirtual, wrap_draw);
    NXLOG_I(kTag, "film slot: armed (the film's picture is drawn from the newest slot the game completed a copy into, above 30 fps)");
}

}  // namespace xc1de_film_slot
