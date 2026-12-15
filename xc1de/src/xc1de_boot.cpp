// SPDX-License-Identifier: GPL-3.0-or-later
// xc1de_boot: the first real runtime harness for Xenoblade Chronicles: Definitive Edition (Switch 2 Edition).
//
// It does what the console's loader does, in the order the FEFW base documents:
//   1. map the four NSOs (rtld, main, subsdk0, sdk) at the bases the lifter baked into the generated code,
//   2. register the lifted module tables with the runtime (each library carries the ABI version it was built with),
//   3. link: the runtime's linker ([boot] link = host) or the game's own rtld (link = rtld),
//   4. adopt the host main thread as the guest main thread,
//   5. enter rtld at offset 0 with x0 = 0, x1 = the main thread handle.
//
// Graphics is off in this build ([boot] nvn = 0): the goal is the first SVC / host_import, not a frame.
//
//   xc1de_boot --exefs DIR [--link host|rtld] [--max-seconds N] [--log FILE]
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <string>

#include "nxrt/config.h"
#include "nxrt/diag.h"
#include "nxrt/dispatch.h"
#include "nxrt/frame_limiter.h"
#include "nxrt/gauge.h"
#include "nxrt/hooks.h"
#include "nxrt/input.h"
#include "nxrt/input_source.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/module.h"
#include "nxrt/movie_vdec.h"
#include "nxrt/nxmodule.h"
#include "nxrt/runtime.h"
#include "nxrt/services_api.h"
#include "nxrt/svc.h"
#include "nxrt/gfx.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/nvn.h"
#include "nxrt/nvn_backend.h"
#include "nxrt/platform.h"
#include "nxrt/play.h"

#include <memory>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "xc1dens2/xc1dens2_game.h"
#include "xc1de_modules.h"
#include "xc1de_prompts.h"
#include "voice/xc1de_voice_overlay.h"

#include "play_types.h"

// ---- the keyboard/mouse scheme the game starts with ---------------------------------------------------------------
// Play mode already feeds the binding engine (src/gfx/play/play_engine.h) from the SDL event pump and merges its
// Switch-pad output into every snapshot, for any game. XC1DE had no factory bindings, so the engine had nothing to
// apply and the hardcoded keys in LiveInput below were the only way in. These are the defaults a fresh controls.ini
// is written with, and every one of them can be changed in the F1 page (controls.ini is the file that page edits).
static const char* const kXc1deSettingsText = R"INI(
[meta]
defaults_rev = 14

[bindings.all]
# movement: WASD and the arrow keys
W = move_forward
S = move_back
A = move_left
D = move_right
Up = move_forward
Down = move_back
Left = move_left
Right = move_right
# camera by keyboard; the mouse drives the stick separately (see LiveInput)
I = look_up
K = look_down
J = look_left
L = look_right
# attack / confirm (A): E, and the left mouse button the way a PC port does it
E = btn_a
Mouse1 = btn_a
Return = btn_a
# jump / cancel (B)
Space = btn_b
Backspace = btn_b
Escape = btn_b
# lock-on (R): F. It used to be the right mouse button, but that button is the natural cancel in a menu (see [bindings.menu] in the
# settings file), and one button cannot be both without a menu/field context this game did not have.
# the face buttons on the number row; Q/R page the arts palette (ZL/ZR)
1 = btn_y
2 = btn_a
3 = btn_b
4 = btn_x
Q = btn_zl
R = btn_zr
# the shoulders; F is the lock-on above, so the left shoulder sits on G
G = btn_l
F = btn_r
# menu (Tab), map / minus (V); Esc stays cancel (B), which is what people expect. M carries the left-stick click.
Tab = btn_plus
V = btn_minus
M = btn_lstick
# the wheel scrolls up/down; Z/C drive d-pad left/right (blade switch, party commands, menus)
WheelUp = dpad_up
WheelDown = dpad_down
Z = dpad_left
C = dpad_right
# stick clicks (the left one sits on M, see above)
Left Ctrl = btn_rstick

[bindings.menu]
# Keyboard/mouse only: play mode picks this context from the game's own menu state, and a pad never sees it. One physical key then
# means two things - A/D select in a menu and move in the field, the right button cancels in a menu and does nothing in the field
# (lock-on is F) - and the wheel sends both axes, because a vertical list ignores left/right and a horizontal row ignores up/down.
# Both wheel directions are listed here: a binding of this section replaces the [bindings.all] one for the same input.
WheelUp = dpad_up
WheelUp = dpad_left
WheelDown = dpad_down
WheelDown = dpad_right
A = dpad_left
D = dpad_right
Mouse3 = btn_b

[mouse]
# The mouse drives the camera and its buttons are bound above, so it must not also act as a menu pointer: with
# menu_cursor on, the game's touch path takes the left click before the binding sees it, and Mouse1 = btn_a does
# nothing (issue #69). Set it back to 1 to use the mouse as a pointer in menus.
menu_cursor = 0

[display]
# 16x anisotropic filtering keeps angled ground/distant textures sharp at negligible GPU cost (issue #79).
anisotropy = 16
)INI";

// The `all` layer, not `play`: play mode takes the engine's context from the game table's frame callback, and XC1DE
// declares no frame-step site, so the context never leaves `menu` - a `play` binding would never apply.
//
// controls.ini files written before those bindings existed carry empty [bindings.*] sections, and an empty section
// means "this file is the whole truth", so the factory text above never reaches them. The additions are what play
// mode appends to such a file (defaults_rev 3 -> 4), keeping the old one as .bak.
static const nxrt::play::GameDefaultAddition kXc1deAdditions[] = {
    {7, nxrt::play::Ctx::All, "W", nxrt::play::Act::MoveForward},
    {7, nxrt::play::Ctx::All, "S", nxrt::play::Act::MoveBack},
    {7, nxrt::play::Ctx::All, "A", nxrt::play::Act::MoveLeft},
    {7, nxrt::play::Ctx::All, "D", nxrt::play::Act::MoveRight},
    {7, nxrt::play::Ctx::All, "Up", nxrt::play::Act::MoveForward},
    {7, nxrt::play::Ctx::All, "Down", nxrt::play::Act::MoveBack},
    {7, nxrt::play::Ctx::All, "Left", nxrt::play::Act::MoveLeft},
    {7, nxrt::play::Ctx::All, "Right", nxrt::play::Act::MoveRight},
    {7, nxrt::play::Ctx::All, "I", nxrt::play::Act::LookUp},
    {7, nxrt::play::Ctx::All, "K", nxrt::play::Act::LookDown},
    {7, nxrt::play::Ctx::All, "J", nxrt::play::Act::LookLeft},
    {7, nxrt::play::Ctx::All, "L", nxrt::play::Act::LookRight},
    {7, nxrt::play::Ctx::All, "E", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Mouse1", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Return", nxrt::play::Act::BtnA},
    {7, nxrt::play::Ctx::All, "Space", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Backspace", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Escape", nxrt::play::Act::BtnB},
    {7, nxrt::play::Ctx::All, "Mouse3", nxrt::play::Act::BtnR},
    {11, nxrt::play::Ctx::All, "M", nxrt::play::Act::BtnLStick},
    {10, nxrt::play::Ctx::All, "WheelUp", nxrt::play::Act::DpadUp},
    {10, nxrt::play::Ctx::All, "WheelDown", nxrt::play::Act::DpadDown},
    {13, nxrt::play::Ctx::All, "Z", nxrt::play::Act::DpadLeft},
    {13, nxrt::play::Ctx::All, "C", nxrt::play::Act::DpadRight},
    {13, nxrt::play::Ctx::All, "V", nxrt::play::Act::BtnMinus},
    {9, nxrt::play::Ctx::All, "1", nxrt::play::Act::BtnY},
    {9, nxrt::play::Ctx::All, "2", nxrt::play::Act::BtnA},
    {9, nxrt::play::Ctx::All, "3", nxrt::play::Act::BtnB},
    {9, nxrt::play::Ctx::All, "4", nxrt::play::Act::BtnX},
    {7, nxrt::play::Ctx::All, "Q", nxrt::play::Act::BtnZL},
    {7, nxrt::play::Ctx::All, "R", nxrt::play::Act::BtnZR},
    {7, nxrt::play::Ctx::All, "F", nxrt::play::Act::BtnL},
    {7, nxrt::play::Ctx::All, "G", nxrt::play::Act::BtnR},
    {7, nxrt::play::Ctx::All, "Tab", nxrt::play::Act::BtnPlus},
    {7, nxrt::play::Ctx::All, "M", nxrt::play::Act::BtnMinus},
    {8, nxrt::play::Ctx::All, "V", nxrt::play::Act::BtnLStick},
    {7, nxrt::play::Ctx::All, "Left Ctrl", nxrt::play::Act::BtnRStick},
};

// Readable names for the slots the F1 rebind page lists. The settings-file key stays act_info(a).name ("btn_a"); these
// are only what the page shows, so "1 = Y" reads as "Y" and "Mouse3 = R" as "锁定 (R)".
static const nxrt::play::GameActLabel kXc1deLabels[] = {
    {nxrt::play::Act::MoveForward, "前进", "移动"},
    {nxrt::play::Act::MoveBack, "后退", "移动"},
    {nxrt::play::Act::MoveLeft, "左移", "移动"},
    {nxrt::play::Act::MoveRight, "右移", "移动"},
    {nxrt::play::Act::LookUp, "视角上", "视角"},
    {nxrt::play::Act::LookDown, "视角下", "视角"},
    {nxrt::play::Act::LookLeft, "视角左", "视角"},
    {nxrt::play::Act::LookRight, "视角右", "视角"},
    {nxrt::play::Act::BtnA, "确认 / 攻击 (A)", "按键"},
    {nxrt::play::Act::BtnB, "取消 / 跳跃 (B)", "按键"},
    {nxrt::play::Act::BtnX, "X", "按键"},
    {nxrt::play::Act::BtnY, "Y", "按键"},
    {nxrt::play::Act::BtnL, "L", "按键"},
    {nxrt::play::Act::BtnR, "锁定 (R)", "按键"},
    {nxrt::play::Act::BtnZL, "ZL (技能盘翻页)", "按键"},
    {nxrt::play::Act::BtnZR, "ZR (技能盘翻页)", "按键"},
    {nxrt::play::Act::BtnPlus, "菜单 (+)", "按键"},
    {nxrt::play::Act::BtnMinus, "地图 (-)", "按键"},
    {nxrt::play::Act::BtnLStick, "左摇杆按下", "按键"},
    {nxrt::play::Act::BtnRStick, "右摇杆按下", "按键"},
    {nxrt::play::Act::DpadUp, "十字键 上", "按键"},
    {nxrt::play::Act::DpadDown, "十字键 下", "按键"},
    {nxrt::play::Act::DpadLeft, "十字键 左", "按键"},
    {nxrt::play::Act::DpadRight, "十字键 右", "按键"},
};

static const nxrt::play::GameVocabulary& xc1de_vocabulary() {
    static const nxrt::play::GameVocabulary v = [] {
        nxrt::play::GameVocabulary g;
        g.labels = kXc1deLabels;
        g.label_count = static_cast<unsigned>(sizeof kXc1deLabels / sizeof kXc1deLabels[0]);
        return g;
    }();
    return v;
}
// Settings a later revision changed, for a controls.ini that still holds the old factory value: the mouse pointer
// (rev 12) was on by default until the keyboard/mouse scheme made it take the left click.
static const nxrt::play::GameDefaultChange kXc1deChanges[] = {
    {12, "mouse", "menu_cursor", "1", "0"},
    {13, "display", "anisotropy", "0", "16"},
};

static const nxrt::play::GameDefaults& xc1de_play_defaults() {
    static const nxrt::play::GameDefaults d = [] {
        nxrt::play::GameDefaults g;
        g.settings_text = kXc1deSettingsText;
        g.defaults_rev = 14;
        g.additions = kXc1deAdditions;
        g.addition_count = static_cast<unsigned>(sizeof kXc1deAdditions / sizeof kXc1deAdditions[0]);
        g.vocabulary = &xc1de_vocabulary();
        g.changes = kXc1deChanges;
        g.change_count = static_cast<unsigned>(sizeof kXc1deChanges / sizeof kXc1deChanges[0]);
        return g;
    }();
    return d;
}

static const nxrt::game::Info& xc1de_game_info() {
    static const nxrt::game::Info info = [] {
        nxrt::game::Info g = nxrt::games::xc1dens2::core_info();
        g.play_defaults = &xc1de_play_defaults();
        return g;
    }();
    return info;
}

// The build the log reports. Both build paths fill this in: tools\build\build-boot.ps1 and xc1de\release\CMakeLists.txt
// run `git describe --tags --always --dirty`, so a player's log says which build ran (tag, commit, and whether the
// tree was dirty) instead of a literal that goes stale the moment a release ships.
#ifndef XC1DE_BUILD_STAMP
#define XC1DE_BUILD_STAMP "dev"
#endif

