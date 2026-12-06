# Release notes

## 0.0.1 – first public release

- One input: your own *Xenoblade Chronicles: Definitive Edition – Nintendo Switch 2 Edition* `.nup` (v2.0.0). The
  launcher extracts the ExeFS, the RomFS and the add-on content, recompiles the game for this PC, translates the
  game's shaders and starts it. Nothing derived from the game ships in this package.
- 60 fps target, window or fullscreen, TAAU / AMD FSR 3 / NVIDIA DLSS upscaling (`F1` settings overlay, `F10` FPS
  counter). The launcher downloads the AMD FSR 3 (and NVIDIA DLSS) packages from Settings > Upscaler.
- Keyboard + mouse and gamepad. F1 > Controls > "Confirm button" swaps A and B on the pad.
- Save-slot pictures work. The game renders the picture into a small non-compressible render target and reads it back
  through the CPU (unified memory on the console); the runtime keeps such targets at their native size and copies the
  GPU result into the game's memory after the pass.
- Known issues: see [../TODO-XC1DE.md](../TODO-XC1DE.md) and [COMPATIBILITY.md](COMPATIBILITY.md). A few shaders exist
  in no game file; they are collected during setup and, if any is still missing, while you play (the cache is
  completed in the background on the next launch).
