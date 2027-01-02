# Settings

There are two settings files, read by different code:

| file | read by | holds |
|---|---|---|
| `nxrt.ini` | the runtime (`third_party/fefw-recomp/runtime/src/**`) | rendering, upscaler, media, memory, filesystem paths |
| `controls.ini` | the play layer (`src/gfx/play/**`) | the F1 settings page: window, resolution, audio, HDR, input |

`nxrt.ini` sits in the install folder. It is rendered by setup from `config/nxrt.ini.in`; the launcher edits values and
leaves other lines alone. An `NXRT_*` environment variable wins over the file. Every key is documented in
`third_party/fefw-recomp/runtime/docs/CONFIG.md`, and `config/keys.tsv` is the key table.

`controls.ini` is written by the F1 page and read back at start. The repository root holds a development copy.

## In game

| key | action |
|---|---|
| `F1` | settings overlay |
| `F5` | party voice subtitles on/off ([VOICE-SUBTITLES.md](VOICE-SUBTITLES.md)) |
| `F10` | FPS counter on/off |

Default controls (`controls.ini`, `[bindings.all]`):

| action | keyboard / mouse | gamepad |
|---|---|---|
| A (confirm) | left mouse, `E`, `Enter` | A |
| B (back) | `Space`, `Esc` | B |
| Plus | `Tab` | Plus |
| Move | `WASD` / arrow keys | left stick |
| Camera | `IJKL` | right stick |

## Keys you are most likely to touch

| setting | where | meaning |
|---|---|---|
| `[xc1de] fps` | `nxrt.ini` | frame-rate target (60) |
| `[gfx] present_mode` | `nxrt.ini` | `fifo` (default), `fifo_relaxed` for VRR |
| `[dlss] upscaler` | `nxrt.ini` | `taau` (default), `fsr3` or `dlss` |
| `[upscale] render_quality` | `nxrt.ini` | internal resolution: `native`, `quality`, ... (the F1 page writes it) |
| `[upscale] fsr_dll`, `dlss_dll` | `nxrt.ini` | where the FSR 3 / Streamline DLLs are, if not in `upscalers\` |
| `[hdr] mode` | `controls.ini` | HDR output; set from F1 |
| `[display] window_mode`, `width`, `height` | `controls.ini` | window |

Settings that exist in both files are noted in the file itself; where they disagree, the `nxrt.ini` value wins and
the F1 page will not stick, so leave those lines commented out unless you mean to pin them.

## Adding a setting

1. **Default**: the field and its factory value in `play_types.h` (`Settings` and the section struct).
2. **Parse**: one branch in `apply_fixed()` in `play_config.cpp`.
3. **Save**: one `kv("name", ...)` in the same file's writer.
4. **Card**: one `card_toggle` / `card_choice` / `card_slider_*` in `play_ui.cpp`. Live settings call `set_*_live(host, ...)`;
   the rest wait for **Apply & Save**.

A parsed key that is never written (or the reverse) makes the menu silently forget the value, so do both.
If a change alters a default that existing files already hold, add an entry to `kRuntimeFactoryChanges` and bump
`kRuntimeFactoryRev` in `play_config.cpp` instead of changing the constant: an old `controls.ini` then moves once and
a value the player picked stays.

If the runtime needs to see the setting too, it belongs in `nxrt.ini`: add a row to `config/keys.tsv` and document it in
`CONFIG.md`.

## When the page misbehaves

- **A setting does not stick**: check that the card calls `apply` / `set_*_live`, and that the key is both parsed and
  written.
- **The menu renders but the picture does not change**: the setting may apply only at the next start (the game builds
  its render targets once); then check the log for the value the runtime reports.
- **The overlay is missing**: the game still runs. Edit the two files by hand.
