# Known issues and roadmap

State: the game boots, reaches the title menu and plays at 60 fps; FSR 3 works. This is a milestone, not a finished
port. Nothing here has been validated beyond that.

## Known issues

- **Missing shaders.** About 99.7% of the game's shaders are extracted from its files. A few exist in no file and are
  collected at run time (`NXRT_NVN_DUMP_MISSING`), so a new area can render with gaps until the next launch.
- **Texture and cinematic effect errors.** Some textures and cinematic effects may still be wrong. They have not been
  catalogued.
- **NVIDIA compute shaders.** The driver's compiler is very slow on the game's large compute shaders on a cold cache
  (20 to 40 seconds each, nothing wrong with the shaders themselves). 0.0.2 builds them in the background at start; until
  that has finished on a new driver or after clearing the cache, the first use of one can still stall that frame.
- **Hardware coverage.** Testing is limited; per-vendor GPU and driver results are not recorded yet.
- **Frame generation** options exist in the runtime but have not been validated for this game.
- **Stencil samplers on NVIDIA** (`VUID-vkCmdDrawIndexed-format-07753`) rely on `tools/shader/patch_ds_samplers.py`
  being run on the player's own cache; see `tools/shader/PATCHES.md`.

## Roadmap

- Catalogue and fix the remaining texture and effect problems, with a log and screenshot for each.
- Shrink the set of shaders that exist in no file, or make their collection part of normal play.
- Record results per GPU vendor and driver.
- Re-find the game-specific hooks in `main` (frame boundary, frame rate, native resolution): `xc1de/sites/sites-main.txt`
  is empty on purpose, and the `main`-relative hooks in `xc1de_boot.cpp` stay disarmed (they target a different
  binary; `XC1DE_ARM_XC1DE_MAIN_SITES` forces them and is only useful for A/B tests).
- Finish renaming internal identifiers that still carry a `301` suffix (`opus301.cpp`, `audio301.cpp`,
  `XC1DE_301_*` switches) in one mechanical pass, so the launcher, scripts and `launch.env` stay consistent.
- Host the pinned nxrecomp tarball referenced by `tools/setup/deps.lock.json` under this project's own releases
  (it currently points at the upstream project's release) and re-check its sha256.

## Debug aids

- `XC1DE_FS_TRACE=1` with `NXRT_LOG_LEVEL=info` logs every `nn::fs` path and mount; read `work/logs/play-*.log`.
- `[gfx] validation = 1` and `[gfx] log_fps = 1` in `nxrt.ini`; see [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md).
