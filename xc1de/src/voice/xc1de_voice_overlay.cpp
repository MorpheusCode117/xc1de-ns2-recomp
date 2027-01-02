// SPDX-License-Identifier: GPL-3.0-or-later
// Party voice subtitles for Xenoblade Chronicles: Definitive Edition: shows what the party says in and after battle.
// Ported from the XC2 overlay (xc2/src/voice of xc2-ns2-recomp, GPL-3.0-or-later). docs/VOICE-SUBTITLES.md describes it.
//
// Two threads: draw() runs on the presenting thread once per frame and reads the list of playing sounds; a worker does what
// takes longer (settings, subtitle pack, portrait sheet, party order) and hands over the results.
#include "xc1de_voice_overlay.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/play.h"
#include "nxrt/services.h"
#include "xc1de_voice_director.h"
#include "xc1de_voice_game.h"
#include "xc1de_voice_renderer.h"

namespace xc1de::voice {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr const char* kTag = "voice";
constexpr const char* kDensity[] = {"minimal", "balanced", "full"};
constexpr float kToastSeconds = 2.2f;

struct Settings {
    bool enabled = true, debug = false, two_sides = true;
    Density density = Density::Full;
    float scale = 1.f;
    int max_lines = 5;
};

struct State {
    uint64_t main_base = 0;
    std::atomic<bool> enabled{true}, debug{false}, log_open{false};
    std::atomic<int> sample{-1};
    std::atomic<uint64_t> sound_manager{0};

    // written by the worker, taken by draw()
    std::mutex mu;
    Settings settings;
    std::shared_ptr<const Pack> pack;
    std::vector<uint16_t> party;
    std::unique_ptr<FaceSheet> faces;
    std::string toast;
    Clock::time_point toast_at{};

    // draw() only
    std::shared_ptr<const Pack> shown;
    Director director;
    Style style;
    SoundWatcher sounds;
    std::vector<std::string> started;
    Clock::time_point last{};
    size_t sample_next = 0;
};

// Never destroyed: the worker runs until the process ends.
State& st() {
    static State& s = *new State;
    return s;
}

Settings read_settings() {
    Settings s;
    s.enabled = nxrt::config_get_bool("xc1de", "voice_subtitles", true);
    s.debug = nxrt::config_get_bool("xc1de", "voice_debug", false);
    s.two_sides = nxrt::config_get_str("xc1de", "voice_layout", "sides") != "left";
    const std::string d = nxrt::config_get_str("xc1de", "voice_density", "full");
    s.density = d == kDensity[0] ? Density::Minimal : d == kDensity[1] ? Density::Balanced : Density::Full;
    s.scale = static_cast<float>(std::clamp<int64_t>(nxrt::config_get_int("xc1de", "voice_scale", 100), 80, 150)) / 100.f;
    s.max_lines = static_cast<int>(std::clamp<int64_t>(nxrt::config_get_int("xc1de", "voice_max_lines", 5), 1, 6));
    return s;
}

std::string lower(std::string s) {
    for (char& ch : s) ch = ch == '-' ? '_' : ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + 32) : ch;
    return s;
}

// path::string() throws on a name the system code page cannot hold.
std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

// voice_subtitles/ next to the exe, or in the folder above it: the player package keeps the exe in app/.
fs::path pack_dir() {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const fs::path dir = fs::path(exe).parent_path();
    std::error_code ec;
    for (const fs::path& p : {dir / "voice_subtitles", dir.parent_path() / "voice_subtitles", fs::path("voice_subtitles")})
        if (fs::is_directory(p, ec)) return p;
    return {};
}

