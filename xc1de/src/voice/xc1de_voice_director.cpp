// SPDX-License-Identifier: GPL-3.0-or-later
#include "xc1de_voice_director.h"

#include <algorithm>

namespace xc1de::voice {
namespace {

constexpr size_t kCardsPerSide = 2;
constexpr size_t kMaxWaiting = 4;
constexpr size_t kMaxLog = 30;
constexpr double kAmbientGap = 1.2;   // seconds between two ambient lines of one character
constexpr double kShoutGap = 2.5;     // a shout can come every second in a fight
constexpr float kLeave = 0.15f;       // a card that makes room fades within this time

float read_seconds(const std::string& s) {
    float t = 0.f;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        i += utf8_next(s, i, cp);
        t += is_wide(cp) ? 0.15f : 0.075f;
    }
    return t;
}

bool paced(std::unordered_map<uint16_t, double>& last, uint16_t speaker, double now, double gap) {
    const auto [it, first] = last.try_emplace(speaker, now);
    if (!first && now - it->second < gap) return false;
    it->second = now;
    return true;
}

}  // namespace

float Card::alpha(float fade_in, float fade_out) const {
    return std::clamp(std::min(age / fade_in, (duration - age) / fade_out), 0.f, 1.f);
}

void Director::set_pack(const Pack* pack) {
    clear();
    log_.clear();
    pack_ = pack;
}

void Director::clear() {
    cards_.clear();
    banter_.clear();
    waiting_.clear();
}

bool Director::push(const std::string& event) {
    const Cue* cue = pack_ ? pack_->cue(event) : nullptr;
    if (!cue) return false;
    const bool shout = cue->priority == Priority::Shout;
    const int limit = density_ == Density::Minimal ? 0 : density_ == Density::Balanced ? 1 : 3;
    if (static_cast<int>(cue->priority) > limit) return false;
    if (cue->priority == Priority::Ambient && !paced(last_ambient_, cue->speaker, clock_, kAmbientGap)) return false;
    if (shout && !paced(last_shout_, cue->speaker, clock_, kShoutGap)) return false;

    Card card;
    card.cue = cue;
    card.speaker = &pack_->speaker(cue->speaker);
    const float read = read_seconds(cue->text);
    if (cue->priority == Priority::Banter) {
        card.duration = std::max(cue->duration, std::min(6.5f, read + 1.4f));
        if (!banter_.empty() && banter_.back().age < 0.55f) {
            if (waiting_.size() >= kMaxWaiting) return false;
            waiting_.push_back(std::move(card));
        } else {
            if (banter_.size() >= 2) banter_.erase(banter_.begin());
            banter_.push_back(std::move(card));
        }
    } else {
        card.duration = shout ? std::clamp(cue->duration + 0.7f, 1.2f, 2.2f)
                              : std::clamp(std::max(cue->duration, read * 0.55f + 1.0f), 2.2f, 6.5f);
        const int s = side(cue->speaker);
        std::vector<Card*> live;
        for (Card& c : cards_)
            if (side(c.cue->speaker) == s && c.duration - c.age > kLeave) live.push_back(&c);
        if (live.size() >= kCardsPerSide) {
            if (shout) return false;   // a shout never pushes a real line out
            live.front()->duration = live.front()->age + kLeave;
        }
        for (Card& c : cards_)
            if (side(c.cue->speaker) == s) c.slide = 0.f;
        cards_.push_back(std::move(card));
    }
    if (log_.size() >= kMaxLog) log_.pop_front();
    log_.push_back({cue, &pack_->speaker(cue->speaker)});
    return true;
}

void Director::update(float dt) {
    dt = std::clamp(dt, 0.f, 0.1f);
    clock_ += dt;
    for (auto* list : {&cards_, &banter_}) {
        for (Card& c : *list) {
            c.age += dt;
            c.slide = std::min(1.f, c.slide + dt / 0.15f);
        }
        std::erase_if(*list, [](const Card& c) { return c.age >= c.duration; });
    }
    if (!waiting_.empty() && (banter_.empty() || banter_.back().age >= std::min(1.6f, banter_.back().duration * 0.65f))) {
        if (banter_.size() >= 2) banter_.erase(banter_.begin());
        banter_.push_back(std::move(waiting_.front()));
        waiting_.pop_front();
    }
}

}  // namespace xc1de::voice