extern "C" {
void xc1de_opus301_install();    // opus301.cpp: hardware Opus -> the sdk's software OpusDecoder (HANDOVER 90)
void xc1de_audio301_install();   // audio301.cpp: nn::audio OutputStream -> the runtime's audio sink (HANDOVER 90)
#ifndef XC1DE_RT_DLL
// The lifted modules live in the player's exe, not in this DLL: see xc1de_modules.h.
extern const NxModule nxmod_main, nxmod_sdk, nxmod_subsdk0, nxmod_rtld;
extern const uint32_t nxmod_main_abi, nxmod_sdk_abi, nxmod_subsdk0_abi, nxmod_rtld_abi;
#ifdef XC1DE_MODULES_7
// The retail 3.0.1 ExeFS carries three more modules (HANDOVER 89): subsdk1 (42 MB, mostly a 34 MB data segment), subsdk2
// (18 MB rodata) and subsdk3. They are linked only when the build passes -Defines XC1DE_MODULES_7, so the dev/playable exe
// (4 modules) keeps building from the same source.
extern const NxModule nxmod_subsdk1, nxmod_subsdk2, nxmod_subsdk3;
extern const uint32_t nxmod_subsdk1_abi, nxmod_subsdk2_abi, nxmod_subsdk3_abi;
#endif
#endif  // XC1DE_RT_DLL
}

namespace {

static uint32_t g_main_handle = 0;   // set after main_thread_adopt; the SDK boot-parameter hook needs it

// Launch diagnostics and the [nvn] defaults, applied on every build of main before anything else is armed. They used to sit in
// the XC2 port's frame-rate code, which never ran on XC1 DE NS2, so XC1 DE NS2 ran without them (mirror_capture off, snapshots on, no
// present lead). With them and a present lead, a 120 fps run on a 24 GB card went from 72-100 to ~111 fps mean (1% low ~40 -> ~75) on 2026-12-09.
static void apply_launch_defaults() {
    // [nvn] mirror_capture gives every submission the buffer bytes of its own submit call, so the GPU no longer reads guest memory
    // live. It needs whole-pool copies in video memory, so it is "auto": on when the copies' budget can hold them (a 16 GB card, not
    // a 12 GB one, an APU or a Steam Deck), and then A7's per-draw instance snapshots are off. Settings the player made win.
    // A stamp the log can be checked against: with two ways to build the runtime (this exe or the package's xc1de_rt.dll),
    // "which binary ran" decided several tests on 2026-11-21. XC1DE_BUILD_STAMP is the tag and commit the build came from
    // (see the top of this file); the media model below still needs its own bump whenever film/decode changes.
    NXLOG_I("xc1de", "build stamp: %s media (end of stream is a separate output; the placeholder track ends with the picture)",
            XC1DE_BUILD_STAMP);
    // The NXRT_* switches this run got, one line, so a log says which launch chain produced it. 2026-11-26: a dev
    // profile that had lost NXRT_NVN_EARLYZ_FS=auto looked like a rendering regression in the code, and nothing in the
    // log said the switch was missing. Paths are left out: they say nothing about behaviour, and one under the user's folder
    // carries their account name into logs that get posted in public issues. Besides the known path keys, any value that looks
    // like a path (a drive letter, a slash or a backslash) is skipped, so a new path switch stays out without being listed here.
    {
        std::string switches;
        if (LPCH block = ::GetEnvironmentStringsA()) {
            for (const char* e = block; *e; e += std::strlen(e) + 1) {
                if (std::strncmp(e, "NXRT_", 5) != 0) continue;
                const char* eq = std::strchr(e, '=');
                if (!eq) continue;
                const std::string key(e, static_cast<std::size_t>(eq - e));
                const char* v = eq + 1;
                const bool pathlike = (std::isalpha(static_cast<unsigned char>(v[0])) && v[1] == ':') || std::strchr(v, '\\') ||
                                      std::strchr(v, '/');
                if (pathlike || key == "NXRT_NVN_SHADER_CACHE" || key == "NXRT_FS_ROMFS" || key == "NXRT_FS_SAVE_DIR" ||
                    key == "NXRT_AOC_DIR" || key == "NXRT_NVN_DUMP_MISSING" || key == "NXRT_INI" ||
                    key == "NXRT_DLSS_HOT_FILE" || key == "NXRT_NVN_SKIP_FS_FILE" || key == "NXRT_NVN_HOT_STATE_FILE")
                    continue;   // paths
                if (!switches.empty()) switches += ' ';
                switches += e;
            }
            ::FreeEnvironmentStringsA(block);
        }
        NXLOG_I("xc1de", "launch switches: %s", switches.empty() ? "(none)" : switches.c_str());
    }
    if (!nxrt::config_has("nvn", "mirror_capture")) nxrt::config_set("nvn", "mirror_capture", "auto");
    if (!nxrt::config_has("nvn", "snapshot_instances")) nxrt::config_set("nvn", "snapshot_instances", "auto");
    // The guest may lead the replay by one frame while mirror_capture is on (the capture holds each submission's bytes, so the
    // game can write the next frame meanwhile): 4-5 fps in a cutscene on an 8 GB laptop GPU (#18). "auto" = 1 while mirror_capture
    // is on, else 0. Set explicitly, because the runtime's own default is 1. The black lines it seemed to cause on the title
    // screen were DLSS switching to Performance at boot with a model that draws them on native input (fixed by #19).
    if (!nxrt::config_has("nvn", "present_ahead")) nxrt::config_set("nvn", "present_ahead", "auto");
    // The effects' particle updates (vertex shaders writing storage) stay in the capture's copy: written back, their whole ranges
    // went over the CPU's next-frame words and the waterfall mist blinked (nvn_replay.cpp, [nvn] mirror_gfx_storage_writeback).
    if (!nxrt::config_has("nvn", "mirror_gfx_storage_writeback")) nxrt::config_set("nvn", "mirror_gfx_storage_writeback", "0");
    if (!nxrt::config_has("nvn", "early_fragment_tests")) nxrt::config_set("nvn", "early_fragment_tests", "early");
    NXLOG_I("xc1de", "present_ahead = %s (auto = 1 while [nvn] mirror_capture is on, else 0; [nvn] present_ahead overrides this default)",
            nxrt::config_get_str("nvn", "present_ahead", "").c_str());
}

constexpr uint64_t kMainBase = 0x7100000000ull;

// Module bases, filled from the table the exe hands over. File scope because the hook callbacks below are plain
// function pointers and cannot capture anything.
static uint64_t g_sdk_base = 0, g_rtld_base = 0;

// The module table: the exe owns it (it links the lifted libraries) and the DLL is handed it, so a small range
// wrapper lets the loop below read the same in both builds.
struct ModuleTable {
    const ModEntry *first;
    int count;
    const ModEntry *begin() const { return first; }
    const ModEntry *end() const { return first + count; }
};

#ifdef XC1DE_RT_DLL
static const ModEntry *g_modules = nullptr;
static int g_module_count = 0;
extern "C" __declspec(dllexport) void xc1de_rt_set_modules(const ModEntry *mods, int count) {
    g_modules = mods;
    g_module_count = count;
}
static ModuleTable module_table() { return ModuleTable{g_modules, g_module_count}; }
#else
// The console loader's order: rtld first (it is the entry), then main, the subsdks, sdk.
#ifdef XC1DE_MODULES_7
const ModEntry kModules[] = {
    {"rtld", &nxmod_rtld, &nxmod_rtld_abi},
    {"main", &nxmod_main, &nxmod_main_abi},
    {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi},
    {"subsdk1", &nxmod_subsdk1, &nxmod_subsdk1_abi},
    {"subsdk2", &nxmod_subsdk2, &nxmod_subsdk2_abi},
    {"subsdk3", &nxmod_subsdk3, &nxmod_subsdk3_abi},
    {"sdk", &nxmod_sdk, &nxmod_sdk_abi},
};
#else
const ModEntry kModules[] = {
    {"rtld", &nxmod_rtld, &nxmod_rtld_abi},
    {"main", &nxmod_main, &nxmod_main_abi},
    {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi},
    {"sdk", &nxmod_sdk, &nxmod_sdk_abi},
};
#endif
static ModuleTable module_table() { return ModuleTable{kModules, int(sizeof(kModules) / sizeof(kModules[0]))}; }
#endif  // XC1DE_RT_DLL

[[noreturn]] void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    std::fputc('\n', stderr);
    va_end(ap);
    nxrt::log_flush();
    // A start-up failure must not run teardown. By the time die() is reachable the NVN back end is up and the shader
    // preload has six threads running, and their static destructors abort() inside std::exit - so the process died with
    // 0xC0000409 instead of 2 and the line above was the only clue (issue #122: setup reported "prefill crashed
    // (0xC0000409)" and the real reason, "module file not found: <exefs>\\rtld", sat on a stderr the setup discarded).
    std::_Exit(2);
}

