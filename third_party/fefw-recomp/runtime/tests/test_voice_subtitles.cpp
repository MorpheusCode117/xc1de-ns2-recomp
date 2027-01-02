// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the XC1 DE party voice subtitles (xc1de/src/voice) that need neither the game nor a window: pack loader, director,
// line breaking and the portrait sheet decoder. Every text here is made up.
#include <cstring>
#include <string>
#include <vector>

#include "../../../../xc1de/src/voice/xc1de_voice_director.cpp"
#include "../../../../xc1de/src/voice/xc1de_voice_game.cpp"
#include "../../../../xc1de/src/voice/xc1de_voice_pack.cpp"
#include "../../../../xc1de/src/voice/xc1de_voice_text.cpp"
#include "../../../miniz/miniz.c"
#include "test_framework.h"

NXTEST_GROUP(voice_subtitles)

using namespace xc1de::voice;

namespace {
const char* kJson = R"({"meta":{"language":"en","list":[1,{"a":[]}]},
 "speakers":{"1":{"name":"One","color_hex":"#102030"},"2":{"name":"Two","color_hex":"red"}},
 "cues":{
  "pc01_00_01":{"speaker_id":1,"priority":1,"text_full":"First callout"},
  "pc02_00_01":{"speaker_id":2,"priority":1,"duration_sec":3.5,"text_full":"Second \u00e9\ud83d\ude00 \"quoted\"\nline"},
  "pc02_00_02":{"speaker_id":2,"priority":1,"text_full":"Third callout"},
  "pc02_00_03":{"speaker_id":2,"priority":1,"text_full":"Fourth callout"},
  "pc01_00_02":{"speaker_id":1,"priority":2,"text_full":"Ambient"},
  "pc01_00_03":{"speaker_id":1,"priority":3,"text_full":"Ha!"},
  "pc02_00_04":{"speaker_id":2,"priority":3,"text_full":"Ho!"},
  "pc01_00_04":{"speaker_id":1,"priority":0,"text_full":"After the battle"},
  "pc02_00_05":{"speaker_id":2,"priority":0,"text_full":"Indeed"},
  "pc01_00_05":{"speaker_id":1,"priority":1,"text_full":""},
  "pc01_00_06":"not an object"}})";

// one unit per code point, two for a wide one
float units(const std::string& s) {
    float w = 0;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        i += utf8_next(s, i, cp);
        w += is_wide(cp) ? 2.f : 1.f;
    }
    return w;
}
std::string join(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : "|") + x;
    return s;
}
}  // namespace

NXTEST(pack_is_read) {
    Pack p;
    std::string error;
    CHECK(p.load(std::string("\xEF\xBB\xBF") + kJson, &error));
    CHECK_EQ(p.cues().size(), size_t{9});   // the empty text and the entry that is not an object are left out
    CHECK_EQ(p.speaker(1).name, std::string("One"));
    CHECK_EQ(p.speaker(1).color, 0x102030FFu);
    CHECK_EQ(p.speaker(2).color, 0x38BDF8FFu);
    CHECK_EQ(p.speaker(9).name, std::string("???"));
    CHECK(p.cue("pc09_00_00") == nullptr);
    CHECK(p.cue("pc02_00_01")->text == "Second \xC3\xA9\xF0\x9F\x98\x80 \"quoted\" line");
}

NXTEST(broken_packs_are_refused) {
    Pack p;
    std::string error;
    CHECK(p.load(kJson, &error));
    const std::string good = kJson;
    for (const std::string& bad : {std::string(), std::string("[]"), std::string("{\"cues\":{}}"), good.substr(0, good.size() / 2),
                                   std::string(100000, '['), std::string("{\"cues\":{\"a\":{\"text_full\":\"\\u12"), std::string("{\"a\":1e}")})
        CHECK(!p.load(bad, &error));
    CHECK_EQ(p.cues().size(), size_t{9});   // the pack in use stays
}

NXTEST(density_filters_by_priority) {
    Pack p;
    CHECK(p.load(kJson, nullptr));
    Director d;
    d.set_pack(&p);
    d.set_density(Density::Minimal);
    CHECK(d.push("pc01_00_04"));
    CHECK(!d.push("pc01_00_01"));
    d.set_density(Density::Balanced);
    CHECK(d.push("pc01_00_01"));
    CHECK(!d.push("pc01_00_02"));
    d.set_density(Density::Full);
    CHECK(d.push("pc01_00_02"));
    CHECK(!d.push("pc01_00_02"));   // too soon
    CHECK(!d.push("pc07_77_77"));
}

