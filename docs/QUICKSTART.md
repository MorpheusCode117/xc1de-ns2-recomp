# Quickstart

From your own `.nup` to the title screen. If a step fails, see [Common failures](#common-failures).

## What you need

| you need | why |
|---|---|
| your own `.nup` of *Xenoblade Chronicles: Definitive Edition - Nintendo Switch 2 Edition* (v2.0.0) | the only game input; nothing is distributed with this project |
| Windows 10/11 x64 | |
| a Vulkan 1.3 GPU with a current driver | the runtime renders through Vulkan |
| about 16 GB of RAM | the runtime's memory limit is 24 GB of virtual address space |
| about 60 GB of free disk | the `.nup` is only read; extraction is about 36 GB, plus the build and caches |

The `.nup` holds three packages the setup uses: the ExeFS (`0400FF500E34A001`), the RomFS (`0400FF500E34A000`,
about 15 GB) and the add-on content (`0100FF500E34B001`, about 21 GB). The add-on content is required: the game
mounts it as add-on index 1 and stops at boot without it.

## Using the release package

The release package needs nothing else installed: no MSVC, Python, .NET or Zig.

1. Unzip the package anywhere and run `xc1de-launcher.exe`.
2. Choose your `.nup` file.
3. Press **Set up**. The first setup takes a long time (extraction, lift, compile, shader translation). The step
   list and the log keep moving; it is not hung.
4. Press **Play**.

Setup does this, in order:

1. Extracts the ExeFS, RomFS and add-on content from the `.nup` (`tools/analysis/nup_extract.py`).
2. Lifts the ARM64 NSO modules to C++ with nxrecomp and links `xc1de_boot.exe` + `xc1de_rt.dll` with the bundled Zig.
3. Extracts every shader from the game files (about 11.8k blocks) and translates them into
   `<install>/shader_cache/spirv`.
4. Runs a short headless prefill that collects the few shaders that exist in no file.

If a step stops, read `<install>/setup/setup.log`.

### Install layout

```
<install>/exefs                      the game's NSO modules
<install>/romfs                      the game's RomFS
<install>/game/romfs                 junction to the RomFS
<install>/game/dlc/<16-hex id>/romfs add-on content (id 0100ff500e34b001)
<install>/game/dlc/indices.txt       add-on index list ("1")
<install>/shader_cache/spirv         translated shaders
<install>/launch.env                 switches the game needs, written by setup
<install>/nxrt.ini                   runtime settings
<install>/mods/<mod>                 mod folders (see MODS.md)
```

Saves go to `save/` next to the launcher. The folder can be moved or renamed; paths inside it are relative.

### Optional: FSR 3

Press the launcher's FSR 3 button to download AMD's `amd_fidelityfx_loader_vk.dll` and
`amd_fidelityfx_upscaler_vk.dll` into `upscalers\fsr3` beside the exe. Then pick FSR 3 in the F1 overlay. DLSS is
selected with `[dlss] upscaler` in `nxrt.ini` and needs NVIDIA's Streamline DLLs (see
[SETTINGS.md](SETTINGS.md)).

## Building from source

Use this if you work on the project. The release package does the same steps with bundled tools.

```powershell
# toolchain on PATH for this session (LLVM, CMake, Ninja, Vulkan SDK, dotnet, Zig, FFmpeg)
$env:XC1DE_ENV = "$PWD\tools\setup\xc1de-env.ps1"
. $env:XC1DE_ENV

# one-shot: doctor, sources, runtime, extract, lift, link
python tools\setup\xc1de_setup.py --repo $PWD --install D:\xc1de-install --nup D:\dump\xc1de.nup
```

This path does not translate shaders. For the shader cache, and for the manual step-by-step flow, see
[BUILD.md](BUILD.md).

## Controls

| action | keyboard / mouse | gamepad |
|---|---|---|
| A (confirm) | left mouse, `E`, `Enter` | A |
| B (back) | `Space`, `Esc` | B |
| Plus | `Tab` | Plus |
| Move | `WASD` / arrow keys | left stick |
| Camera | `IJKL` | right stick |
| Settings overlay | `F1` | |
| FPS counter | `F10` | |

Bindings are in `controls.ini` and can be changed from the F1 overlay.

## Common failures

| symptom | cause |
|---|---|
| setup stops at ingest, "the exefs could not be unpacked" | the file is not the game's `.nup`, or it is truncated; `python tools\analysis\nup_extract.py --nup <file> --verify` checks every extent |
| setup stops at ingest, add-on content missing | the `.nup` has no `0100FF500E34B001` package; the game cannot boot without it |
| setup stops at prefill | usually a GPU driver older than Vulkan 1.3; see [TROUBLESHOOTING.md](TROUBLESHOOTING.md) |
| the window opens and closes | read `work\logs\play-<time>.log`; a missing RomFS or add-on path is the usual cause |
| `MapViewOfFileEx error 487` | the previous instance has not released its memory yet; wait about 25 s |

## Where to go next

- [BUILD.md](BUILD.md): the step-by-step build and the shader cache
- [COMPATIBILITY.md](COMPATIBILITY.md): what works and known issues
- [TROUBLESHOOTING.md](TROUBLESHOOTING.md): the game runs but looks or behaves wrong
- [ENVIRONMENT.md](ENVIRONMENT.md): the toolchain in detail
