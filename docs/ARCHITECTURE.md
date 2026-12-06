# Architecture

How a retail Switch 2 build of *Xenoblade Chronicles: Definitive Edition* (v2.0.0) becomes a native Windows program.

```
ExeFS (NSO modules) --nxrecomp lift--> C++ --Zig--> lifted libraries --+
                                                                        +--> xc1de_boot.exe
runtime (fefw-recomp: kernel, services, NVN/NVN2 -> Vulkan) = xc1de_rt.dll --+
        |
        +- NVN calls --> command replay --> Vulkan        shaders: SASS --> SPIR-V (offline harness)
```

## The lift

The game's NSO modules (`main`, `sdk`, `subsdk0..3`, `rtld`) are translated to C++ ahead of time by
[nxrecomp](https://github.com/drakolordx7/nxrecomp) (ARM64 to C++). The lifter profile is
`xc1de/recomp/xc1de/config.py`: module list, build ids and load bases for program `0400FF500E34A001`. The patches
this project applies to the lifter (Switch 2 instruction families, the game profile) are in `tools/lifter/patches/`.
Hook sites are listed in `xc1de/sites/`.

The lifted C++ is compiled and linked with the bundled Zig into `xc1de_boot.exe`, a small stub that imports
`xc1de_rt.dll`. Game-specific boot glue is `xc1de/src/xc1de_boot.cpp`; the Opus and audio hooks are
`opus301.cpp` and `audio301.cpp` (the `301` in these names is a historical suffix).

## The runtime

`third_party/fefw-recomp` is a vendored fork of the `fefw-recomp` Switch runtime (see its
[MODIFICATIONS.md](../third_party/fefw-recomp/MODIFICATIONS.md) and [UPSTREAM.md](../third_party/fefw-recomp/UPSTREAM.md)).
It provides what the console would:

- **kernel**: SVCs, memory (the Switch 2 address space), threads, handles.
- **services**: filesystem (RomFS, saves), display, input, audio, add-on content (`aoc`), time.
- **NVN / NVN2**: the game's graphics API is replayed, not re-implemented. The guest's command stream is recorded
  and executed against Vulkan.

The game module is `third_party/fefw-recomp/runtime/games/xc1dens2`. The game mounts its add-on content as `aoc`
index 1, so the runtime serves it from `[aoc] dir`.

## Textures

The game's textures are ASTC, which desktop GPUs do not support. The runtime transcodes them to BC7 (astc-encoder and bc7enc_rdo, fetched by `fetch_third_party.ps1`).

## Shaders

Shaders are translated offline from NVN2 SASS to SPIR-V by Ryujinx's translator plus this project's own front end for
the newer instruction set, then checked with `spirv-val`. The setup extracts every shader from the game's own files
(`tools/shader/cache/extract_xc1de.py`, about 11.8k blocks, about 99.7% coverage) and translates them into
`<install>/shader_cache/spirv`. The few that exist in no file are collected by a short headless run and translated the
same way. The game never waits for a translation at run time; only the driver's pipeline compile happens on first use.

## Upscaling

The built-in TAAU is the default. AMD FSR 3 is loaded from `upscalers\fsr3`, and DLSS goes through NVIDIA Streamline
(`[dlss] upscaler`). `[upscale] render_quality` sets the internal resolution.

## Setup

`tools/setup/xc1de_setup.py` ties the above together for a player: extract from the `.nup`, lift, link, shaders,
prefill. The Tauri launcher in `launcher/` drives it and starts the game.

## Repository layout

| path | what |
|---|---|
| `xc1de/` | the game-specific half: boot glue, lifter profile, hook tables |
| `third_party/fefw-recomp/` | the runtime fork (GPL-3.0), including the shader harness and texture tools |
| `launcher/` | the Tauri launcher (`xc1de-launcher.exe`) |
| `tools/setup/` | first-run setup, environment checks, pinned dependencies |
| `tools/build/` | lift, link, packaging scripts |
| `tools/run/` | start the game from a profile, collect missing shaders |
| `tools/analysis/` | `.nup` extraction |
| `tools/shader/` | shader extraction, cache building, sampler patch |
| `tools/lifter/` | patches for the lifter |
| `config/` | `nxrt.ini` template, key table, run profiles |
| `docs/` | this documentation |