bool file_exists(const std::string &p) {
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

// SDL3: the pad state (and newly plugged pads) only move when its event queue is pumped, which nothing does for this
// game; the live source pumps it below. No SDL header here, only the two calls that are needed.
extern "C" void SDL_UpdateGamepads(void);

// Nothing pumps SDL's queue for this game, so window and pad events would pile up forever. Pump it from the input
// source on a 5 ms rhythm: it keeps the pad state fresh, opens pads that were plugged in, and makes the close button and
// Alt+F4 work. XC1DE_NO_SDL_PUMP=1 leaves it alone (then only the keyboard is live).
void pump_platform_events(bool any_pad) {
    static const bool off = std::getenv("XC1DE_NO_SDL_PUMP") != nullptr;
    if (off) return;
    static std::chrono::steady_clock::time_point next{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + (any_pad ? std::chrono::milliseconds(5) : std::chrono::milliseconds(500));   // discovery can be slow
    nxrt::platform::pump_events(false, 0);
    if (nxrt::platform::quit_requested()) {
        NXLOG_I("input", "window close requested: exiting");
        nxrt::log_flush();
        std::_Exit(0);
    }
}

nxrt::gfx::Renderer *g_renderer = nullptr;   // for the F12 screenshot hotkey

// ---- live input: keyboard and the first gamepad ---------------------------------------------------------------
// The base runtime puts its real input into the hid service from play mode, and play mode pumps the SDL queue on the
// game's main thread - a site XC1DE never declares ("the game lists no frame-step sites", docs/FORK-PLAN). So the SDL
// queue is never pumped and its input source never updates: the window shows a game that ignores the keyboard.
// The hid service samples an InputSource every 5 ms from its own thread, so this source reads the state itself:
//   keyboard  Win32 GetAsyncKeyState (thread safe, needs no SDL; only while the window has the focus)
//   gamepad   platform::gamepad_poll (SDL's cached pad state, refreshed here with SDL_UpdateGamepads)
// XC1DE_PRESS presses stay on top of it, so a scripted run and a human can drive one process. XC1DE_NO_INPUT=1 turns the
// live part off (a scripted run that must not see the keyboard).
void route_record(const nxrt::hid::InputSnapshot &s);   // XC1DE_ROUTE_OUT (see "replay routes" below)

class LiveInput final : public nxrt::hid::ManualInputSource {
public:
    void poll(nxrt::hid::InputSnapshot &out) override {
        nxrt::hid::ManualInputSource::poll(out);   // scripted presses / connected pads from the harness
        live(out);
        route_record(out);                         // what the game saw, for XC1DE_ROUTE_OUT
    }

private:
    static bool down(int vk) { return (::GetAsyncKeyState(vk) & 0x8000) != 0; }
    // A hotkey is polled once per presented frame, so a quick tap can fall between two polls (20-30 fps in the port). The low
    // bit is set when the key went down since the previous call and is cleared by it, which catches that tap.
    static bool tapped(int vk) { return (::GetAsyncKeyState(vk) & 0x0001) != 0; }
    void live(nxrt::hid::InputSnapshot &out);

    unsigned shots = 0;
    int f12_left = 0;              // frames still to write from one F12 press (NXRT_SHOT_BURST)
    std::vector<uint8_t> shot_raw_buf;     // NXRT_SHOT_RAW: the last captured frame, RGBA
    uint32_t shot_raw_w = 0, shot_raw_h = 0;
    bool shot_raw_have = false;
    unsigned shot_raw_idx = 0;
    void write_raw_frame();
    bool f12_was_down = false;
    bool f11_was_down = false;
};

// Half resolution, raw RGBA, header of two uint32 (w, h): a burst that comes out in order and consecutive.
void LiveInput::write_raw_frame() {
    if (shot_raw_w < 2 || shot_raw_h < 2) return;
    // The capture fills the vector and the dimensions together; anything else means a frame was skipped and the two no
    // longer describe each other. Reading it without this check faulted at once (2026-11-21).
    const size_t want = static_cast<size_t>(shot_raw_w) * shot_raw_h * 4;
    if (shot_raw_buf.size() != want) {
        static bool said = false;
        if (!said) {
            said = true;
            NXLOG_E("input", "raw burst: buffer %zu bytes, but %ux%u needs %zu: skipped", shot_raw_buf.size(), shot_raw_w, shot_raw_h, want);
        }
        return;
    }
    const uint32_t w = shot_raw_w / 2, h = shot_raw_h / 2;
    std::vector<uint8_t> half(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* r0 = shot_raw_buf.data() + static_cast<size_t>(2 * y) * shot_raw_w * 4;
        const uint8_t* r1 = r0 + static_cast<size_t>(shot_raw_w) * 4;
        uint8_t* o = half.data() + static_cast<size_t>(y) * w * 4;
        for (uint32_t x = 0; x < w; ++x)
            for (int c = 0; c < 4; ++c)
                o[x * 4 + c] = static_cast<uint8_t>((r0[static_cast<size_t>(2 * x) * 4 + c] + r0[static_cast<size_t>(2 * x + 1) * 4 + c] +
                                                     r1[static_cast<size_t>(2 * x) * 4 + c] + r1[static_cast<size_t>(2 * x + 1) * 4 + c]) / 4);
    }
    CreateDirectoryA("shots_raw", nullptr);
    char path[64];
    std::snprintf(path, sizeof path, "shots_raw\\frame_%04u.bin", shot_raw_idx++);
    if (FILE* f = std::fopen(path, "wb")) {
        const uint32_t head[2] = {w, h};
        std::fwrite(head, sizeof head, 1, f);
        std::fwrite(half.data(), 1, half.size(), f);
        std::fclose(f);
    }
}

void LiveInput::live(nxrt::hid::InputSnapshot &out) {
    using namespace nxrt::hid;
    static const bool off = std::getenv("XC1DE_NO_INPUT") != nullptr;
    if (off) return;
    int kx = 0, ky = 0, klx = 0, kly = 0;       // keyboard sticks (full deflection)
    uint64_t kb = 0;
    bool mouse_moved = false;                   // the mouse counts moved this poll (for [prompts] style = auto)
    // Keys belong to the window that has the focus. SDL's own focus flag never changes here (nothing pumps its event
    // queue), so ask Win32 for the foreground window: the same answer without needing an event pump.
    const HWND own = static_cast<HWND>(nxrt::platform::native_hwnd());
    const HWND fg = ::GetForegroundWindow();
    const bool focused = own && fg == own;
    const bool menu_blocked = nxrt::play::overlay_blocks_game();
    // Play mode's frame clock (frame_boundary_tick) is the only one XC1DE could have: the game names no frame_update site, so
    // play's own Update hook never runs and stats().frames stays 0. Nothing ticks it on XC1 DE NS2 yet (no frame boundary site is known). One line two seconds in,
    // so a scripted run shows the period the mouse camera normalises with - the camera itself needs the focus and does not
    // run in one (issue #69).
    {
        // Two lines: 2 s in (still the boot's shader compiles, so it is the pessimistic number) and 8 s later (steady state,
        // the one the normalisation converges on). Then silent.
        static int stage = 0;
        static uint64_t clock0_ns = 0, clock0_frames = 0;
        if (stage < 2) {
            const nxrt::play::FrameClock c = nxrt::play::frame_clock();
            if (c.ns != 0) {
                if (clock0_ns == 0) {
                    clock0_ns = c.ns;
                    clock0_frames = c.frames;
                } else {
                    const uint64_t want = stage == 0 ? 2000000000ull : 8000000000ull;
                    if (c.ns - clock0_ns > want && c.frames > clock0_frames) {
                        const double s = static_cast<double>(c.ns - clock0_ns) * 1e-9;
                        const double ms = s * 1000.0 / static_cast<double>(c.frames - clock0_frames);
                        NXLOG_I("input", "frame clock: %llu frames in %.2f s = %.2f ms per frame (%.1f fps)",
                                static_cast<unsigned long long>(c.frames - clock0_frames), s, ms, 1000.0 / ms);
                        ++stage;
                        clock0_ns = c.ns;
                        clock0_frames = c.frames;
                    }
                }
            }
        }
    }
    // Mouse camera: capture the pointer (relative mode, raw and unaccelerated counts) while the game has the focus and no
    // page is open, and turn the counts into right-stick deflection for this frame. The game's own camera curve runs on top,
    // which is why this drives the stick instead of a yaw angle. [xc1de] mouse_capture = 0 leaves the pointer to the game.
    static const bool ini_mouse_cam = nxrt::config_get_bool("xc1de", "mouse_capture", true);
    const bool mouse_cam = ini_mouse_cam && nxrt::play::live_pad_config().mouse_camera_capture;
    // The gain is the F1 page's [mouse] stick_scale (controls.ini), read live so its slider needs no restart.
    static const bool mouse_invert_y = nxrt::config_get_bool("xc1de", "mouse_invert_y", false);
    static bool mouse_held = false;
    const bool want_mouse = mouse_cam && own != nullptr && focused && !menu_blocked;
    if (want_mouse != mouse_held) {
        mouse_held = want_mouse;
        nxrt::play::set_external_mouse_capture(mouse_held);
        nxrt::platform::set_relative_mouse(mouse_held);
        if (mouse_held) nxrt::input::mouse_delta_take();   // drop whatever piled up before the capture
        NXLOG_I("input", "mouse camera %s", mouse_held ? "on (pointer captured)" : "off");
    }
    // one line the first time a mapped key is down, so a hands-on session can be told from "the keyboard is not seen"
    static bool said_focus = false;
    if (!said_focus && own && (down('W') || down(VK_SPACE) || down(VK_RETURN) || down(VK_ESCAPE) || down('A'))) {
        said_focus = true;
        NXLOG_I("input", "keyboard seen: window %p, foreground %p (%s)", static_cast<void *>(own), static_cast<void *>(fg),
                focused ? "keys go to the game" : "the game does not have the focus: keys are ignored");
    }
    if (focused && !menu_blocked) {
        // The keyboard and mouse buttons are not read here: play mode's binding engine owns them (kXc1deSettingsText at the
        // top of this file, rebindable in the F1 page). PlaySource would merge the engine's output itself, but this source
        // replaces PlaySource on purpose (see the set_input_source call below), so ask the engine directly.
        uint64_t eb = 0;
        float blx = 0, bly = 0, brx = 0, bry = 0;
        if (nxrt::play::binding_output(nxrt::FrameLimiter::now_ns(), &eb, &blx, &bly, &brx, &bry)) {
            kb |= eb;
            if (blx != 0.0f || bly != 0.0f) {
                kx += static_cast<int>(std::lround(blx * 32767.0f));
                ky += static_cast<int>(std::lround(bly * 32767.0f));
            }
            if (brx != 0.0f || bry != 0.0f) {
                klx += static_cast<int>(std::lround(brx * 32767.0f));
                kly += static_cast<int>(std::lround(bry * 32767.0f));
            }
        }
        if (mouse_held) {
            // This source is polled every 5 ms but the game samples the pad once a frame (~16.7 ms), so the counts have to
            // outlive the tick that read them: summing them into a decaying accumulator keeps roughly a frame of motion
            // instead of handing the game only the last 5 ms of it (which is what made the camera crawl).
            static double acc_x = 0.0, acc_y = 0.0;
            const nxrt::input::MouseDelta d = nxrt::input::mouse_delta_take();
            if (d.dx != 0.0 || d.dy != 0.0) mouse_moved = true;
            acc_x += d.dx;
            acc_y += d.dy;
            const double full = (std::max)(1.0, static_cast<double>(nxrt::play::live_pad_config().mouse_stick_scale));

            // The game adds "stick * speed" to the camera every frame without a delta time, so a stick fed from a time-based
            // accumulator turns the view faster the higher the frame rate (issue #69: "above 30 fps the view turns faster").
            // Normalise the stick to a 60 Hz frame, the rate the default sensitivity was tuned at, so 30, 60 and 120 fps all turn
            // the same amount for the same mouse movement. The period comes from play mode's frame clock - frame_boundary_tick,
            // one tick per presented frame, the only frame counter XC1DE has (stats().frames counts Update hook calls and never
            // moves here) - smoothed, and falls back to 1.0 while it is unknown.
            static uint64_t last_frame = ~0ull;
            static uint64_t last_frame_ns = 0;
            static double frame_s = 1.0 / 60.0;
            const nxrt::play::FrameClock clock = nxrt::play::frame_clock();
            const uint64_t frame = clock.frames;
            const uint64_t now = clock.ns != 0 ? clock.ns : nxrt::FrameLimiter::now_ns();
            if (frame != last_frame) {
                if (last_frame != ~0ull && last_frame_ns != 0 && now > last_frame_ns) {
                    const double measured = static_cast<double>(now - last_frame_ns) * 1e-9;
                    // Ignore stalls (loading, a shader compile) and impossible values: they are not the frame rate.
                    if (measured > 0.002 && measured < 0.2) frame_s = frame_s * 0.8 + measured * 0.2;
                }
                last_frame = frame;
                last_frame_ns = now;
            }
            // The bounds are a guard against a nonsense measurement, not a design choice, so they sit at the edges of what a
            // playable frame rate is: 0.25..3.0 covers 20..240 fps, and 20 is where a scene that slow has other problems. The
            // ceiling was 2.0 (= exactly 30 fps) until an in-game 30 fps run settled at 35.5 ms and saturated it.
            const double frame_scale = std::clamp(frame_s * 60.0, 0.25, 3.0);

            // Counts past full deflection used to be clamped away, which is what "a fast flick stops early" is: keep the excess and
            // hand it out over the next few frames instead (at most two, so a flick never feels like it keeps sliding).
            static double carry_x = 0.0, carry_y = 0.0;
            const double dy = mouse_invert_y ? -acc_y : acc_y;
            const double want_x = acc_x * frame_scale / full + carry_x;
            const double want_y = -dy * frame_scale / full + carry_y;
            const double out_x = std::clamp(want_x, -1.0, 1.0);
            const double out_y = std::clamp(want_y, -1.0, 1.0);
            carry_x = std::clamp(want_x - out_x, -2.0, 2.0);
            carry_y = std::clamp(want_y - out_y, -2.0, 2.0);
            if (out_x != 0.0 || out_y != 0.0) {
                klx += static_cast<int>(std::lround(out_x * 32767.0));
                kly += static_cast<int>(std::lround(out_y * 32767.0));
            }
            // XC1DE_MOUSE_DEBUG=1: twice a second, what the camera actually got. The instrument for the 30/60/120 fps A/B.
            static const bool mouse_dbg = std::getenv("XC1DE_MOUSE_DEBUG") != nullptr;
            if (mouse_dbg) {
                static uint64_t said_ns = 0;
                if (now - said_ns > 500000000ull) {
                    said_ns = now;
                    NXLOG_I("input", "mouse: frame %.2f ms scale %.2f counts %.1f,%.1f stick %.2f,%.2f carry %.2f,%.2f",
                            frame_s * 1000.0, frame_scale, acc_x, acc_y, out_x, out_y, carry_x, carry_y);
                }
            }
            acc_x *= 0.55;      // ~10 ms of memory: a frame's worth at 60 fps, and no leftover after a stop
            acc_y *= 0.55;
        }
    }
    if (focused) {
        // F12: write the next presented frame as shots_manual/shot_NNNN.png (RGBA8). Works any time, also mid-cutscene.
        // NXRT_SHOT_BURST=N makes one press take the next N frames: a flicker that lasts a few frames cannot be caught by
        // hand, and a run of consecutive PNGs shows whether a part vanishes, moves or tears.
        static const int shot_burst = [] {
            const char* s = std::getenv("NXRT_SHOT_BURST");
            const int n = s ? std::atoi(s) : 1;
            return n > 0 ? n : 1;
        }();
        // NXRT_SHOT_RAW=1: the burst writes half-resolution raw RGBA instead of PNG. A 1440p PNG takes 200-300 ms to encode
        // and the capture is one slot, so at 60 fps only every tenth frame of a burst survives; raw frames come out in order
        // and consecutive, which is what a flicker that alternates per frame needs.
        static const bool shot_raw = std::getenv("NXRT_SHOT_RAW") != nullptr;
        const bool f12 = down(VK_F12) || tapped(VK_F12);
        if (f12 && !f12_was_down) {
            f12_left = shot_burst;
            shot_raw_have = false;
            shot_raw_idx = 0;
            NXLOG_I("input", "F12: %d frame(s) into %s", shot_burst, shot_raw ? "shots_raw" : "shots_manual");
        }
        f12_was_down = f12;
        static bool f4_was_down = false;
        const bool f4 = down(VK_F4) || tapped(VK_F4);
        if (f4 && !f4_was_down) nxrt::play::toggle_picker();
        f4_was_down = f4;
        static bool f5_was_down = false;
        const bool f5 = down(VK_F5) || tapped(VK_F5);
        if (f5 && !f5_was_down) {
            if (down(VK_CONTROL))    xc1de::voice::toggle_log();
            else if (down(VK_SHIFT)) xc1de::voice::cycle_density();
            else                     xc1de::voice::toggle();
        }
        f5_was_down = f5;
        if (xc1de::voice::debug_enabled()) {
            static bool f6_was_down = false;
            const bool f6 = down(VK_F6) || tapped(VK_F6);
            if (f6 && !f6_was_down) xc1de::voice::trigger_mock(0);
            f6_was_down = f6;
            static bool f7_was_down = false;
            const bool f7 = down(VK_F7) || tapped(VK_F7);
            if (f7 && !f7_was_down) xc1de::voice::trigger_mock(1);
            f7_was_down = f7;
            static bool f8_was_down = false;
            const bool f8 = down(VK_F8) || tapped(VK_F8);
            if (f8 && !f8_was_down) xc1de::voice::toggle_mock_combat_mode();
            f8_was_down = f8;
        }
        if (shot_raw) {
            if (f12_left > 0 && shot_raw_have) {
                write_raw_frame();     // the buffer filled at the end of the previous frame
                --f12_left;
            }
            if (f12_left > 0 && g_renderer) {
                g_renderer->capture_next_frame(&shot_raw_buf, &shot_raw_w, &shot_raw_h);
                shot_raw_have = true;
                if (f12_left == 1) NXLOG_I("input", "F12: %d raw frame(s) written", shot_raw_idx);
            }
        } else if (f12_left > 0 && g_renderer) {
            char path[64];
            std::snprintf(path, sizeof path, "shots_manual\\shot_%04u.png", ++shots);
            CreateDirectoryA("shots_manual", nullptr);
            g_renderer->request_screenshot(path);
            if (--f12_left == 0) NXLOG_I("input", "F12: %u screenshots written", shots);
        }
        // F9 or Ctrl+F11: trace the next presented frame (plain F11 is fullscreen toggle in play mode).
        const bool trace_key = (down(VK_F9) || tapped(VK_F9)) || (down(VK_CONTROL) && (down(VK_F11) || tapped(VK_F11)));
        if (trace_key && !f11_was_down) {
            static const int trace_span = [] {
                const char* s = std::getenv("NXRT_TRACE_SPAN");
                return s ? std::atoi(s) : 0;
            }();
            if (trace_span > 0) {
                nxrt::nvn::backend_trace_frames(trace_span);
                NXLOG_I("input", "F9/Ctrl+F11: tracing the next %d frames", trace_span);
            } else {
                nxrt::nvn::backend_trace_next_frame();
                NXLOG_I("input", "F9/Ctrl+F11: tracing the next frame (render targets -> trace_t<id>_<fmt>.png here)");
            }
        }
        f11_was_down = trace_key;
    } else if (down(VK_F12) || down(VK_F9)) {
        // a hotkey is held but the window does not have the focus: say so once, so a session log can tell it apart from
        // "the hotkey is broken"
        static bool said = false;
        if (!said) {
            said = true;
            NXLOG_I("input", "hotkey seen, but the game window is not the foreground window: click the window first");
        }
    }
    // mouse -> touch (HANDOVER 86.14): the 3.0.0 guest ignores the pad's button bits, so the menu can still be driven by clicking
    // it. Left button down = one finger at the pointer, scaled from the window's client area to the 1280x720 touch screen.
    // XC1DE_NO_TOUCH=1 turns it off.
    static const bool touch_off = std::getenv("XC1DE_NO_TOUCH") != nullptr;
    if (!touch_off && focused && own && !menu_blocked) {
        POINT pt{};
        RECT rc{};
        if (::GetCursorPos(&pt) && ::ScreenToClient(own, &pt) && ::GetClientRect(own, &rc)) {
            const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
            const bool lmb = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            if (lmb && cw > 0 && ch > 0) {
                int tx = static_cast<int>(static_cast<long long>(pt.x) * 1280 / cw);
                int ty = static_cast<int>(static_cast<long long>(pt.y) * 720 / ch);
                tx = std::clamp(tx, 0, 1279);
                ty = std::clamp(ty, 0, 719);
                out.touch.count = 1;
                out.touch.fingers[0].id = 0;
                out.touch.fingers[0].x = static_cast<uint32_t>(tx);
                out.touch.fingers[0].y = static_cast<uint32_t>(ty);
                static bool said = false;
                if (!said) {
                    said = true;
                    NXLOG_I("input", "touch: mouse -> touch at %d,%d (client %dx%d)", tx, ty, cw, ch);
                }
            }
        }
    }
    // gamepad: play mode pumps SDL's event queue on the window-owning main thread (play.cpp keyboard_service),
    // which keeps pad discovery and state fresh without cross-thread SDL_PollEvent races.
    const nxrt::play::LivePadConfig pcfg = nxrt::play::live_pad_config();
    const bool confirm_swap = xc1de::prompts::swap_confirm_active();
    int px = 0, py = 0, prx = 0, pry = 0;
    uint64_t pb = 0;
    uint32_t raw_buttons = 0;   // the SDL button mask as the pads report it (XC1DE_PAD_DEBUG)
    uint32_t raw_unmapped = 0;  // the device's own mask, before SDL's gamepad mapping
    if (nxrt::input::gamepad_count()) {
        // SDL hands a pad that went away and came back a NEW instance id (a power-save drop, a Bluetooth hiccup, the
        // window losing the foreground and getting it again: the log shows "gamepad 3 added ... removed ... gamepad 4
        // added ..."). A cached id nothing answers to means no pad input for the rest of the run, which reads as "the
        // controller stopped working although it is fine", so keep the cached id only while the list still has it.
        nxrt::input::GamepadInfo list[8];
        const size_t n = nxrt::input::gamepad_list(list, 8);
        // Poll EVERY pad and merge the results; never let the first entry of the list veto the rest. Virtual Desktop
        // (and similar software) installs an "XBOX Synthetic Gamepad" that enumerates BEFORE the real pad and answers
        // every poll with zeros - taking list[0] then reads as "the controller is dead" while it is perfectly fine
        // (HANDOVER 40.43). Merging also survives SDL handing a re-attached pad a new instance id.
        static int last_active_kind = -1;
        static bool prev_south = false, prev_east = false;
        static bool south_swap_latch = false, east_swap_latch = false;
        bool any_south = false, any_east = false;
        int fallback_kind = -1;
        bool last_present = false;
        for (size_t i = 0; i < n; ++i) {
            nxrt::platform::GamepadRaw raw;
            if (!nxrt::platform::gamepad_poll(list[i].id, &raw)) continue;
            const int cur_kind = static_cast<int>(list[i].kind);
            if (cur_kind == last_active_kind) last_present = true;
            if (fallback_kind < 0 || (fallback_kind == 0 && cur_kind > 0)) fallback_kind = cur_kind;
            // SDL's gamepad mapping can report axes but no buttons at all (a synthetic pad, or a device it has no mapping for):
            // then the unmapped mask is the only thing left, so fall back to it (HANDOVER 86.11). The bit positions differ:
            // SDL's gamepad order has BACK 4 / START 6 / LB 9 / RB 10 / L3 7 / R3 8, a device's own order is the HID one
            // (LB 4 / RB 5 / BACK 6 / START 7 / L3 8 / R3 9), so the fallback maps by that.
            const uint32_t m = raw.buttons;
            const bool raw_mode = (m == 0 && raw.raw_buttons != 0);
            raw_buttons |= raw_mode ? raw.raw_buttons : m;
            raw_unmapped |= raw.raw_buttons;
            const bool pad_active = (m != 0 || raw.raw_buttons != 0 ||
                                     std::abs(raw.axes[0]) > 6000 || std::abs(raw.axes[1]) > 6000 ||
                                     std::abs(raw.axes[2]) > 6000 || std::abs(raw.axes[3]) > 6000 ||
                                     raw.axes[4] > 8000 || raw.axes[5] > 8000);
            if (pad_active) { last_active_kind = cur_kind; last_present = true; }
            auto has = [&](int bit) { return (m >> bit) & 1u; };
            auto hasr = [&](int bit) { return (raw.raw_buttons >> bit) & 1u; };
            // Face mapping, the same answer the button icons use (xc1de::prompts::swap_confirm_active):
            // - Xbox/PlayStation with [prompts] confirm = south (the default): South=A (confirm), East=B (cancel), West=X, North=Y.
            // - [prompts] confirm = east, or a Switch pad / Switch style: the console's diamond (East=A, South=B, North=X, West=Y).
            // Per-button rising-edge latch prevents accidental misfire while the setting changes with a button held.
            const bool legacy_label_fallback = confirm_swap;
            auto map_face = [&](bool south, bool east, bool west, bool north) {
                if (south) any_south = true;
                if (east)  any_east = true;
                if (west)  pb |= btn(legacy_label_fallback ? kBtnX : kBtnY);
                if (north) pb |= btn(legacy_label_fallback ? kBtnY : kBtnX);
            };
            if (raw_mode) {
                map_face(hasr(0), hasr(1), hasr(2), hasr(3));
                if (hasr(4)) pb |= btn(kBtnL);
                if (hasr(5)) pb |= btn(kBtnR);
                if (hasr(6)) pb |= btn(kBtnMinus);
                if (hasr(7)) pb |= btn(kBtnPlus);
                if (hasr(8)) pb |= btn(kBtnStickL);
                if (hasr(9)) pb |= btn(kBtnStickR);
                if (hasr(11)) pb |= btn(kBtnUp);
                if (hasr(12)) pb |= btn(kBtnDown);
                if (hasr(13)) pb |= btn(kBtnLeft);
                if (hasr(14)) pb |= btn(kBtnRight);
            } else {
                map_face(has(0), has(1), has(2), has(3));
                if (has(9)) pb |= btn(kBtnL);
                if (has(10)) pb |= btn(kBtnR);
                if (has(6)) pb |= btn(kBtnPlus);
                if (has(4)) pb |= btn(kBtnMinus);
                if (has(7)) pb |= btn(kBtnStickL);
                if (has(8)) pb |= btn(kBtnStickR);
                if (has(11)) pb |= btn(kBtnUp);
                if (has(12)) pb |= btn(kBtnDown);
                if (has(13)) pb |= btn(kBtnLeft);
                if (has(14)) pb |= btn(kBtnRight);
            }
            if (raw.axes[4] > 8000) pb |= btn(kBtnZL);
            if (raw.axes[5] > 8000) pb |= btn(kBtnZR);
            // sticks: keep the largest deflection any pad reports, so a second (silent) pad cannot zero a real one
            if (raw.axes[0] * raw.axes[0] > px * px) px = raw.axes[0];
            { const int v = -raw.axes[1]; if (v * v > py * py) py = v; }   // SDL y is down-positive, hid y is up-positive
            if (raw.axes[2] * raw.axes[2] > prx * prx) prx = raw.axes[2];
            { const int v = -raw.axes[3]; if (v * v > pry * pry) pry = v; }
        }
        const bool want_swap_ab = confirm_swap;
        if (any_south) {
            if (!prev_south) south_swap_latch = want_swap_ab;
            pb |= btn(south_swap_latch ? kBtnA : kBtnB);
        }
        if (any_east) {
            if (!prev_east) east_swap_latch = want_swap_ab;
            pb |= btn(east_swap_latch ? kBtnB : kBtnA);
        }
        prev_south = any_south;
        prev_east = any_east;
        if (!last_present) last_active_kind = -1;
        xc1de::prompts::note_pad_kind(last_active_kind >= 0 ? last_active_kind : fallback_kind);
        // What the pad reports, before anything is applied: the F1 calibration shows it and stores the rest position.
        nxrt::play::publish_raw_left_stick(static_cast<float>(px) / 32767.0f, static_cast<float>(py) / 32767.0f);
        // A worn stick rests off zero, and a radial dead zone cannot fix that: it removes the small signal but the axis
        // still leans one way, so "push back" becomes a slow walk (issue #76). Subtract the measured centre first.
        nxrt::play::publish_raw_right_stick(static_cast<float>(prx) / 32767.0f, static_cast<float>(pry) / 32767.0f);
        px = std::clamp(px - pcfg.ls_center_x, -32767, 32767);
        py = std::clamp(py - pcfg.ls_center_y, -32767, 32767);
        prx = std::clamp(prx - pcfg.rs_center_x, -32767, 32767);
        pry = std::clamp(pry - pcfg.rs_center_y, -32767, 32767);
        auto apply_deadzone = [](int &sx, int &sy, float dz, float max_travel) {
            const float fx = static_cast<float>(sx) / 32767.0f;
            const float fy = static_cast<float>(sy) / 32767.0f;
            const float mag = std::sqrt(fx * fx + fy * fy);
            if (mag <= dz || dz >= 0.99f) { sx = 0; sy = 0; return; }
            const float span = (std::max)(0.05f, max_travel - dz);
            const float sc = (std::min)(1.0f, (mag - dz) / span) / mag;
            sx = std::clamp(static_cast<int>(std::lround(fx * sc * 32767.0f)), -32767, 32767);
            sy = std::clamp(static_cast<int>(std::lround(fy * sc * 32767.0f)), -32767, 32767);
        };
        apply_deadzone(px, py, pcfg.stick_deadzone, pcfg.stick_max);
        apply_deadzone(prx, pry, pcfg.right_deadzone, 1.0f);
        if (prx || pry) {
            prx = std::clamp(static_cast<int>(std::lround(static_cast<float>(prx) * pcfg.look_sens)), -32767, 32767);
            pry = std::clamp(static_cast<int>(std::lround(static_cast<float>(pry) * pcfg.look_sens)), -32767, 32767);
            if (pcfg.invert_y) pry = -pry;
        }
    }
    // XC1DE_PAD_DEBUG: what the pads report BEFORE the mapping, logged when the raw button mask changes (and every 3 s while a
    // pad is deflected). A pad whose sticks move but whose mask stays 0 is an SDL-level problem (mapping/instance), not ours;
    // a non-zero mask that does not reach the game is our mapping. HANDOVER 86.11.
    static const bool pad_dbg = std::getenv("XC1DE_PAD_DEBUG") != nullptr;
    if (pad_dbg && nxrt::input::gamepad_count()) {
        static uint32_t last_mask = 0xffffffffu;
        static uint64_t last_ns = 0;
        static uint32_t shown = 0;
        const uint64_t now = nxrt::platform::ticks_ns();
        const bool moved = px || py || prx || pry;
        if (raw_buttons != last_mask || (moved && now - last_ns > 3000000000ull)) {
            last_mask = raw_buttons;
            last_ns = now;
            if (shown++ < 400)
                NXLOG_I("input", "pad raw: mask=0x%x (unmapped 0x%x) pads=%zu mapped=0x%llx sticks %d,%d %d,%d",
                        raw_buttons, raw_unmapped, nxrt::input::gamepad_count(), static_cast<unsigned long long>(pb), px, py, prx, pry);
        }
    }
    // XC1DE_PAD_SWAP=1: diagnostic. Map the four face buttons onto the four direction bits, so "pressing A moves the cursor up"
    // tells a pad that never arrives apart from a guest that ignores bits 0..3 (HANDOVER 86.12).
    // XC1DE_PAD_ALL=1: diagnostic. Any face button also sets EVERY button bit 0..15, so one press tells "the guest's confirm bit is
    // somewhere in 0..15" apart from "the guest never looks at this field" (HANDOVER 86.13).
    static const bool pad_all = std::getenv("XC1DE_PAD_ALL") != nullptr;
    if (pad_all && (pb & (btn(kBtnA) | btn(kBtnB) | btn(kBtnX) | btn(kBtnY)))) pb |= 0xffffffull;   // 0..23: buttons and stick directions
    static const bool pad_swap = std::getenv("XC1DE_PAD_SWAP") != nullptr;
    if (pad_swap) {
        const uint64_t face = pb & (btn(kBtnA) | btn(kBtnB) | btn(kBtnX) | btn(kBtnY));
        if (face & btn(kBtnA)) pb |= btn(kBtnUp);
        if (face & btn(kBtnB)) pb |= btn(kBtnDown);
        if (face & btn(kBtnX)) pb |= btn(kBtnLeft);
        if (face & btn(kBtnY)) pb |= btn(kBtnRight);
    }
    // [prompts] style = auto follows the device used last. The play layer tracks that from its own frame hook, which this game does not
    // have, so it would stay "keyboard" for the whole session once a key had been pressed; report it from here instead.
    {
        static int last = -1;
        const bool pad_now = (pb != 0) || px != 0 || py != 0 || prx != 0 || pry != 0;
        const bool kbm_now = (kb != 0) || mouse_moved;
        const int dev = pad_now ? 2 : (kbm_now ? 1 : last);
        if (dev >= 0 && dev != last) {
            last = dev;
            xc1de::prompts::note_last_device(dev);
        }
    }
    const uint64_t b_all = kb | pb;
    const int sx = kx ? kx : px, sy = ky ? ky : py, rx = klx ? klx : prx, ry = kly ? kly : pry;
    // Gamepad chord for the destination picker (conflict-free with the field controls and Minus+Plus F1 menu):
    //   ZL + R3 = open/close the picker (F4)
    static uint64_t nav_pad_prev = 0;
    static uint64_t nav_pad_mask = 0;
    {
        const uint64_t chord_f4 = btn(kBtnZL) | btn(kBtnStickR);
        const uint64_t fresh_pb = pb & ~nav_pad_prev;
        if ((pb & chord_f4) == chord_f4 && (fresh_pb & chord_f4)) {
            nxrt::play::toggle_picker();
            nav_pad_mask |= chord_f4;
        }
        nav_pad_mask &= pb;
        nav_pad_prev = pb;
    }
    const uint64_t menu_mask = nxrt::play::note_external_pad(b_all, sx, sy, rx, ry) | nav_pad_mask;
    if (menu_blocked) return;
    const uint64_t b = b_all & ~menu_mask;
    if (!b && !sx && !sy && !rx && !ry) return;
    // player 1 and the handheld entry the service also fills (XC1DE asks for both)
    for (uint32_t slot : {0u, 9u}) {
        NpadInput &p = out.npad[slot];
        p.buttons |= b;
        if (sx || sy) { p.left.x = sx; p.left.y = sy; }
        if (rx || ry) { p.right.x = rx; p.right.y = ry; }
    }
}


// ---- replay routes ---------------------------------------------------------------------------------------
// A route is the input of one run written down: XC1DE_ROUTE_OUT=<file> records what the game saw (one line per change,
// milliseconds since the recorder started), XC1DE_ROUTE=<file> plays it back. Comparing two builds needs the same scene,
// and the same buttons at the same milliseconds is what gets there: two runs of the same XC1DE_PRESS script landed 4100
// and 736 draws/frame apart on 2026-11-20 (HANDOVER 228).
//
//   +1200 A            press A at 1.2 s
//   -1450 A            release A at 1.45 s
//   L3000 0 32767      left stick to (0, 32767) at 3.0 s, held until the next L/R line
namespace route {
struct Bit { const char *name; uint64_t bit; };
const Bit kBits[] = {{"A", nxrt::hid::btn(nxrt::hid::kBtnA)},     {"B", nxrt::hid::btn(nxrt::hid::kBtnB)},
                     {"X", nxrt::hid::btn(nxrt::hid::kBtnX)},     {"Y", nxrt::hid::btn(nxrt::hid::kBtnY)},
                     {"PLUS", nxrt::hid::btn(nxrt::hid::kBtnPlus)}, {"MINUS", nxrt::hid::btn(nxrt::hid::kBtnMinus)},
                     {"L", nxrt::hid::btn(nxrt::hid::kBtnL)},     {"R", nxrt::hid::btn(nxrt::hid::kBtnR)},
                     {"ZL", nxrt::hid::btn(nxrt::hid::kBtnZL)},   {"ZR", nxrt::hid::btn(nxrt::hid::kBtnZR)},
                     {"DPD", nxrt::hid::btn(nxrt::hid::kBtnDown)}, {"DPU", nxrt::hid::btn(nxrt::hid::kBtnUp)},
                     {"DPL", nxrt::hid::btn(nxrt::hid::kBtnLeft)}, {"DPR", nxrt::hid::btn(nxrt::hid::kBtnRight)}};
struct Rec {
    std::mutex mu;
    FILE *f = nullptr;
    bool init = false;
    std::chrono::steady_clock::time_point t0;
    uint64_t btn = 0;
    int32_t lx = 0, ly = 0, rx = 0, ry = 0;
};
Rec &rec() {
    static Rec r;
    return r;
}
// One origin for recording and playback, set when the input source goes live in main: the hid service only samples
// the source once the game asks for input (about 6 s in), so a recorder that started its own clock at the first
// sample wrote +880 for a press scheduled at 7 s, and a playback that started at its thread's start fired 6 s early.
std::chrono::steady_clock::time_point g_route_t0;
long long ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}
struct Ev { long long ms = 0; char kind = 'B'; bool down = false; uint64_t bit = 0; int32_t x = 0, y = 0; };
}  // namespace route

void route_record(const nxrt::hid::InputSnapshot &s) {
    static const char *path = [] {
        const char *p = std::getenv("XC1DE_ROUTE_OUT");
        return (p && *p) ? p : nullptr;
    }();
    if (!path) return;
    route::Rec &r = route::rec();
    std::lock_guard<std::mutex> lk(r.mu);
    const uint64_t buttons = s.npad[0].buttons;
    const int32_t lx = s.npad[0].left.x, ly = s.npad[0].left.y, rx = s.npad[0].right.x, ry = s.npad[0].right.y;
    if (!r.init) {
        r.init = true;
        r.t0 = std::chrono::steady_clock::now();
        r.f = std::fopen(path, "wb");
        if (r.f) std::fprintf(r.f, "# xc1de route v1, recorded by XC1DE_ROUTE_OUT; play it with XC1DE_ROUTE\n");
        r.btn = buttons;
        r.lx = lx; r.ly = ly; r.rx = rx; r.ry = ry;
        return;
    }
    if (!r.f) return;
    const long long ms = route::ms_since(route::g_route_t0);
    for (const route::Bit &b : route::kBits)
        if ((buttons ^ r.btn) & b.bit) std::fprintf(r.f, "%c%lld %s\n", (buttons & b.bit) ? '+' : '-', ms, b.name);
    r.btn = buttons;
    if (lx != r.lx || ly != r.ly) { std::fprintf(r.f, "L%lld %d %d\n", ms, lx, ly); r.lx = lx; r.ly = ly; }
    if (rx != r.rx || ry != r.ry) { std::fprintf(r.f, "R%lld %d %d\n", ms, rx, ry); r.rx = rx; r.ry = ry; }
    std::fflush(r.f);   // a route whose run ends with the window closed still has its tail on disk
}

// Reads the file and drives the source on its own thread. Unknown lines are skipped (a route is data, not a program).
static void route_start(const std::shared_ptr<nxrt::hid::ManualInputSource> &src, const char *path) {
    FILE *f = std::fopen(path, "rb");
    if (!f) {
        std::fprintf(stderr, "route: cannot open %s\n", path);
        return;
    }
    std::vector<route::Ev> evs;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#' || *p == '\r' || *p == '\n') continue;
        route::Ev e;
        if (*p == '+' || *p == '-') {          // a button edge
            e.down = *p == '+';
            char name[32] = {};
            if (std::sscanf(p + 1, "%lld %31s", &e.ms, name) != 2) continue;
            for (const route::Bit &b : route::kBits)
                if (!std::strcmp(b.name, name)) e.bit = b.bit;
            if (!e.bit) continue;
        } else if (*p == 'L' || *p == 'R') {   // a stick position
            e.kind = *p;
            if (std::sscanf(p + 1, "%lld %d %d", &e.ms, &e.x, &e.y) != 3) continue;
        } else {
            continue;
        }
        evs.push_back(e);
    }
    std::fclose(f);
    long long delay = 0;
    if (const char *d = std::getenv("XC1DE_ROUTE_DELAY")) delay = std::atoll(d);
    std::fprintf(stderr, "route: %zu events from %s, starting at +%lld ms\n", evs.size(), path, delay);
    std::thread([src, evs, delay] {
        const auto start = route::g_route_t0;
        for (const route::Ev &e : evs) {
            std::this_thread::sleep_until(start + std::chrono::milliseconds(delay + e.ms));
            if (e.kind == 'B') {
                if (e.down) src->press(0, e.bit);
                else src->release(0, e.bit);
            } else {
                src->stick(0, e.kind == 'R', e.x, e.y);
            }
        }
    }).detach();
}

}  // namespace