// The pack of [xc1de] voice_lang. "auto", or a language that is not there: the language of the game, then English, then any.
fs::path choose_pack() {
    std::error_code ec;
    std::vector<fs::path> packs;
    for (fs::directory_iterator it(pack_dir(), ec), end; !ec && it != end; it.increment(ec))
        if (lower(utf8(it->path().extension())) == ".json") packs.push_back(it->path());
    std::sort(packs.begin(), packs.end());
    std::string game = lower(nxrt::services::language_code(nxrt::services::profile().language));
    if (game == "zh_cn") game = "zh_hans";
    if (game == "zh_tw") game = "zh_hant";
    for (const std::string& want : {lower(nxrt::config_get_str("xc1de", "voice_lang", "auto")), game, game.substr(0, 2), std::string("en")})
        for (const auto& p : packs)
            if (lower(utf8(p.stem())) == want) return p;
    return packs.empty() ? fs::path() : packs.front();
}

std::shared_ptr<const Pack> load_pack(const fs::path& path) {
    if (path.empty()) return nullptr;
    std::ifstream f(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto pack = std::make_shared<Pack>();
    std::string error;
    const std::string name = utf8(path.filename());
    if (!pack->load(text, &error)) {
        NXLOG_W(kTag, "%s: %s", name.c_str(), error.c_str());
        return nullptr;
    }
    NXLOG_I(kTag, "%s: %zu lines", name.c_str(), pack->cues().size());
    return pack;
}

void work() {
    State& s = st();
    fs::path pack_path;
    fs::file_time_type pack_time{};
    PartyWatcher watcher;
    bool faces_read = false;
    auto next_party = Clock::now(), next_sound = next_party;
    for (;; std::this_thread::sleep_for(std::chrono::milliseconds(300))) {
        const Settings now = read_settings();
        s.enabled.store(now.enabled, std::memory_order_relaxed);
        s.debug.store(now.debug, std::memory_order_relaxed);
        if (now.enabled) {
            // another language, or a pack imported while the game runs
            std::error_code ec;
            const fs::path path = choose_pack();
            const auto time = path.empty() ? fs::file_time_type{} : fs::last_write_time(path, ec);
            if (path != pack_path || time != pack_time) {
                auto pack = load_pack(path);
                pack_path = path;
                pack_time = time;
                std::lock_guard g(s.mu);
                s.pack = std::move(pack);
            }
            // nothing else is worth reading without a pack
            if (!pack_path.empty() && !faces_read) {
                faces_read = true;
                auto sheet = std::make_unique<FaceSheet>();
                std::string error;
                if (load_faces(*sheet, &error)) {
                    std::lock_guard g(s.mu);
                    s.faces = std::move(sheet);
                } else {
                    NXLOG_W(kTag, "no portraits: %s", error.c_str());
                }
            }
            if (!pack_path.empty() && Clock::now() >= next_sound && !is_sound_manager(s.main_base, s.sound_manager.load())) {
                s.sound_manager.store(find_sound_manager(s.main_base));
                next_sound = Clock::now() + std::chrono::seconds(3);
            }
            if (!pack_path.empty() && Clock::now() >= next_party) {
                auto party = watcher.read(s.main_base);
                next_party = Clock::now() + (party.empty() ? std::chrono::milliseconds(3000) : std::chrono::milliseconds(500));
                std::lock_guard g(s.mu);
                if (!party.empty()) s.party = std::move(party);
            }
        }
        std::lock_guard g(s.mu);
        s.settings = now;
    }
}

void toast(std::string text) {
    State& s = st();
    std::lock_guard g(s.mu);
    s.toast = std::move(text);
    s.toast_at = Clock::now();
}

void save(const char* key, const char* value) {
    std::string error;
    if (!nxrt::config_write("xc1de", key, value, &error)) {
        nxrt::config_set("xc1de", key, value);
        NXLOG_W(kTag, "%s not saved: %s", key, error.c_str());
    }
}

// [xc1de] voice_debug: F6 / F7 / F8 show lines of the loaded pack without a battle.
void push_sample(State& s, Priority wanted) {
    std::vector<const std::string*> names;
    for (const auto& [name, cue] : s.shown->cues())
        if (cue.priority == wanted) names.push_back(&name);
    if (names.empty()) return;
    std::sort(names.begin(), names.end(), [](const auto* a, const auto* b) { return *a < *b; });
    s.director.push(*names[(s.sample_next += 37) % names.size()]);
}

}  // namespace

