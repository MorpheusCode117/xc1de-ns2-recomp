# Release notes

## 0.0.2

- **Films play with sound.** The runtime is now built with libvorbis and libvpx: pre-rendered films have their audio
  track and VP9 films play (0.0.1 shipped without both).
- **NVIDIA: no more long freezes on the game's compute shaders.** The driver's compiler needs 20 to 40 seconds for each of
  the game's large compute shaders on a cold cache, and that used to happen on the render thread at the first use, for
  example while saving. On NVIDIA they are now compiled once at start on a background thread, without holding any lock the
  render thread needs. The first launch after a driver update spends several minutes (up to about ten) doing this in the
  background. Other GPUs are not affected (`[nvn] compute_prewarm` forces it on or off).
- **Freeze report names the shader.** When the watchdog dumps a freeze, it now lists the shader(s) being compiled.
- **Settings:** the baseline `nxrt.ini` (60 fps, FIFO present mode, native render size and a locked render size) is no
  longer lost when a setting is changed in the launcher before the first game start.
- **Setup:** a locked `status.json` or a non-ASCII install path no longer fails the build, and the headless shader
  prefill is skipped when the cache is already complete.
- **Runtime:** CPU-side and pool-handling improvements taken over from the XC2 project's v0.3.6 (native `memcpy` /
  `memset`, fewer redundant Vulkan state calls, clock-sweep pool mirror, batched query reports, earlier texture
  uploads, films ending cleanly). On NVIDIA, one frame in flight stays the default.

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