static int32_t g_boot_win_w = 0;
static int32_t g_boot_win_h = 0;

// [xc1de] native_res > 0, or a window outside 16:9 with [xc1de] ultrawide not off, used to select the XC2 port's in-engine
// resolution override, so the runtime keeps the NVN attachments at 1.0x (game_handles_render_quality). That override hooked XC2's
// main and never ran here; the claim is kept unchanged here (the F1 page still writes both keys).
static bool xc1de_render_mode_claimed() {
    static const bool claimed = [] {
        if (nxrt::config_get_int("xc1de", "native_res", 0) > 0) return true;
        const std::string uw = nxrt::config_get_str("xc1de", "ultrawide", "auto");
        const bool uw_off = (uw == "off" || uw == "0" || uw == "false" || uw == "OFF" || uw == "FALSE");
        if (uw_off || g_boot_win_w < 1280 || g_boot_win_h < 720) return false;
        const double asp = static_cast<double>(g_boot_win_w) / static_cast<double>(g_boot_win_h);
        return asp > 1.85 || asp < 1.72;
    }();
    return claimed;
}

// The release split (upstream's fefw_rt.dll / fefw_stub.cpp): the runtime and this boot code live in a DLL and
// the player's exe only hands it the process. Built with XC1DE_RT_DLL the entry is exported under a C name so the
// stub can find it; without the define this is still the exe entry it always was.
static bool run_shader_prepare(bool interactive, bool force, const std::string& programs_file, bool* cancelled = nullptr) {
    if (cancelled) *cancelled = false;
    nxrt::nvn::ShaderPrepareOptions o;
    o.programs_file = programs_file;
    o.only_if_needed = !force;
    o.force = force;

    std::atomic<uint64_t> done{0}, total{0};
    std::atomic<bool> stop{false}, finished{false};
    std::mutex mu;
    std::condition_variable cv;
    bool ok = false;
    nxrt::nvn::ShaderPrepareResult res;

    auto run_body = [&] {
        std::atomic<uint64_t> next_log{1000};
        o.progress = [&](uint64_t d, uint64_t t) -> bool {
            done.store(d, std::memory_order_relaxed);
            total.store(t, std::memory_order_relaxed);
            nxrt::diag_progress();
            uint64_t m = next_log.load(std::memory_order_relaxed);
            if ((d >= m || (t > 0 && d == t)) && next_log.compare_exchange_strong(m, d + 1000, std::memory_order_relaxed)) {
                NXLOG_I("xc1de", "shader prepare: %llu / %llu programs", static_cast<unsigned long long>(d),
                        static_cast<unsigned long long>(t));
                if (!interactive) {
                    std::fprintf(stderr, "shader prepare: %llu / %llu\n", static_cast<unsigned long long>(d),
                                 static_cast<unsigned long long>(t));
                }
            }
            return !stop.load(std::memory_order_relaxed);
        };
        ok = nxrt::nvn::prepare_shaders(o, &res);
        {
            std::lock_guard<std::mutex> lk(mu);
            finished.store(true, std::memory_order_release);
        }
        cv.notify_all();
    };

    if (!interactive) {
        run_body();
    } else {
        std::thread worker(run_body);
        uint64_t shown_done = ~0ull;
        bool title_changed = false;
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait_for(lk, std::chrono::milliseconds(5), [&] { return finished.load(std::memory_order_acquire); });
        }
        while (!finished.load(std::memory_order_acquire)) {
            nxrt::diag_progress();
            nxrt::platform::pump_events(false, 0);
            if (nxrt::platform::quit_requested()) stop.store(true, std::memory_order_relaxed);
            const uint64_t d = done.load(std::memory_order_relaxed);
            const uint64_t t = total.load(std::memory_order_relaxed);
            if (t > 0 && d != shown_done) {
                shown_done = d;
                title_changed = true;
                char buf[160];
                const int pct = static_cast<int>(d * 100 / t);
                std::snprintf(buf, sizeof buf, "%s - Preparing Shaders %d%% (%llu / %llu)", nxrt::game::info().title, pct,
                              static_cast<unsigned long long>(d), static_cast<unsigned long long>(t));
                nxrt::platform::set_window_title(buf);
            }
            std::unique_lock<std::mutex> lk(mu);
            cv.wait_for(lk, std::chrono::milliseconds(100), [&] { return finished.load(std::memory_order_acquire); });
        }
        worker.join();
        if (title_changed) nxrt::platform::set_window_title(nxrt::game::info().title);
    }

    if (cancelled) *cancelled = res.cancelled;
    if (!ok) {
        if (interactive && res.error.rfind("cannot open ", 0) == 0) {
            NXLOG_I("xc1de", "shader prepare: skipped (%s)", res.error.c_str());
            return true;
        }
        NXLOG_W("xc1de", "shader prepare failed: %s", res.error.c_str());
        if (!interactive) std::fprintf(stderr, "shader prepare failed: %s\n", res.error.c_str());
        return false;
    }
    if (res.already_ready) {
        NXLOG_I("xc1de", "shader prepare: cache already up to date (%llu programs)",
                static_cast<unsigned long long>(res.programs));
        if (!interactive) {
            std::fprintf(stderr, "shader prepare: already ready (%llu programs)\n",
                         static_cast<unsigned long long>(res.programs));
        }
    } else {
        NXLOG_I("xc1de", "shader prepare: %s (%llu/%llu prepared, %llu parts, %.2f s)",
                res.cancelled ? "cancelled" : "done", static_cast<unsigned long long>(res.prepared),
                static_cast<unsigned long long>(res.programs), static_cast<unsigned long long>(res.parts), res.seconds);
        if (!interactive) {
            std::fprintf(stderr, "shader prepare: %llu/%llu prepared, %llu missing, %llu failed, %llu parts in %.2f s\n",
                         static_cast<unsigned long long>(res.prepared), static_cast<unsigned long long>(res.programs),
                         static_cast<unsigned long long>(res.missing_shaders), static_cast<unsigned long long>(res.failed),
                         static_cast<unsigned long long>(res.parts), res.seconds);
        }
    }
    return !res.cancelled && res.failed == 0;
}

