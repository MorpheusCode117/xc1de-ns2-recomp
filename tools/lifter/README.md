# The recompiler patches

`third_party/nxrecomp` is a **git-ignored checkout** of the upstream recompiler, pinned in
`tools/setup/deps.lock.json`. Do not `git clone` upstream: the pinned commit is no longer fetchable there. This
project changes that tree, and those changes live here as patch files so they are reviewable and reproducible.

```powershell
pwsh -File tools/lifter/apply-patches.ps1          # apply what is missing (idempotent)
pwsh -File tools/lifter/apply-patches.ps1 -Check   # report only; exit 1 if something is missing
```

| patch | what |
|---|---|
| `0001-ns2-instructions.patch` | the Switch 2 program uses instruction families the Switch 1 build does not: ARMv8.3 pointer authentication and MTE (as no-ops, pointers stay plain pointers), ARMv8.1 `LDAPR` acquire loads, and half-precision SIMD lanes. Also wraps two CFI values to the widths of `NxCfiRow`, which the parser hands over out of range. |
| `0002-xc1dens2-game-profile.patch` | the game profile the lifter needs for this title. The profile the build actually reads is `xc1de/recomp/xc1de/config.py` (program `0400FF500E34A001`, seven modules, load bases, build ids). |

## What is NOT a patch

The recompiler's own build also needs `recomp/scripts/nx_env.cmd` and a `clang-cl.cmake` that finds LLVM. Those name
local tool paths and are machine setup, not project changes, so this repository does not carry them. The install path
here does not need them: it lifts with `tools/build/build.ps1` and links with Zig.

## Adding one

Change the checkout, then `git -C third_party/nxrecomp diff -- <paths> > tools/lifter/patches/000N-<name>.patch`
(for new files, `git add -N` them first so the diff carries them, then `git reset` to leave the index alone).
