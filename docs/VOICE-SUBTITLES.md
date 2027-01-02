# Party voice subtitles

Shows what the party says in and after battle, which the game itself never subtitles: small cards with the portrait of the
character during a battle, a bar at the bottom of the screen for the talk after it. Ported from the overlay of
[xc2-ns2-recomp](https://github.com/weile10000/xc2-ns2-recomp).

**The project ships no text.** The lines come from a subtitle pack, a JSON file made by the community. Without a pack nothing is
shown.

## Use

1. Launcher, **Play** page, **In-Game Features**: **Import Subtitle Pack** and choose the `.zip` or `.json`. By hand: copy the
   `.json` into `voice_subtitles/` in the install folder. A pack for Xenoblade Chronicles 2 is refused, its lines have other names.
2. Play. By default the pack in the language of the game is used; **Settings** has the choice.

| key | action |
|---|---|
| `F5` | subtitles on / off |
| `Shift+F5` | density: minimal, balanced, full |
| `Ctrl+F5` | the last lines, as a list |

The F1 menu (Gameplay page) has the on / off switch, the density, the layout and the text size. Everything is applied live, a pack
that is imported or replaced while the game runs too. The keys are the `[xc1de] voice_*` rows of
[CONFIG.md](../third_party/fefw-recomp/runtime/docs/CONFIG.md).

## Pack format

`voice_subtitles/<language>.json`, UTF-8, the same schema as the XC2 packs:

```json
{
  "meta": { "language": "en", "display_name": "English" },
  "speakers": { "1": { "name": "Shulk", "color_hex": "#38BDF8" } },
  "cues": {
    "pc01_00_00": { "speaker_id": 1, "priority": 1, "duration_sec": 1.8, "text_full": "Your text" }
  }
}
```

- The name of a cue is the name of the voice line in the game: `pc`, the character, the category, the line. `[xc1de] voice_debug =
  true` logs each one as it is played, with `[MissingCue]` when the pack lacks it, and makes `F6` / `F7` / `F8` show a line of the pack
  without a battle.
- `priority`: 0 = talk after a battle (the bar), 1 = battle callout, 2 = Art names, thanks and the like, 3 = one-word shout. The
  density setting keeps 0, 0-1, or all of them.
- `duration_sec` is optional: the length of the recording.
- A right-to-left text is stored in visual order with its letters already joined (Arabic presentation forms); the card is mirrored.

## How it works

`xc1de/src/voice/`. Everything is read, nothing in the game is changed or hooked.

- `xc1de_voice_game.cpp`: the names of the sounds being played, from the game's sound manager; the party order, for the leader's
  side; the portraits, from `menu/image/icon_face.wilay` in the player's own files. The addresses are those of main 2.0.0. Each pointer
  is checked against the vtable it should have, so another main shows nothing rather than something wrong.
- `xc1de_voice_director.cpp`: what is shown, where and for how long. Two cards per side; a new callout takes the place of the oldest,
  a shout never does.
- `xc1de_voice_pack.cpp`, `xc1de_voice_text.cpp`, `xc1de_voice_renderer.cpp`: the pack, the line breaks, the drawing.
- `xc1de_voice_overlay.cpp`: ties them together. Settings, pack, portraits and party are followed on a worker thread; the presenting
  thread only reads the sound list and draws.

Tests: `third_party/fefw-recomp/runtime/tests/test_voice_subtitles.cpp`.