#ifdef XC1DE_RT_DLL
// The exe half (xc1de_stub.cpp) carries the lifted game code and this DLL carries the runtime, so a pair from two builds
// crashes inside the guest with a break and no explanation (issue #71: a v0.2.7-10-g8105737-dirty exe beside a newer
// xc1de_rt.dll). Both are compiled with the same XC1DE_BUILD_STAMP, so the stub can compare them exactly and refuse.
extern "C" __declspec(dllexport) const char* xc1de_rt_build_stamp() { return XC1DE_BUILD_STAMP; }

extern "C" __declspec(dllexport) int xc1de_rt_main(int argc, char **argv) {
#else
int main(int argc, char **argv) {
#endif
    std::string exefs;
    std::string link = "host";
    std::string entry_mode = "rtld";
    std::string programs_file;
    bool prepare_only = false;
    bool force_prepare = false;
    uint64_t addr_override = 0;
    const char *logp = "xc1de_boot.log";
    for (int i = 1; i < argc; i++) {
        auto arg = [&](const char *n) { return !std::strcmp(argv[i], n) && i + 1 < argc; };
        if (arg("--exefs")) exefs = argv[++i];
        else if (arg("--link")) link = argv[++i];
        else if (arg("--log")) logp = argv[++i];
        else if (arg("--gfx")) ++i;   // parsed again below (window | headless)
        else if (arg("--entry")) entry_mode = argv[++i];
        else if (arg("--addr")) addr_override = std::strtoull(argv[++i], nullptr, 0);
        else if (!std::strcmp(argv[i], "--prepare-shaders")) prepare_only = true;
        else if (!std::strcmp(argv[i], "--force-prepare")) force_prepare = true;
        else if (arg("--programs")) programs_file = argv[++i];
        else die("usage: xc1de_boot --exefs DIR [--link host|rtld] [--gfx window|headless] [--prepare-shaders] [--log FILE]");
    }
    if (!prepare_only && exefs.empty()) die("--exefs is required: point it at the ExeFS you dumped from your own copy");
    if (!exefs.empty() && exefs.back() == '\\') exefs.pop_back();

    // The game boundary: the core facts plus the factory bindings above, so play mode's binding engine has something to
    // apply. Before nxrt::init reads the title facts.
    nxrt::game::set_current(&xc1de_game_info());

    nxrt::InitOptions opt;
    opt.log_path = logp;
    if (!nxrt::init(opt)) die("runtime start-up failed (address-space layout)");
    // [nvn] defaults and launch diagnostics, whichever build of main this is. Before the NVN back end and the shader prepare:
    // some [nvn] keys are read once into function statics there (early_fragment_tests in create_module, mirror_capture_on).
    apply_launch_defaults();
    // Load play settings BEFORE creating the window, Vulkan device/renderer and NVN back end (nxrt/play.h start-up order),
    // so controls.ini's HDR, low latency, keep_aspect, ASTC quality and windowed size all take effect at boot.
    nxrt::play::load();
    const nxrt::play::DisplayConfig play_disp = nxrt::play::display();
    // ---- graphics: window (default) or headless; the NVN back end replays the game's command lists on Vulkan ----
    const char* gfxmode = "window";
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], "--gfx") && i + 1 < argc) gfxmode = argv[++i];
    const bool headless = prepare_only || !std::strcmp(gfxmode, "headless");
    std::unique_ptr<nxrt::gfx::Device> gfx_device;
    std::unique_ptr<nxrt::gfx::Renderer> gfx_renderer;
    nxrt::nvn::install();
    bool start_borderless = false;
    bool start_exclusive = false;
    if (!headless) {
        nxrt::platform::init();
        nxrt::platform::WindowDesc wd;
        wd.title = nxrt::game::info().title;
        start_borderless = (play_disp.window_mode == "borderless");
        start_exclusive = (play_disp.window_mode == "exclusive");
        const bool start_fullscreen = start_borderless || start_exclusive;
        int win_w = static_cast<int>(nxrt::config_get_int("gfx", "window_width", 0));
        int win_h = static_cast<int>(nxrt::config_get_int("gfx", "window_height", 0));
        const char* size_src = "[gfx] window_width/height";
        if (!start_fullscreen && (win_w <= 0 || win_h <= 0) && play_disp.width >= 320 && play_disp.height >= 240) {
            win_w = play_disp.width;
            win_h = play_disp.height;
            size_src = "controls.ini";
        }
        if (start_fullscreen || win_w <= 0 || win_h <= 0) {
            win_w = ::GetSystemMetrics(SM_CXSCREEN);
            win_h = ::GetSystemMetrics(SM_CYSCREEN);
            if (win_w < 320 || win_h < 240) { win_w = 1280; win_h = 720; }   // no desktop mode to ask (session 0)
            // Cap default windowed size at 1440p preserving aspect ratio so 4K desktops stay sharp without blowing VRAM at first boot.
            if (!start_fullscreen && win_h > 1440) {
                win_w = (std::max)(320, static_cast<int>(static_cast<long long>(win_w) * 1440 / win_h));
                win_h = 1440;
            }
            size_src = "auto display";
        }
        wd.width = win_w;
        wd.height = win_h;
        g_boot_win_w = win_w;
        g_boot_win_h = win_h;
        NXLOG_I("boot", "window %dx%d (%s, %s)", win_w, win_h, play_disp.window_mode.c_str(), size_src);
        if (!nxrt::platform::create_window(wd)) die("cannot create the window");
        // Paint the window background black immediately and apply a custom local .ico (if present) for the
        // taskbar, Alt+Tab switcher and title bar before entering fullscreen and creating the swapchain.
        if (HWND hwnd = static_cast<HWND>(nxrt::platform::native_hwnd())) {
            ::SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(::GetStockObject(BLACK_BRUSH)));
            const int big_cx = ::GetSystemMetrics(SM_CXICON);
            const int big_cy = ::GetSystemMetrics(SM_CYICON);
            const int sm_cx = ::GetSystemMetrics(SM_CXSMICON);
            const int sm_cy = ::GetSystemMetrics(SM_CYSMICON);
            HINSTANCE hInst = ::GetModuleHandleW(nullptr);
            HICON hBig = static_cast<HICON>(::LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, big_cx, big_cy, LR_DEFAULTCOLOR));
            HICON hSm = static_cast<HICON>(::LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, sm_cx, sm_cy, LR_DEFAULTCOLOR));
            std::string icon_src = (hBig || hSm) ? "embedded PE resource #1" : "";
            if (!hBig && !hSm) {
                static const char* kIconNames[] = {"xc1de_icon.ico", "mythra_ns2_301.ico", "mythra_icon.ico"};
                char exe_path[MAX_PATH] = {};
                std::string exe_dir;
                if (::GetModuleFileNameA(nullptr, exe_path, MAX_PATH) > 0) {
                    exe_dir = exe_path;
                    const size_t sl = exe_dir.find_last_of("\\/");
                    if (sl != std::string::npos) exe_dir.resize(sl + 1);
                    else exe_dir.clear();
                }
                for (const char* nm : kIconNames) {
                    if (file_exists(nm)) { icon_src = nm; break; }
                    if (!exe_dir.empty() && file_exists(exe_dir + nm)) { icon_src = exe_dir + nm; break; }
                }
                if (!icon_src.empty()) {
                    hBig = static_cast<HICON>(::LoadImageA(nullptr, icon_src.c_str(), IMAGE_ICON, big_cx, big_cy, LR_LOADFROMFILE));
                    hSm = static_cast<HICON>(::LoadImageA(nullptr, icon_src.c_str(), IMAGE_ICON, sm_cx, sm_cy, LR_LOADFROMFILE));
                }
            }
            if (hBig) {
                ::SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hBig));
                ::SetClassLongPtrW(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(hBig));
            }
            if (hSm) {
                ::SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSm));
                ::SetClassLongPtrW(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(hSm));
            }
            if (!icon_src.empty()) {
                NXLOG_I("boot", "window icon loaded from %s", icon_src.c_str());
            }
            if (HDC hdc = ::GetDC(hwnd)) {
                RECT rc{};
                ::GetClientRect(hwnd, &rc);
                ::FillRect(hdc, &rc, static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH)));
                ::ReleaseDC(hwnd, hdc);
            }
        }
    } else {
        const int hw = static_cast<int>(nxrt::config_get_int("gfx", "window_width", 0));
        const int hh = static_cast<int>(nxrt::config_get_int("gfx", "window_height", 0));
        if (hw >= 1280 && hh >= 720) {
            g_boot_win_w = hw;
            g_boot_win_h = hh;
        }
    }
    {
        std::string err;
        nxrt::gfx::DeviceDesc dd;
        dd.headless = headless ? 1 : 0;
        gfx_device = nxrt::gfx::Device::create(dd, &err);
        if (!gfx_device) die("graphics device: %s", err.c_str());
        nxrt::gfx::RendererDesc rd;
        rd.headless_width = 1280; rd.headless_height = 720;
        gfx_renderer = nxrt::gfx::Renderer::create(*gfx_device, rd, &err);
        if (!gfx_renderer) die("renderer: %s", err.c_str());
        // Enter borderless/exclusive fullscreen only after the Vulkan device and initial swapchain exist so Windows
        // display/driver hooks cannot deadlock on an un-pumped borderless HWND before Vulkan enumeration (issue #18).
        if (!headless) {
            if (start_borderless) nxrt::platform::set_fullscreen(nxrt::platform::FullscreenMode::Borderless);
            else if (start_exclusive) nxrt::platform::set_fullscreen(nxrt::platform::FullscreenMode::Exclusive);
        }
        g_renderer = gfx_renderer.get();   // the F12 hotkey writes the next presented frame through it
        // Use play mode's shared FrameLimiter so the F1 overlay, corner FPS counter, present-mode switches and
        // the frame-rate code all observe the same presented frames.
        nxrt::FrameLimiter *frame_limiter = nxrt::play::limiter();
        if (xc1de_render_mode_claimed() && !nxrt::config_has("gfx", "render_scale") && !nxrt::config_has("gfx", "output_scale")) {
            nxrt::gfx::tuning().game_handles_render_quality.store(true, std::memory_order_relaxed);
        }
        nxrt::nvn::BackendDesc bd;
        bd.device = gfx_device.get();
        bd.renderer = gfx_renderer.get();
        bd.limiter = frame_limiter;
        bd.keep_aspect = play_disp.keep_aspect;
        if (!nxrt::nvn::install_backend(bd)) die("NVN back end failed to start (see the log)");
        if (prepare_only) {
            const bool ok = run_shader_prepare(false, force_prepare, programs_file);
            nxrt::nvn::shutdown_backend();
            gfx_renderer.reset();
            gfx_device.reset();
            nxrt::shutdown();
            return ok ? 0 : 1;
        }
        if (!headless && nxrt::config_get_bool("nvn", "auto_prepare", true)) {
            bool prep_cancelled = false;
            run_shader_prepare(true, force_prepare, programs_file, &prep_cancelled);
            if (prep_cancelled || nxrt::platform::quit_requested()) {
                nxrt::nvn::shutdown_backend();
                gfx_renderer.reset();
                gfx_device.reset();
                if (!headless) nxrt::platform::shutdown();
                nxrt::shutdown();
                return 0;
            }
        }
        nxrt::play::StartOptions po;
        po.device = gfx_device.get();
        po.renderer = gfx_renderer.get();
        po.window = !headless;
        po.overlay = !headless;
        nxrt::play::start(po);
        if (!headless) {
            xc1de::prompts::set_main_base(kMainBase);
            xc1de::voice::init(kMainBase);
            nxrt::play::set_hud_callback([](const nxrt::gfx::HudCanvas& c) {
                xc1de::voice::draw(c);
                xc1de::prompts::tick();
            });
        }
    }
    // Input: the hid service reads this source every 5 ms. It is live (keyboard + first gamepad, see LiveInput above)
    // and carries the scripted XC1DE_PRESS presses on top, so a run can be driven by a script, by a human, or both.
    // Must be set after play::start, which installs its own source.
    auto input_src = std::make_shared<LiveInput>();
    {
        nxrt::hid::InputSnapshot snap{};
        snap.npad[0].connected = true;
        snap.npad[0].style = nxrt::hid::NpadStyle::FullKey;
        snap.npad[9].connected = true;                     // handheld slot: keep it a valid pad too
        snap.npad[9].style = nxrt::hid::NpadStyle::Handheld;
        input_src->set(snap);
        route::g_route_t0 = std::chrono::steady_clock::now();   // the origin XC1DE_ROUTE_OUT and XC1DE_ROUTE share
        nxrt::hid::set_input_source(input_src);
        std::fprintf(stderr,
                     "input: live keyboard/gamepad on (WASD or arrows = move, IJKL = camera, Space/Enter = A, "
                     "Backspace/Esc = B, U = X, O = Y, Q = L, E = R, 1/2 = ZL/ZR, Tab or + = PLUS, - = MINUS, "
                     "Shift/Ctrl = stick clicks, F12 = screenshot into shots_manual\\\\); XC1DE_NO_INPUT=1 turns it off\n");
    }
    if (const char* press = std::getenv("XC1DE_PRESS")) {
        std::shared_ptr<nxrt::hid::ManualInputSource> src = input_src;   // presses land in the live source too
        std::thread([src, spec = std::string(press)] {
            // A button press at <t> is held 120 ms. A stick deflection (RSU/RSD/RSL/RSR/LSU/...) takes "<t>+<seconds>": held that
            // long and then centred. Without a window focus nothing can be driven by the keyboard, so this is how a run tilts the
            // camera on its own (a bug that only shows at a camera angle has to be reproducible in a scripted run).
            struct Ev { uint64_t at_ms; uint64_t btn; int stick; int32_t x, y; double hold_ms; };
            std::vector<Ev> evs;
            size_t i = 0;
            while (i < spec.size()) {
                size_t j = spec.find_first_of(",; ", i);
                if (j == std::string::npos) j = spec.size();
                std::string item = spec.substr(i, j - i);
                i = j + 1;
                if (item.empty()) continue;
                const size_t at = item.find_first_of("@#");
                if (at == std::string::npos) continue;
                const std::string name = item.substr(0, at);
                const double when = std::atof(item.c_str() + at + 1);
                double hold = 0.12;
                if (const size_t plus = item.find('+', at); plus != std::string::npos) hold = std::atof(item.c_str() + plus + 1);
                const uint64_t ms = static_cast<uint64_t>(when * (item[at] == '@' ? 1000.0 : 16.0));
                uint64_t bit = ~0ull;
                int stick = -1;
                int32_t sx = 0, sy = 0;
                if (name == "RSU") { stick = 1; sy = 32767; }
                else if (name == "RSD") { stick = 1; sy = -32767; }
                else if (name == "RSL") { stick = 1; sx = -32767; }
                else if (name == "RSR") { stick = 1; sx = 32767; }
                else if (name == "LSU") { stick = 0; sy = 32767; }
                else if (name == "LSD") { stick = 0; sy = -32767; }
                else if (name == "LSL") { stick = 0; sx = -32767; }
                else if (name == "LSR") { stick = 0; sx = 32767; }
                else if (name == "A") bit = nxrt::hid::btn(nxrt::hid::kBtnA);
                else if (name == "B") bit = nxrt::hid::btn(nxrt::hid::kBtnB);
                else if (name == "X") bit = nxrt::hid::btn(nxrt::hid::kBtnX);
                else if (name == "Y") bit = nxrt::hid::btn(nxrt::hid::kBtnY);
                else if (name == "PLUS") bit = nxrt::hid::btn(nxrt::hid::kBtnPlus);
                else if (name == "MINUS") bit = nxrt::hid::btn(nxrt::hid::kBtnMinus);
                else if (name == "L") bit = nxrt::hid::btn(nxrt::hid::kBtnL);
                else if (name == "R") bit = nxrt::hid::btn(nxrt::hid::kBtnR);
                else if (name == "ZL") bit = nxrt::hid::btn(nxrt::hid::kBtnZL);
                else if (name == "ZR") bit = nxrt::hid::btn(nxrt::hid::kBtnZR);
                else if (name == "DPD") bit = nxrt::hid::btn(nxrt::hid::kBtnDown);
                else if (name == "DPU") bit = nxrt::hid::btn(nxrt::hid::kBtnUp);
                else if (name == "DPL") bit = nxrt::hid::btn(nxrt::hid::kBtnLeft);
                else if (name == "DPR") bit = nxrt::hid::btn(nxrt::hid::kBtnRight);
                if (bit != ~0ull) evs.push_back({ms, bit, -1, 0, 0, hold * 1000.0});
                else if (stick >= 0) evs.push_back({ms, 0, stick, sx, sy, hold * 1000.0});
            }
            std::sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.at_ms < b.at_ms; });
            const auto start = std::chrono::steady_clock::now();
            for (const Ev& e : evs) {
                std::this_thread::sleep_until(start + std::chrono::milliseconds(e.at_ms));
                if (e.stick < 0) {
                    src->press(0, e.btn);
                    std::this_thread::sleep_for(std::chrono::milliseconds(120));
                    src->release(0, e.btn);
                    std::fprintf(stderr, "input: pressed button 0x%llx at %llu ms\n", (unsigned long long)e.btn,
                                 (unsigned long long)e.at_ms);
                } else {
                    src->stick(0, e.stick == 1, e.x, e.y);
                    std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(e.hold_ms)));
                    src->stick(0, e.stick == 1, 0, 0);
                    std::fprintf(stderr, "input: %s stick (%d,%d) held %.0f ms at %llu ms\n", e.stick == 1 ? "right" : "left",
                                 e.x, e.y, e.hold_ms, (unsigned long long)e.at_ms);
                }
            }
        }).detach();
        std::fprintf(stderr, "scripted input armed: %s\n", press);
    }
    if (const char *route = std::getenv("XC1DE_ROUTE")) {   // a recorded run replayed (see "replay routes" above)
        std::shared_ptr<nxrt::hid::ManualInputSource> src = input_src;
        route_start(src, route);
    }
    nxrt::config_set("boot", "link", link.c_str());
    // The guest rtld relocates the images itself; when we skip it (host link + direct entry) the host's relocation must stay.
    nxrt::config_set("boot", "guest_relinks", (link == "host" && entry_mode == "rtld" && !addr_override) ? "1" : "0");
    nxrt::config_set("process", "program_id", "0x0100FF500E34A000");
    // The "Switch 2 Edition" runs the Switch 1 graphics stack (NVN 3.5.0, Maxwell shaders), so its GPU memory
    // keeps Tegra X1 GOB order: with the Switch 2 order every block-linear texture is scrambled (the 16^3 colour
    // LUT came out green and turned the whole scene cyan - HANDOVER section 15).
    nxrt::config_set("nvn", "gob_switch1", "1");
    // Pacing. The game steps its logic 30 times a second but presents as fast as the host runs (48.9 fps here), so an animated layer
    // (the cloud sea) is sampled at 30 Hz and shown at 48.9 Hz: the cadence never divides, and the eye reads that as judder. The
    // console paces such a title by its present interval; XC1DE never asks for one, so [nvn] present_interval_hz supplies the rate and
    // the frame limiter (above) holds it. NXRT_NVN_PRESENT_INTERVAL_HZ=0 turns pacing off, =60 asks for 60.
    if (!nxrt::config_has("nvn", "present_interval_hz")) nxrt::config_set("nvn", "present_interval_hz", "30");
    // [system] language. Monolith dev_setting refuses the zh-Hans the host reports, so a language left to the host (empty or
    // "auto", which falls to controls.ini and then Windows) becomes American English. A language named in nxrt.ini or by
    // NXRT_SYSTEM_LANGUAGE stays: the launcher hands nxrt.ini's over as the env value, and a game started without the launcher
    // honours the ini too (a translation that reads another language's files needs it).
    {
        std::string lang = nxrt::config_get_str("system", "language", "");
        lang.erase(0, lang.find_first_not_of(" \t"));
        lang.erase(lang.find_last_not_of(" \t") + 1);
        for (char& ch : lang) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (lang.empty() || lang == "auto") nxrt::config_set("system", "language", "AmericanEnglish");
    }
    // The game's own languages (an older launch.env listed American English, which crashes the Event Theater); env wins over config_set.
    _putenv_s("NXRT_TITLE_SUPPORTED_LANGUAGES", "Japanese,BritishEnglish,French,German,Italian,Spanish,Chinese,Taiwanese,Korean,SimplifiedChinese,TraditionalChinese");
    nxrt::config_set("system", "region", "USA");
    // F11 (see LiveInput) traces the next frame; with this default the trace also writes every sampled texture's prepared
    // bytes next to the render target dumps (texdump_f11\t<id>.bin/.txt/.raw), so a hands-on bug report carries its own
    // textures. NXRT_NVN_TRACE_DUMP_TEX overrides the folder; "off" / "-" / an empty value turns the texture dump off (a multi-frame
    // trace would otherwise write tens of thousands of images).
    if (const char *dump_env = std::getenv("NXRT_NVN_TRACE_DUMP_TEX")) {
        const bool off = !*dump_env || !std::strcmp(dump_env, "off") || !std::strcmp(dump_env, "-");
        if (off) nxrt::config_set("nvn", "trace_dump_tex", "");
    } else {
        nxrt::config_set("nvn", "trace_dump_tex", "texdump_f11");
    }

    // 1+2. map and register
    for (const ModEntry &g : module_table()) {
        const std::string path = exefs + "\\" + g.file;
        if (!file_exists(path)) die("module file not found: %s", path.c_str());
        nxrt::LoadOptions lo;
        lo.name = g.file;
        lo.base = g.nx->base;
        std::string err;
        nxrt::Module *m = nxrt::module_load_nso_file(path.c_str(), lo, &err);
        if (!m) die("cannot load %s: %s", path.c_str(), err.c_str());
        if (m->base() != g.nx->base) die("module %s mapped at 0x%llx, lifted for 0x%llx", g.file,
                                         static_cast<unsigned long long>(m->base()), static_cast<unsigned long long>(g.nx->base));
        const nxrt::RegResult r = nxrt::nxmodule_register(m, g.nx, *g.abi);
        if (!r.ok()) die("lifted module %s refused: %s", g.file, r.message.c_str());
        NXLOG_I("boot", "module %s at 0x%llx", g.file, static_cast<unsigned long long>(m->base()));
    }

    // In the DLL build the lifted modules come from the exe, so ask the table rather than naming nxmod_*.
    const auto module_base = [&](const char *name) -> uint64_t {
        for (const ModEntry &g : module_table())
            if (!std::strcmp(g.file, name)) return g.nx->base;
        die("the module table handed to the runtime has no %s", name);
    };
    (void)module_base("main");   // the table must hold main (it dies otherwise); nothing here hooks main any more
    g_sdk_base = module_base("sdk");
    g_rtld_base = module_base("rtld");


    // XC1DE_301_BOOTPARAM=1 (HANDOVER 89): the retail 3.0.1 sdk keeps the main thread's handle in a boot parameter block. Its
    // thread manager ctor (sdk+0x170030, an entry site in build\sites-sdk.txt) reads *(*(sdk+0xe75408)) as that handle, and the
    // block's first word is 0 on our loader path, so every handle comparison degenerates: GetThreadPriority(0)/GetThreadId(0)
    // fail, and once 0 is answered with the calling thread,
    // nn::os::detail::InternalCriticalSectionImplByHorizon::IsLockedByCurrentThread() says "locked by me" and
    // nn::diag::detail::AbortImpl runs (measured: the abort predicate resolves through import slot 0xe7cba0). Writing the handle
    // main_thread_adopt gave the main thread into the block before the ctor reads it makes both correct.
    if (std::getenv("XC1DE_301_BOOTPARAM")) {
        nxrt::hook_add_entry(g_sdk_base + 0x170030, [](Ctx*, uint64_t, void*) -> int {
            const uint64_t pptr = g_sdk_base + 0xe75408;
            uint64_t block = 0;
            if (nxrt::mem::is_mapped(pptr, 8))
                std::memcpy(&block, reinterpret_cast<const void*>(static_cast<uintptr_t>(pptr)), 8);
            if (block && nxrt::mem::is_mapped(block, 4)) {
                std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(block)), &g_main_handle, 4);
                static std::atomic<int> n{0};
                if (n.fetch_add(1) == 0)
                    NXLOG_W("boot", "3.0.1 boot parameter block 0x%llx: main thread handle 0x%x written",
                            static_cast<unsigned long long>(block), g_main_handle);
            }
            return 0;
        }, nullptr);
        NXLOG_W("boot", "3.0.1 boot parameter hook armed at sdk+0x170030 (XC1DE_301_BOOTPARAM)");
    }
    // XC1DE_301_VAMM=1 (HANDOVER 90): the retail sdk's virtual address memory manager is enabled (GetInfo(16)
    // SystemResourceSize is non-zero), but nothing in this ExeFS calls nn::os::detail::VammManager::InitializeIfEnabled: it is
    // exported for other modules and no module here imports it, so VammManager::AllocateAddressRegion (sdk+0x16dcc0) reads the
    // address-space allocator at manager+0x40 == null and the game ends up memsetting the null region it got back (host AV).
    // Call the initializer once, right before the first AllocateAddressRegion, with the manager that call was handed - what
    // nn::os::Initialize does on the console. The whole register context is put back afterwards.
    if (std::getenv("XC1DE_301_VAMM")) {
        nxrt::hook_add_entry(g_sdk_base + 0x16dcc0, [](Ctx* c, uint64_t, void*) -> int {
            const uint64_t mgr = c->x[0];
            uint64_t inited = 0;
            if (nxrt::mem::is_mapped(mgr + 0x40, 8))
                std::memcpy(&inited, reinterpret_cast<const void*>(static_cast<uintptr_t>(mgr + 0x40)), 8);
            {
                static std::atomic<int> n{0};
                if (n.fetch_add(1) < 4)
                    NXLOG_I("boot", "VammManager::AllocateAddressRegion(mgr 0x%llx, out 0x%llx, size 0x%llx), +0x40 = 0x%llx",
                            static_cast<unsigned long long>(mgr), static_cast<unsigned long long>(c->x[1]),
                            static_cast<unsigned long long>(c->x[2]), static_cast<unsigned long long>(inited));
            }
            if (!inited) {
                static std::atomic<int> n{0};
                const Ctx saved = *c;
                c->x[0] = mgr;
                nxrt::dispatch_call(c, g_sdk_base + 0x16daa0);
                *c = saved;
                uint64_t after = 0;
                if (nxrt::mem::is_mapped(mgr + 0x40, 8))
                    std::memcpy(&after, reinterpret_cast<const void*>(static_cast<uintptr_t>(mgr + 0x40)), 8);
                if (n.fetch_add(1) == 0)
                    NXLOG_W("boot", "VammManager 0x%llx: InitializeIfEnabled called, +0x40 0x%llx -> 0x%llx",
                            static_cast<unsigned long long>(mgr), static_cast<unsigned long long>(inited),
                            static_cast<unsigned long long>(after));
            }
            return 0;
        }, nullptr);
        NXLOG_W("boot", "VAMM init hook armed at sdk+0x16dcc0 (XC1DE_301_VAMM)");
    }
    // rtld 0x1470: flag-setting helper (writes 1 at rtld+0x3000, returns to its caller). Handled in the host.
    nxrt::hook_add_entry(g_rtld_base + 0x1470, [](Ctx*, uint64_t, void*) -> int {
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(g_rtld_base + 0x3000)) = 1;
        std::fprintf(stderr, "rtld: flag helper -> [rtld+0x3000] = 1\n");
        return 1;
    });
    // XC1DE_FS_TRACE=1: log the path (or mount name) the game hands to nn::fs. Bring-up aid for XC1 DE: the first abort there
    // is nn::fs::GetEntryType failing with 2-6905 (MountNameNotFound) and the runtime does not say which name. The sites are
    // in xc1de/sites/sites-sdk.txt; sdk offsets from the lift's guest-symbols.names.
    if (std::getenv("XC1DE_FS_TRACE")) {
        struct FsSite { uint64_t off; const char* what; int arg; };
        static const FsSite fs_sites[] = {
            {0xca1c0, "GetEntryType", 1}, {0xca680, "OpenFile", 1}, {0xca8c0, "OpenFile", 1}, {0xca9a0, "OpenDirectory", 1},
            {0x104cb0, "MountRom", 0}, {0x104e70, "MountRom", 0}, {0x105030, "MountRom", 0}, {0x1051a0, "MountRom", 0},
            {0xd9590, "MountContent", 0}, {0xd9800, "MountContent", 0}, {0xd9880, "MountContent", 0}, {0xd9900, "MountContent", 0},
            {0xd9400, "MountCode", 0}, {0x106750, "MountSaveData", 0}, {0x106890, "MountSaveData", 0},
            {0x106ea0, "MountCacheStorage", 0}, {0x106fd0, "MountCacheStorage", 0}, {0x107100, "MountCacheStorage", 0},
            {0x106d70, "MountTemporaryStorage", 0}, {0xd7e30, "MountApplicationPackage", 0},
            {0xffc60, "MountHost", 0}, {0x100280, "MountHost", 0},
        };
        for (const FsSite& fs : fs_sites) {
            nxrt::hook_add_entry(g_sdk_base + fs.off, [](Ctx* c, uint64_t, void* u) -> int {
                const FsSite* site = static_cast<const FsSite*>(u);
                const uint64_t p = c->x[site->arg];
                char buf[256] = {};
                if (nxrt::mem::is_mapped(p, 1)) {
                    for (size_t i = 0; i < sizeof buf - 1 && nxrt::mem::is_mapped(p + i, 1); i++) {
                        const char ch = *reinterpret_cast<const char*>(static_cast<uintptr_t>(p + i));
                        if (!ch) break;
                        buf[i] = (ch >= 32 && ch < 127) ? ch : '?';
                    }
                }
                NXLOG_I("fstrace", "nn::fs::%s(\"%s\")", site->what, buf);
                return 0;
            }, const_cast<FsSite*>(&fs));
        }
        NXLOG_W("boot", "nn::fs trace armed (XC1DE_FS_TRACE)");
    }
    // XC1DE_301_OPUS=1: the hardware Opus decoder replaced by the SDK's own software one (opus301.cpp, HANDOVER 90).
    if (std::getenv("XC1DE_301_OPUS")) xc1de_opus301_install();
    if (std::getenv("XC1DE_301_AUDIO")) xc1de_audio301_install();
    // The game reaches NVN only through `nvnBootstrapLoader` (an sdk export): force it to the host NVN shell.
    nxrt::module_override_symbol("nvnBootstrapLoader");
    if (const uint64_t def = nxrt::nxmodule_find_export("nvnBootstrapLoader"))
        if (nxrt::HleFn fn = nxrt::hle_lookup("nvnBootstrapLoader")) nxrt::fn_register(def, fn);

    // 3. link
    if (link == "host") {
        if (!nxrt::module_link_all()) die("linking the modules failed (see the log)");
    } else {
        nxrt::module_protect_all();
    }

    // 4. the guest main thread (main.npdm: 1 MiB, priority 44, core 0)
    const uint64_t stack = static_cast<uint64_t>(nxrt::config_get_int("boot", "main_stack_kb", 1024)) << 10;
    const uint32_t h = nxrt::kernel::main_thread_adopt(stack, "main");
    if (!h) die("cannot create the main thread");
    Ctx *ctx = nxrt::kernel::current_ctx();

    // 5. The console path enters rtld at 0x7700000000. --addr enters elsewhere (an experiment that skips rtld); the XC2 port's
    // --entry main / start used its nnMain and nn::init::Start, whose addresses are not XC1 DE's.
    if (entry_mode != "rtld" && !addr_override)
        die("--entry %s needs --addr: XC1 DE's nnMain is not known. Use the default rtld entry.", entry_mode.c_str());
    const uint64_t entry = addr_override ? addr_override : module_base("rtld");
    g_main_handle = h;   // the SDK boot-parameter hook (ThreadManagerImplByHorizon) needs it
    const uint64_t a0 = 0, a1 = 0, a2 = 0, a3 = 0;
    if (!nxrt::fn_lookup(entry)) die("the lifted module has no function at 0x%llx", (unsigned long long)entry);
    ctx->x[0] = a0;
    ctx->x[1] = a1;
    ctx->x[2] = a2;
    ctx->x[3] = a3;
    ctx->x[30] = 0;
    NXLOG_I("boot", "entering guest at 0x%llx (x1 = main thread handle 0x%x)", static_cast<unsigned long long>(entry), h);    nxrt::dispatch_call(ctx, entry);
    NXLOG_I("boot", "the entry function returned (x0 = 0x%llx)", static_cast<unsigned long long>(ctx->x[0]));
    nxrt::kernel::main_thread_release();
    xc1de::prompts::shutdown();
    nxrt::shutdown();
    return static_cast<int>(ctx->x[0] & 0xff);
}



























