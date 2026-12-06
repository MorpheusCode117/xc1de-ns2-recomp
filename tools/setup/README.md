# tools/setup - the first-run engine

One script that takes the game's `.nup` and an empty folder to a playable install. The launcher (`launcher/`) is only
the view: it runs this and reads `<install>/setup/status.json` back to draw its checklist.

```powershell
python tools\setup\xc1de_setup.py --repo . --install D:\XC1DE --nup D:\dumps\xc1de.nup
python tools\setup\xc1de_setup.py --repo . --install D:\XC1DE --exefs D:\dump\exefs --romfs D:\dump\romfs
```

## Steps

Each step is skipped when its artifact is already there, so a second run is nearly free.

**Package mode** (the runtime and compilers travel with the package):

| step | what it does |
|---|---|
| `doctor` | checks the bundled tools |
| `ingest` | unpacks the `.nup` by title id into `<install>/exefs`, `<install>/romfs` and `<install>/game/dlc/<id>/romfs`, writes `game/dlc/indices.txt`, links `<install>/game/romfs` |
| `lift` | `tools/build/build.ps1`, seven modules |
| `link` | `tools/build/build-release.ps1`: `xc1de_boot.exe` + `xc1de_rt.dll` |
| `shaders` | extracts and translates the game's shaders into `<install>/shader_cache/spirv`, then a short headless prefill collects the few blocks that exist in no file |
| `done` | `setup_state.tsv` and the RomFS link |

**Checkout mode** adds `sources` (nxrecomp from `deps.lock.json`, then `fetch_third_party.ps1`) and `runtime` (the cmake
configures and builds), and has no `shaders` step: run the shader flow from `tools/shader/cache/README.md`.

Title ids used by `ingest`: ExeFS `0400FF500E34A001`, RomFS `0400FF500E34A000`, add-on content `0100FF500E34B001`
(required; the game mounts it as add-on index 1). Build products go under `xc1de/build/xc1de` in a checkout.

## Two things that are load-bearing

**`XC1DE_ENV`.** The toolchain lives in a directory a script puts on `PATH`, so `cmake` is not findable until that
script has run. The engine sources it itself when the variable names it (`tools/setup/xc1de-env.ps1`), because the
alternative is a first-time user meeting `WinError 2` from `subprocess`.

**The RomFS link.** `<install>/game/romfs` is a junction to `<install>/romfs`, and the game is started with the
relative path, which keeps an install movable. Nothing is written into the dump, and the RomFS is linked, never
copied.

## Contract

`<install>/setup/status.json` - `state`, `step`, `steps[]` of `{name, state, seconds, note}`, rewritten atomically on
every change. `<install>/setup/setup.log` holds every command and its output. `<install>/setup_state.tsv` is what the
launcher's own check reads. `<install>/launch.env` holds the switches the game needs (from `GAME_ENV`).

## Related

[../../docs/BUILD.md](../../docs/BUILD.md) is the manual version of these steps.
[../../docs/QUICKSTART.md](../../docs/QUICKSTART.md) is the short one with the failures people hit.
