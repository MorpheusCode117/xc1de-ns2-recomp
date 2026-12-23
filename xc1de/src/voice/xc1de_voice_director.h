// SPDX-License-Identifier: GPL-3.0-or-later
// Decides which line is on screen, where and for how long. Same rules as the XC2 overlay it is ported from
// (xc2/src/voice/xc2_voice_director.cpp of xc2-ns2-recomp, GPL-3.0-or-later): priorities, pacing, read time. New here: the
// cards can be split over both sides, the party leader on the left and the allies on the right.
#pragma once
#include <array>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include "xc1de_voice_types.h"

namespace xc1de::voice {

struct Card {
    const Cue* cue = nullptr;       // owned by the pack, which outlives every card
    const Speaker* speaker = nullptr;
    float duration = 0.f;
    float age = 0.f;
    float slide = 1.f;              // 0..1: moving up one place because a newer card arrived
    // the wrapped text, kept as long as the font size and the width do not change
    mutable std::vector<std::string> lines;
    mutable float widest = 0.f, wrap_size = 0.f, wrap_width = 0.f;

    float alpha(float fade_in, float fade_out) const;
};

struct LogEntry {
    const Cue* cue = nullptr;
    const Speaker* speaker = nullptr;
};

class Director {
public:
    void set_pack(const Pack* pack);            // drops everything on screen
    void set_density(Density d) { density_ = d; }
    void set_two_sides(bool on) { two_sides_ = on; }
    void set_leader(uint16_t speaker) { leader_ = speaker; }

    // False when nothing is shown for it (unknown, filtered or too soon after another).
    bool push(const std::string& event);
    void update(float dt);
    void clear();

    int side(uint16_t speaker) const { return two_sides_ && speaker != leader_ ? 1 : 0; }
    const std::vector<Card>& cards() const { return cards_; }
    const std::vector<Card>& banter() const { return banter_; }
    const std::deque<LogEntry>& log() const { return log_; }

private:
    const Pack* pack_ = nullptr;
    Density density_ = Density::Full;
    bool two_sides_ = true;
    uint16_t leader_ = 1;
    double clock_ = 0.0;
    std::unordered_map<uint16_t, double> last_ambient_, last_shout_;
    std::vector<Card> cards_, banter_;
    std::deque<Card> waiting_;
    std::deque<LogEntry> log_;
};

}  // namespace xc1de::voice