NXTEST(two_cards_per_side_and_shouts_never_push) {
    Pack p;
    CHECK(p.load(kJson, nullptr));
    Director d;
    d.set_pack(&p);
    d.set_leader(1);
    CHECK_EQ(d.side(1), 0);
    CHECK_EQ(d.side(2), 1);
    CHECK(d.push("pc02_00_01"));
    CHECK(d.push("pc02_00_02"));
    CHECK(!d.push("pc02_00_04"));   // a shout finds no room
    CHECK(d.push("pc02_00_03"));    // a callout takes the place of the oldest
    for (int i = 0; i < 20; ++i) d.update(0.01f);
    CHECK_EQ(d.cards().size(), size_t{2});
    CHECK(d.cards()[0].cue == p.cue("pc02_00_02"));
    CHECK(d.push("pc01_00_01"));    // the other side is free
    CHECK_EQ(d.cards().size(), size_t{3});
    d.set_two_sides(false);
    CHECK_EQ(d.side(2), 0);
    for (int i = 0; i < 100; ++i) d.update(0.1f);
    CHECK(d.cards().empty());
    CHECK_EQ(d.log().size(), size_t{4});
}

NXTEST(banter_waits_its_turn) {
    Pack p;
    CHECK(p.load(kJson, nullptr));
    Director d;
    d.set_pack(&p);
    CHECK(d.push("pc01_00_04"));
    CHECK(d.push("pc02_00_05"));
    CHECK_EQ(d.banter().size(), size_t{1});
    for (int i = 0; i < 17; ++i) d.update(0.1f);
    CHECK_EQ(d.banter().size(), size_t{2});
    d.set_pack(nullptr);
    CHECK(d.banter().empty());
    CHECK(!d.push("pc01_00_04"));
}

NXTEST(lines_break_where_the_language_allows) {
    CHECK_EQ(join(wrap_text("one two three", 7, 5, units)), std::string("one two|three"));
    CHECK_EQ(join(wrap_text("aa bb !", 5, 5, units)), std::string("aa|bb !"));             // French "bb !" stays together
    CHECK_EQ(join(wrap_text("one two three four", 9, 1, units)), std::string("one tw..."));
    CHECK_EQ(join(wrap_text("unbreakable", 4, 5, units)), std::string("unbreakable"));
    CHECK(wrap_text("", 10, 5, units).empty());
    // Chinese: between signs, and the full stop stays with the sign before it
    CHECK(join(wrap_text("\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89\xE3\x80\x82", 6, 5, units)) == "\xE4\xB8\x80\xE4\xBA\x8C|\xE4\xB8\x89\xE3\x80\x82");
    // visual-order Arabic: the first line is the right end of the text
    CHECK(join(wrap_text("\xEF\xBA\x8F\xEF\xBA\x8F \xEF\xBB\xA1\xEF\xBB\xA1 \xEF\xBA\x8D\xEF\xBA\x8D", 5, 5, units)) ==
          "\xEF\xBB\xA1\xEF\xBB\xA1 \xEF\xBA\x8D\xEF\xBA\x8D|\xEF\xBA\x8F\xEF\xBA\x8F");
}

NXTEST(voice_names) {
    CHECK(is_voice_event("pc01_06_05"));
    for (const char* s : {"", "pc01_06_5", "pc01_06_055", "pcxx_06_05", "se01_06_05", "pc01-06-05"}) CHECK(!is_voice_event(s));
}

NXTEST(portrait_sheet_is_unpacked) {
    // 64x64 BC7: 16x16 blocks, one GOB row of 256 bytes is 4 GOBs wide, 2 GOBs per block
    std::vector<uint8_t> raw(16 * 16 * 16 + 40);
    for (size_t i = 0; i < raw.size() - 40; ++i) raw[i] = static_cast<uint8_t>(i / 16);
    const uint32_t foot[10] = {static_cast<uint32_t>(raw.size()), 0x1000, 64, 64, 1, 1, 77, 1, 10001, 0x4D49424Cu};
    std::memcpy(raw.data() + raw.size() - 40, foot, 40);
    mz_ulong n = mz_compressBound(static_cast<mz_ulong>(raw.size()));
    std::vector<uint8_t> file(0x30 + n);
    std::memcpy(file.data(), "xbc1", 4);
    const uint32_t size = static_cast<uint32_t>(raw.size());
    std::memcpy(file.data() + 8, &size, 4);
    CHECK_EQ(mz_compress(file.data() + 0x30, &n, raw.data(), static_cast<mz_ulong>(raw.size())), MZ_OK);
    FaceSheet s;
    std::string error;
    CHECK(decode_faces(file, s, &error));
    CHECK_EQ(s.width, 64u);
    CHECK_EQ(s.bc7.size(), size_t{16 * 16 * 16});
    const auto block = [&](int x, int y) { return static_cast<int>(s.bc7[static_cast<size_t>(y * 16 + x) * 16]); };
    CHECK_EQ(block(0, 0), 0);
    CHECK_EQ(block(0, 1), 1);
    CHECK_EQ(block(1, 0), 2);
    CHECK_EQ(block(0, 2), 4);
    CHECK_EQ(block(2, 0), 16);
    CHECK_EQ(block(0, 8), 32);    // the GOB below
    CHECK_EQ(block(4, 0), 64);    // the next block of GOBs
    file.resize(0x30 + n / 2);
    CHECK(!decode_faces(file, s, &error));
    CHECK(!decode_faces({}, s, &error));
}
