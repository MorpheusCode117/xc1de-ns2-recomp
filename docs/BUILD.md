# Building

Windows x64 only. The build has three parts: the runtime (C++/Vulkan, `xc1de_rt.dll`), the lifted game code (the
NSO modules translated to C++), and the boot executable that links them. Players do not need any of this: the
launcher runs the same steps with bundled tools (see [QUICKSTART.md](QUICKSTART.md)).

The toolchain is described in [ENVIRONMENT.md](ENVIRONMENT.md). This page is the manual path.

## 1. Toolchain

Put the tools on `PATH` for the session by dot-sourcing the environment script:

```powershell
$env:XC1DE_ENV = "$PWD\tools\setup\xc1de-env.ps1"
. $env:XC1DE_ENV
```

It adds LLVM (`clang-cl`), CMake, Ninja, the Vulkan SDK, .NET, MSVC/Windows SDK variables, Zig (`XC1DE_ZIG`) and
FFmpeg (`NXRT_FFMPEG_DIR`). It has hard-coded install locations; edit it if yours differ. Run
`pwsh -NoProfile -File tools\setup\check-env.ps1` to see what is missing.

The release link also needs **libvpx** and **libvorbis** (vcpkg, `x64-windows-static`, found through `VCPKG_ROOT`).
Without libvorbis the film player's audio track never ends and cutscenes can hang; set `NXRT_ALLOW_NO_VORBIS=1` only
for a deliberately silent test build.

## 2. Sources that are not checked in

| what | how |
|---|---|
| `third_party/nxrecomp` (the lifter) | pinned in `tools/setup/deps.lock.json`; `python tools\setup\xc1de_setup.py` fetches it in checkout mode. Do not `git clone` upstream: the pinned commit is gone from it. |
| lifter patches | `pwsh -File tools\lifter\apply-patches.ps1` applies `tools/lifter/patches/` (Switch 2 instructions, the `xc1dens2` game profile) |
| `third_party/deps` (SDL3, Vulkan-Headers, volk, VMA, ImGui, zstd, dav1d) | fetched by CMake on first configure |
| ASTC / BC7 encoders | `pwsh -File third_party\fefw-recomp\tools\textures\scripts\fetch_third_party.ps1` |
| Ryujinx shader translator | `pwsh -File third_party\fefw-recomp\tools\shaders\scripts\setup_ryujinx.ps1`, then `dotnet build third_party\fefw-recomp\tools\shaders\harness\SpirvHarness.csproj -c Release` |

## 3. Your game files

Unpack the three packages of your `.nup`. Nothing is downloaded by this repository.

```powershell
python tools\analysis\nup_extract.py --nup D:\dump\xc1de.nup --list      # packages in the file
python tools\analysis\nup_extract.py --nup D:\dump\xc1de.nup --verify    # check every extent and SHA-256

# ExeFS: main, sdk, subsdk0..3, rtld, main.npdm
python tools\analysis\nup_extract.py --nup D:\dump\xc1de.nup --tid 0400FF500E34A001 --part exefs `
    --out xc1de\game\xc1de\0400FF500E34A001\exefs
# RomFS (about 15 GB)
python tools\analysis\nup_extract.py --nup D:\dump\xc1de.nup --tid 0400FF500E34A000 --part romfs --out D:\xc1de-romfs
# Add-on content (about 21 GB, required)
python tools\analysis\nup_extract.py --nup D:\dump\xc1de.nup --tid 0100FF500E34B001 --part romfs `
    --out xc1de\build\xc1de\game\dlc-xc1de\0100ff500e34b001\romfs
```

The add-on root (`dlc-xc1de`) also needs an `indices.txt` containing the line `1` beside the id folder (the game
mounts the add-on as index 1); `xc1de_setup.py` writes it in `write_dlc_index`. `zstandard`
(`pip install zstandard`) is needed only for compressed packages.

## 4. Build

### 4.1 Lift the modules

The lifter profile is `xc1de/recomp/xc1de/config.py` (title `0100FF500E34A000`, seven modules). Hook tables are in
`xc1de/sites/`.

```powershell
.\tools\build\build.ps1 -Exefs xc1de\game\xc1de\0400FF500E34A001\exefs -Run:$false -LiftOnly `
    -Modules 'main,sdk,subsdk0,subsdk1,subsdk2,subsdk3,rtld' `
    -LiftDir xc1de\build\xc1de\lift -ObjDir xc1de\build\xc1de\obj -LibDir xc1de\build\xc1de\lib
```

