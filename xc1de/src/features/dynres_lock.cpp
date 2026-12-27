// SPDX-License-Identifier: GPL-3.0-or-later
// Locks XC1 DE NS2's internal dynamic resolution controller (main+0x65c520) at rung 0 (top rung for the current mode)
// whenever the resolved resolution-lock setting requests a fixed render size.
//
// Without this hook, XC1 DE NS2's own Switch 2 load scaler steps [dynres+0x38] from 0 down to 4 (960x540 -> 1280x720 at
// 1440p Quality, and bounces between 1280x720, 1701x960, and 1707x960 during gameplay), resetting FSR's temporal history
// and dropping resolution below the selected preset.
//
// Both the updater (main+0x65c520..0x65c6d0) and the scale calculator it tail-calls (main+0x65c2d0..0x65c510) are FNV-1a 64
// verified before arming, so another build of main is not touched. Only the controller's own rung (+56), hysteresis (+60),
// and built-in lock flag (+68) are written; intentional game overrides such as [G+0x3944] are left untouched.
// Needs `entryhook 710065c520` in xc1de/sites/sites-main.txt.
#include "features/dynres_lock.h"

#include <atomic>
#include <cstdint>
#include <cstring>

#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace xc1de_dynres_lock {
namespace {

constexpr const char* kTag = "xc1de.dynres";
constexpr uint64_t kUpdateFn = 0x65c520;
constexpr uint64_t kUpdateEnd = 0x65c6d0;
constexpr uint64_t kUpdateHash = 0x306be01604539894ull;   // FNV-1a 64 of main+0x65c520..0x65c6d0
constexpr uint64_t kApplyFn = 0x65c2d0;
constexpr uint64_t kApplyEnd = 0x65c510;
constexpr uint64_t kApplyHash = 0x391b3a68eaaf2cbdull;    // FNV-1a 64 of main+0x65c2d0..0x65c510

uint32_t g_hook_id = 0;
std::atomic<bool> g_first_call{false};

uint64_t fnv1a_64(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

bool verify_fn(uint64_t base, uint64_t off, uint64_t end, uint64_t expected, const char* name) {
    const size_t len = static_cast<size_t>(end - off);
    if (!nxrt::mem::is_mapped(base + off, len)) {
        NXLOG_W(kTag, "dynres lock: %s (main+0x%llx) not mapped; not armed", name, static_cast<unsigned long long>(off));
        return false;
    }
    const uint64_t h = fnv1a_64(reinterpret_cast<const uint8_t*>(base + off), len);
    if (h != expected) {
        NXLOG_W(kTag, "dynres lock: %s (main+0x%llx) hash 0x%016llx != 0x%016llx (different build); not armed",
                name, static_cast<unsigned long long>(off), static_cast<unsigned long long>(h), static_cast<unsigned long long>(expected));
        return false;
    }
    return true;
}

int on_dynres_update(::Ctx* c, uint64_t, void*) {
    const uint64_t dynres = c->x[0];
    if (!dynres || !nxrt::mem::is_mapped(dynres, 72)) return 0;

    int32_t prev_rung = 0;
    std::memcpy(&prev_rung, reinterpret_cast<const void*>(dynres + 56), 4);
    const int32_t zero = 0;
    const uint8_t one = 1;
    std::memcpy(reinterpret_cast<void*>(dynres + 56), &zero, 4);   // rung = 0 (top rung for current mode)
    std::memcpy(reinterpret_cast<void*>(dynres + 60), &zero, 4);   // hysteresis counter = 0
    std::memcpy(reinterpret_cast<void*>(dynres + 68), &one, 1);    // built-in dynamic-resolution lock flag = 1

    if (!g_first_call.exchange(true, std::memory_order_relaxed)) {
        NXLOG_I(kTag, "dynres lock active on main+0x%llx (prev rung %d -> locked at rung 0)",
                static_cast<unsigned long long>(kUpdateFn), prev_rung);
    }
    return 0;   // let main+0x65c520 continue: with [dynres+68]==1 it skips load scaling and runs main+0x65c2d0 at rung 0
}

}  // namespace

void install(uint64_t main_base, bool lock_render_size) {
    if (g_hook_id) {
        nxrt::hook_remove(g_hook_id);
        g_hook_id = 0;
    }
    g_first_call.store(false, std::memory_order_relaxed);
    const bool enable = lock_render_size && nxrt::config_get_bool("xc1de", "dynres_lock", true);
    if (!main_base || !enable) {
        NXLOG_I(kTag, "dynres lock disabled by config");
        return;
    }
    if (!verify_fn(main_base, kUpdateFn, kUpdateEnd, kUpdateHash, "dynres::update") ||
        !verify_fn(main_base, kApplyFn, kApplyEnd, kApplyHash, "dynres::apply")) {
        return;
    }
    g_hook_id = nxrt::hook_add_entry(main_base + kUpdateFn, on_dynres_update, nullptr);
    NXLOG_I(kTag, "dynres lock: armed entry hook on main+0x%llx (needs entryhook 710065c520 in sites-main.txt)",
            static_cast<unsigned long long>(kUpdateFn));
}

}  // namespace xc1de_dynres_lock
