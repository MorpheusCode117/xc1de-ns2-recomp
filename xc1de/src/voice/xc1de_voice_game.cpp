// SPDX-License-Identifier: GPL-3.0-or-later
#include "xc1de_voice_game.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "../../../third_party/miniz/miniz.h"
#include "nxrt/memory.h"
#include "nxrt/nup.h"
#include "nxrt/services.h"

namespace xc1de::voice {
namespace {

// Main-relative, main 2.0.0 (NS2).
constexpr uint64_t kScene = 0xBE17E8;          // GOT entry -> scene; the first pointer of the scene is its context
constexpr uint64_t kSoundIndex = 0xBF007C;     // i32: place of the sound manager in the context's table of systems
constexpr uint64_t kSoundVtable = 0xBCEBE8;    // GOT entry -> vtable symbol; the object holds that address + 0x10
constexpr uint64_t kPartyVtable = 0xB87A08;    // the vtable of the block that holds the game in progress
constexpr uint64_t kContextSystems = 0x238;
constexpr uint64_t kSoundList = 0x1E0;         // sound manager: first node of the unordered_map of playing sounds
constexpr uint64_t kPartyOrder = 0x1545E0;     // 12 x u16 character numbers, then the u32 count

struct SoundNode {
    uint64_t next;
    uint64_t hash;
    uint64_t object;
    uint32_t playing_id;
    char name[32];
    uint32_t length;
};
static_assert(offsetof(SoundNode, playing_id) == 0x18 && offsetof(SoundNode, name) == 0x1C && offsetof(SoundNode, length) == 0x3C);

// The game frees and unmaps memory on its own threads. ReadProcessMemory fails on a page that just went away, where a check
// followed by a memcpy would crash the process.
bool read(uint64_t addr, void* out, size_t n) {
    SIZE_T got = 0;
    return addr >= 0x10000 && addr < (1ull << 47) &&
           ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(addr), out, n, &got) && got == n;
}

uint64_t read_u64(uint64_t addr) {
    uint64_t v = 0;
    return read(addr, &v, sizeof v) ? v : 0;
}

// Calls fn(begin, end) for the readable parts of the range the game's allocator hands out, until it returns true.
template <class Fn>
void walk_heap(const Fn& fn) {
    const uint64_t first = nxrt::mem::alias_base(), last = first + nxrt::mem::kAliasSize;
    MEMORY_BASIC_INFORMATION info;
    for (uint64_t at = first; at < last && VirtualQuery(reinterpret_cast<void*>(at), &info, sizeof info);) {
        const uint64_t end = reinterpret_cast<uint64_t>(info.BaseAddress) + info.RegionSize;
        if (info.State == MEM_COMMIT && !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) && fn(at, std::min(end, last))) return;
        at = end;
    }
}

bool read_party(uint64_t main, uint64_t block, std::vector<uint16_t>& out) {
    struct {
        uint16_t id[12];
        uint32_t count;
    } p;
    out.clear();
    if (!block || read_u64(block) != main + kPartyVtable || !read(block + kPartyOrder, &p, sizeof p)) return false;
    if (p.count < 1 || p.count > 12) return false;
    for (uint32_t i = 0; i < 12; ++i) {
        if (i >= p.count ? p.id[i] != 0 : (p.id[i] < 1 || p.id[i] > 32)) return false;
        if (i < p.count) out.push_back(p.id[i]);
    }
    return true;
}

bool read_game_file(const std::string& path, std::vector<uint8_t>& out, std::string* error) {
    const std::string dir = nxrt::services::romfs_dir();
    if (nxrt::nup::is_nup(dir)) {
        nxrt::nup::Content content;
        if (!nxrt::nup::open(dir, content, error)) return false;
        for (const auto& f : content.romfs)
            if (f.path == path) return nxrt::nup::read_file(dir, f, out, error);
    } else if (std::ifstream f(std::filesystem::path(std::u8string(dir.begin(), dir.end())) / path,std::ios::binary | std::ios::ate); f) {
        out.resize(static_cast<size_t>(f.tellg()));
        f.seekg(0);
        if (f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()))) return true;
    }
    if (error) *error = path + " cannot be read";
    return false;
}

}  // namespace

bool is_voice_event(const std::string& s) {
    static constexpr char kShape[] = "pc##_##_##";
    if (s.size() != sizeof kShape - 1) return false;
    for (size_t i = 0; i < s.size(); ++i)
        if (kShape[i] == '#' ? s[i] < '0' || s[i] > '9' : s[i] != kShape[i]) return false;
    return true;
}

bool is_sound_manager(uint64_t main, uint64_t manager) {
    const uint64_t vtable = read_u64(main + kSoundVtable);
    return manager && vtable && read_u64(manager) == vtable + 0x10;
}