void init(uint64_t main_base) {
    State& s = st();
    if (s.main_base) return;
    s.main_base = main_base;
    s.settings = read_settings();
    s.enabled.store(s.settings.enabled);
    s.debug.store(s.settings.debug);
    std::thread(work).detach();
}
bool enabled() { return st().enabled.load(std::memory_order_relaxed); }
bool debug_enabled() { return st().debug.load(std::memory_order_relaxed); }

void toggle() {
    const bool on = !enabled();
    st().enabled.store(on, std::memory_order_relaxed);
    save("voice_subtitles", on ? "true" : "false");
    toast(on ? "Party voice subtitles: on (F5)" : "Party voice subtitles: off (F5)");
}

void cycle_density() {
    static constexpr const char* kLabel[] = {"minimal (after battle)", "balanced (+ callouts)", "full (+ Arts and shouts)"};
    const int next = (static_cast<int>(read_settings().density) + 1) % 3;
    save("voice_density", kDensity[next]);
    toast(std::string("Voice subtitle density: ") + kLabel[next]);
}

void toggle_log() { st().log_open.store(!st().log_open.load()); }

void trigger_sample(int priority) { st().sample.store(priority); }

void draw(const nxrt::gfx::HudCanvas& c) {
    State& s = st();
    const auto now = Clock::now();
    const float dt = std::chrono::duration<float>(now - s.last).count();
    s.last = now;

    Settings cfg;
    std::shared_ptr<const Pack> pack;
    std::unique_ptr<FaceSheet> faces;
    std::string toast_text;
    float toast_age = 0.f;
    bool late = false;
    {
        std::lock_guard g(s.mu);
        cfg = s.settings;
        pack = s.pack;
        faces = std::move(s.faces);
        if (!s.party.empty()) {
            // number 8 is the character of voice 3 (xc1de_voice_renderer.cpp, face_row)
            s.director.set_leader(s.party.front() == 8 ? 3 : s.party.front());
            late = std::find(s.party.begin(), s.party.end(), 8) != s.party.end();
        }
        toast_age = std::chrono::duration<float>(now - s.toast_at).count();
        if (toast_age < kToastSeconds) toast_text = s.toast;
    }
    if (!toast_text.empty()) render_toast(c, toast_text, std::min(1.f, (kToastSeconds - toast_age) / 0.4f));
    if (!enabled()) {
        s.director.clear();
        s.sounds.reset();
        return;
    }
    if (faces) {
        s.style.faces = nxrt::play::create_hud_texture_bc7(faces->width, faces->height, faces->bc7.data(), faces->bc7.size());
        s.style.face_rows = faces->height / 120;
    }
    if (pack != s.shown) {
        s.director.set_pack(pack.get());   // before the old pack goes: the cards point into it
        s.shown = pack;
    }
    if (!s.shown) return;
    s.style.text_scale = cfg.scale;
    s.style.max_lines = cfg.max_lines;
    s.style.late_portrait = late;
    s.director.set_density(cfg.density);
    s.director.set_two_sides(cfg.two_sides);

    s.started.clear();
    s.sounds.poll(s.main_base, s.sound_manager.load(std::memory_order_relaxed), s.started);
    for (const std::string& name : s.started) {
        const bool shown = s.director.push(name);
        if (cfg.debug) NXLOG_I(kTag, "%s: %s", name.c_str(), shown ? "shown" : s.shown->cue(name) ? "filtered" : "[MissingCue]");
    }
    if (const int sample = s.sample.exchange(-1); sample >= 0) push_sample(s, static_cast<Priority>(sample));
    s.director.update(dt);
    if (nxrt::play::overlay_blocks_game()) return;   // the F1 menu or the on-screen keyboard is open
    render(c, s.director, s.style);
    if (s.log_open.load(std::memory_order_relaxed)) render_log(c, s.director.log());
}

}  // namespace xc1de::voice
