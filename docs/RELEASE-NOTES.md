# Release notes

## 0.0.3

- **Set up now fills the GPU pipeline cache.** Set up writes `programs.bin` (the vertex / fragment / geometry shader sets the game links) from the game's own shader records and then precompiles those pipelines, so the first minutes of play compile less on the render thread. If this step misbehaves on your GPU, set `[nvn] auto_prepare = false` in `nxrt.ini` and send `setup\prepare.log`. A stage check stops a stage-swapped entry from reaching the driver.
- **Particles and effects: stream-out fixes.** Geometry-shader stream-out gets its own pipeline variants, the captured outputs start from zero, and the stream-out buffers are routed correctly when `mirror_capture` is on.
- **HDR:** native HDR highlights on the game's 3.0.0-style tone maps, a clamp on float16 HUD draws, and a fix for a Vulkan device loss when a pass samples its own colour target while HDR is on. Only matters with HDR enabled.
- **Mods:** an IPS patch can now put code into the free padding at the end of a code segment (code caves) instead of being refused.
- **Pipeline cache:** keep the driver workaround lock on Intel only, avoiding a cache-saver lock convoy on NVIDIA/AMD. Compute prewarm remains NVIDIA-only by default.
- **Shutdown:** keep background compiler/prefetch state alive through process exit. Explicit shutdown still joins workers; an active driver compilation can delay closing by tens of seconds instead of outliving its Vulkan resources.
- **Resource lifetime:** off-thread destruction remembers queued submission serials, preventing retirement before those submissions finish.
- **Freeze diagnostics:** use a 60-second threshold at boot and during marked long operations, retain normal monitoring otherwise, and remove automatic reports only after sustained frame recovery. Manual dumps are preserved.
- **Streamline:** select the adapter natively before loading NVIDIA hooks, bypass them on AMD/Intel, and retry natively if interposed device creation reports a missing extension.
- **Saves:** align IPC and guest shared-memory clocks to the raw tick epoch. Use XC:DE NS2 v2.0.0 account save/journal defaults (`0xC14000` each), with zero device save allocation. Existing save metadata is not shrunk.
- **Stability:** accept long Windows paths for the extracted RomFS and mod folders, mark unmapped ranges free before removing their host backing, and prevent render-exception reporting from masking the original exception if reporting itself throws.
- **Scheduler:** resolve process names only when logging a boost. The opt-in `[sched] starvation_lean` mode also polls less frequently when idle; the default polling cadence is unchanged.
- **Profiler:** name verified lifted-function frames in a mapless boot executable without guessing names for unrelated native frames.
- **Vulkan memory:** import host allocations using memory types compatible with both the pointer and the buffer. Cached host imports and adaptive VMA default-pool block sizes are opt-in; the dedicated streaming texture pool is unchanged.
- **Experimental:** opt-in scene alignment keeps half-size effects proportional on known XC1 resolution rungs. See [build options](BUILD.md) for opt-in ThinLTO/CX16 and lean Zig compilation. None of these options changes the default settings.
- Related hardening for issues #4 and #6, not confirmed fixes for the public reports. The AMD test build with default settings ran successfully on an RX 9070 XT; this does not validate opt-in AMD compute prewarm. The new stability and scheduler changes have not been packaged or tested in-game.

## 0.0.2

- **Films play with sound.** The runtime is now built with libvorbis and libvpx: pre-rendered films have their audio
  track and VP9 films play (0.0.1 shipped without both).
- **NVIDIA: no more long freezes on the game's compute shaders.** The driver's compiler needs 20 to 40 seconds for each of
  the game's large compute shaders on a cold cache, and that used to happen on the render thread at the first use, for
  example while saving. On NVIDIA they are now compiled once at start on a background thread, without holding any lock the
  render thread needs. The first launch after a driver update spends several minutes (up to about ten) doing this in the
  background. Other GPUs are not affected (`[nvn] compute_prewarm` forces it on or off).
- **Freeze report names the shader.** When the watchdog dumps a freeze, it now lists the shader(s) being compiled.
- **Fixed: the game's dynamic resolution reached the upscaler.** "Lock render resolution" (`[upscale] lock_render_size`) and the
  native render quality did not hold the 3D resolution: the game's lower steps (95 %, 87.5 %, 80 % of the top one) still went to
  DLSS / FSR, and the image went soft and sharp again when they changed (seen at 4K with DLSS). The lower steps are now drawn at the
  size of the top one. The lock is on by default (`[upscale] lock_render_size = 0` turns it off, `render_quality = console` keeps the
  game's dynamic resolution) and works with every upscaler. In heavy scenes it costs a little GPU time, since the game can no longer lower the resolution.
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