uint64_t find_sound_manager(uint64_t main) {
    // The short way through the scene is there in some states of the game only.
    int32_t index = -1;
    const uint64_t context = read_u64(read_u64(read_u64(main + kScene)));
    if (context && read(main + kSoundIndex, &index, sizeof index) && index >= 0 && index < 4096) {
        const uint64_t manager = read_u64(read_u64(context + kContextSystems) + static_cast<uint64_t>(index) * 8);
        if (is_sound_manager(main, manager)) return manager;
    }
    const uint64_t vtable = read_u64(main + kSoundVtable);
    if (!vtable) return 0;
    uint64_t found = 0;
    std::vector<uint64_t> page(0x20000);   // 1 MiB
    walk_heap([&](uint64_t at, uint64_t end) {
        for (; at < end && !found; at += page.size() * 8) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(page.size() * 8, end - at));
            if (!read(at, page.data(), n)) continue;
            for (size_t i = 0; i < n / 8 && !found; i += 2)
                if (page[i] == vtable + 0x10) found = at + i * 8;
        }
        return found != 0;
    });
    return found;
}

void SoundWatcher::poll(uint64_t main, uint64_t manager, std::vector<std::string>& started) {
    now_.clear();
    SoundNode n;
    uint64_t at = is_sound_manager(main, manager) ? read_u64(manager + kSoundList) : 0;
    for (int i = 0; at && i < 512 && read(at, &n, sizeof n); ++i, at = n.next) {
        if (!n.playing_id || n.length >= sizeof n.name) continue;
        std::string name(n.name, n.length);
        if (!is_voice_event(name)) continue;
        now_.insert(n.playing_id);
        if (!known_.contains(n.playing_id)) started.push_back(std::move(name));
    }
    known_.swap(now_);
}

std::vector<uint16_t> PartyWatcher::read(uint64_t main) {
    std::vector<uint16_t> party;
    if (read_party(main, block_, party)) return party;
    block_ = 0;
    // The block sits at the start of a 64 KiB unit.
    walk_heap([&](uint64_t at, uint64_t end) {
        for (uint64_t x = (at + 0xFFFF) & ~0xFFFFull; x < end; x += 0x10000)
            if (read_u64(x) == main + kPartyVtable && read_party(main, x, party)) {
                block_ = x;
                return true;
            }
        return false;
    });
    if (!block_) party.clear();
    return party;
}

bool decode_faces(const std::vector<uint8_t>& file, FaceSheet& out, std::string* error) {
    const auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    // xbc1 container: 0x30 bytes of header (+0x08 unpacked size), then a zlib stream.
    if (file.size() < 0x40 || std::memcmp(file.data(), "xbc1", 4) != 0) return fail("not an xbc1 file");
    uint32_t size = 0;
    std::memcpy(&size, file.data() + 8, sizeof size);
    if (size < 64 || size > (64u << 20)) return fail("unexpected size");
    std::vector<uint8_t> raw(size);
    mz_ulong got = size;
    if (mz_uncompress(raw.data(), &got, file.data() + 0x30, static_cast<mz_ulong>(file.size() - 0x30)) != MZ_OK || got != size)
        return fail("damaged zlib stream");
    // The texture ends with a 40-byte footer: size, alignment, width, height, depth, type, format, mips, version, "LBIM".
    static constexpr char kMagic[] = {'L', 'B', 'I', 'M'};
    const auto it = std::search(raw.begin(), raw.end(), std::begin(kMagic), std::end(kMagic));
    if (it == raw.end() || it - raw.begin() < 36) return fail("no texture");
    const size_t end = static_cast<size_t>(it - raw.begin()) + 4;
    uint32_t f[9];
    std::memcpy(f, raw.data() + end - 40, sizeof f);
    const uint32_t bytes = f[0], w = f[2], h = f[3], format = f[6];
    if (format != 77 || w < 4 || h < 4 || w > 4096 || h > 4096 || bytes > end) return fail("not a BC7 texture");
    const uint8_t* src = raw.data() + end - bytes;
    // Switch block-linear order to plain rows. 16 bytes per 4x4 block, 64x8-byte GOBs, 1 to 16 of them stacked per block.
    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4, tall = bh + bh / 2;
    const uint32_t stack = tall >= 128 ? 16 : tall >= 64 ? 8 : tall >= 32 ? 4 : tall >= 16 ? 2 : 1;
    const uint32_t gobs = (bw * 16 + 63) / 64;
    out.bc7.assign(static_cast<size_t>(bw) * bh * 16, 0);
    for (uint32_t y = 0; y < bh; ++y) {
        for (uint32_t bx = 0; bx < bw; ++bx) {
            const uint32_t x = bx * 16;
            const size_t gob = static_cast<size_t>(y / (8 * stack)) * stack * gobs + (x / 64) * stack + (y % (8 * stack)) / 8;
            const size_t at = gob * 512 + ((x & 0x20) << 3) + ((y & 6) << 5) + ((x & 0x10) << 1) + ((y & 1) << 4);
            if (at + 16 > bytes) return fail("texture cut short");
            std::memcpy(out.bc7.data() + (static_cast<size_t>(y) * bw + bx) * 16, src + at, 16);
        }
    }
    out.width = w;
    out.height = h;
    return true;
}

bool load_faces(FaceSheet& out, std::string* error) {
    std::vector<uint8_t> file;
    return read_game_file("menu/image/icon_face.wilay", file, error) && decode_faces(file, out, error);
}

}  // namespace xc1de::voice