`-LiftOnly` stops after the lift and the guest-name sidecar; the next step compiles the lifted code itself.

### 4.2 Link the runtime DLL and boot executable

```powershell
.\tools\build\build-release.ps1 -LiftDir xc1de\build\xc1de\lift
```

Writes `xc1de\build\release`: `xc1de_rt.dll` (the runtime), `xc1de_rt.map` (its linker map, used to name frames in a
crash report), `xc1de_boot.exe` (a stub linked by Zig against the lifted code), `xc1de_boot.names`, and the five FFmpeg
DLLs the runtime imports. Zig must be on `PATH` or in `XC1DE_ZIG`. `xc1de_boot.exe` imports `xc1de_rt.dll`; both
must sit together.

For local A/B builds, `-RuntimeThinLto` enables ThinLTO and CX16 in the x64 Release DLL only (clang-cl and lld-link;
CMake: `-DXC1DE_RUNTIME_THINLTO=ON`). The normal build leaves it off. Use a separate `-DllBuildDir` to keep both DLLs.
Set `$env:XC1DE_ZIG_LEAN = '1'` before either the release build or packaged setup to compile lifted C++ with
`-g0 -fomit-frame-pointer`. This keeps Windows unwind information and does not change the CPU variant or the lifter.
Unset the variable to switch back. The two modes do not share objects or precompiled headers; packaged setup also
relinks the boot executable when the mode changes.

`tools\build\build-boot.ps1` links a single monolithic exe instead. It is for diagnostics only; nothing ships it.

### 4.3 Shaders

Shaders are extracted from the game's own files and translated offline into `<cache>\spirv`, keyed by the shader
hash. Three steps:

```powershell
# 1. pull every shader block out of the RomFS and the add-on RomFS (about 11.8k blocks)
python tools\shader\cache\extract_xc1de.py --romfs D:\xc1de-romfs --romfs <dlc romfs> --out work\blocks

# 2. translate them (Ryujinx translator + spirv-val) and install the cache
python tools\shader\cache\build_cache.py --blocks work\blocks `
    --cache xc1de\build\xc1de\shader_cache\spirv `
    --harness third_party\fefw-recomp\tools\shaders\build\bin\Release\net10.0\spirv_harness.exe --jobs 10

# 3. optional: retype the stencil samplers a run reported (NVIDIA validation fix)
python tools\shader\patch_ds_samplers.py --cache xc1de\build\xc1de\shader_cache\spirv --log work\logs\<play log>
```

This covers about 99.7% of the shaders the game uses. A few exist in no file; the game builds them at run time.
They are collected by a headless run (`NXRT_NVN_DUMP_MISSING`, or `tools\run\prefill.ps1`, or
`tools\run\play.ps1 -Dump`) and translated with `tools\run\fill-cache.ps1`. Blocks the translator rejects are
skipped. New areas can still ask for unseen shaders; they are collected when the game exits, so the next launch has
them.

Do not delete the cache to "rebuild" it: translation is slow and the cache is keyed by hash. Re-run the steps above;
they translate only what is missing.

## 5. Run

```powershell
.\tools\run\play.ps1 -Profile xc1de
```

`config/profiles/xc1de.ini` holds the paths and switches (exe, working directory, ExeFS, RomFS, add-on folder, save
folder, shader cache). Edit its `romfs` line to point at your own RomFS folder. `play.ps1` also takes `-Fps`,
`-Headless`, `-Dump` and `-Seconds`. Game switches come from `tools/setup/xc1de_setup.py --emit-env`, the same list a
package writes into `launch.env`. Logs go to `work\logs\play-<time>.log`.

## 6. Package

```powershell
pwsh tools\build\make-package.ps1 -Out D:\dist\xc1de-package
pwsh tools\build\verify-package.ps1 -Path D:\dist\xc1de-package
```

`make-package.ps1` assembles the portable folder: launcher, runtime DLL, embeddable Python with the lifter, the shader
harness, `spirv-val`, Zig, licences. It contains no game data.

## 7. Notes

- Never commit `xc1de/game/**`, `xc1de/build/**` or `work/**`: they hold game data and multi-GB build products
  (`.gitignore` covers them).
- The game is single-instance. After it exits, wait about 25 s before starting it again, and close it before linking.
