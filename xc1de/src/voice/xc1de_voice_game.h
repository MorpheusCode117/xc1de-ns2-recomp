// SPDX-License-Identifier: GPL-3.0-or-later
// What the voice subtitles read from the running game, all of it read-only: the sounds being played, the party order and the
// character portraits. The addresses are those of main 2.0.0 (NS2); every pointer is checked before it is used, so a different
// main finds nothing and shows nothing.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

namespace xc1de::voice {

// "pcCC_KK_NN": character, category, line. Everything else the game plays is ignored.
bool is_voice_event(const std::string& name);

// The game's sound manager. find() may walk the game's memory, up to a few hundred milliseconds when it does not exist yet: never
// on the presenting thread.
bool is_sound_manager(uint64_t main_base, uint64_t manager);
uint64_t find_sound_manager(uint64_t main_base);

// The names of the voice lines that started since the last call.
class SoundWatcher {
public:
    void poll(uint64_t main_base, uint64_t manager, std::vector<std::string>& started);
    void reset() { known_.clear(); }

private:
    std::unordered_set<uint32_t> known_, now_;
};

// The party in its menu order, the character the player controls first; empty while no game is loaded. Walks the memory as well.
class PartyWatcher {
public:
    std::vector<uint16_t> read(uint64_t main_base);

private:
    uint64_t block_ = 0;
};

// The game's own sheet of party portraits (menu/image/icon_face.wilay), as linear BC7 blocks. Read from the player's files, a
// folder or a .nup package; the project ships no picture.
struct FaceSheet {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> bc7;
};
bool load_faces(FaceSheet& out, std::string* error);
bool decode_faces(const std::vector<uint8_t>& wilay, FaceSheet& out, std::string* error);

}  // namespace xc1de::voice
