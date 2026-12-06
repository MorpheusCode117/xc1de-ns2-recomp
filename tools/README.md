# tools/

Reusable build, setup and shader tools. One-off scripts from a single investigation belong in the (git-ignored)
`work\` tree. Scripts resolve their paths relative to themselves, so the directory can be copied elsewhere.

## setup/

| file | what |
|---|---|
| `xc1de_setup.py` | the first-run program: doctor, sources, runtime build (checkout) or bundled tools (package), extract the `.nup`, lift, link, shaders, prefill |
| `xc1de-env.ps1` | puts the build toolchain on `PATH` for the session (set `XC1DE_ENV` to it) |
| `doctor.ps1` | what this machine is missing, checked against `deps.lock.json`; `-Json` for the launcher |
| `check-env.ps1` | whether the toolchain is complete; repairs the Python packages it can copy locally |
| `deps.lock.json` | the pinned external sources and their hashes |

See [setup/README.md](setup/README.md).

## analysis/

| file | what |
|---|---|
| `nup_extract.py` | list (`--list`), verify (`--verify`) or unpack (`--tid <title id> --part exefs\|romfs --out <dir>`) a `.nup` |

## build/

| file | what |
|---|---|
| `build.ps1` | lift the NSO modules (`-LiftOnly` stops before the clang-cl compile the install path does not use) |
| `build-release.ps1` | the release split: `xc1de_rt.dll` plus a Zig-linked `xc1de_boot.exe` |
| `build-boot.ps1` | the monolithic exe, diagnostics only |
| `guest-symbols.ps1` | writes the `.names` sidecar from the lift's symbol tables |
| `make-package.ps1` | assembles the portable tree: launcher, runtime DLL, the tools that compile the lifted code, the setup program. Contains no game file |
| `verify-package.ps1` | checks a package tree, or an install made from one |
| `new-test-install.ps1` | unpacks a release zip into a test folder and holds it to the same checks |
| `PACKAGE-README.txt` | the readme that ships inside the package |

`build-shaders.ps1` and `patch-shaders.ps1` are older scripts from the fork; the shader flow is in
[shader/cache/README.md](shader/cache/README.md).

## run/

| file | what |
|---|---|
| `play.ps1` | starts the game from `config/profiles/<name>.ini` (default `xc1de`). `-Headless`, `-Fps`, `-Dump`, `-Shots`, `-Seconds` for scripted runs |
| `play.cmd` | double-clickable wrapper around `play.ps1` |
| `prefill.ps1` | headless run that collects the shader blocks the cache lacks |
| `fill-cache.ps1` | translates collected blocks and retypes reported samplers, so the next launch is complete |
| `build-stamp.ps1` | writes the build stamp |

## shader/

| file | what |
|---|---|
| `cache/` | extract the game's shaders and build the SPIR-V cache; see `cache/README.md` |
| `patch_ds_samplers.py` | retypes the depth-stencil samplers the console leaves implicit (see `PATCHES.md`) |
| `spv_rename.py` | renames UBO instance names a glslang round-trip produces back to the names NVN binds by |

## lifter/

`apply-patches.ps1` and `patches/`: this project's patches to the nxrecomp lifter. See [lifter/README.md](lifter/README.md).

## perf/

| file | what |
|---|---|
| `capture-prof.ps1`, `prof_report.py` | capture and report GPU pass timings (`[prof] gpu_passes = 1`) |

## mods/

`exefs_patch.py` patches an ExeFS module. The package currently still ships it; it is not part of the supported flow.
