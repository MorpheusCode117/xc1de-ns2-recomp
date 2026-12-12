# Contributing

Thanks for helping. Issues, logs and small, tested pull requests are all welcome.

## Reporting a problem

Open an issue from one of the templates (bug, regression, enhancement) and include:

- the version you ran (the `0.0.x` of the package, or the commit),
- your GPU, driver version, Windows version, and the upscaler / frame generation you use (TAAU, DLSS, FSR, native),
- the newest `work\logs\play-<time>.log` (and its `.err.txt` if there is one), and `<install>\setup\setup.log` for a Set up problem,
- for a visual problem: where in the game, what you see and what you expected, ideally with a short video.

If you can, say whether it still happens with the built-in upscaler (`[dlss] upscaler = taau`) and in a window instead of borderless fullscreen: that separates renderer bugs from upscaler ones.

**Never attach game files** (ExeFS, RomFS, `.nup`, shader caches, saves).

## Building

See [docs/ENVIRONMENT.md](docs/ENVIRONMENT.md) and [docs/BUILD.md](docs/BUILD.md). In short:

```powershell
.\tools\setup\doctor.ps1            # what this machine is missing
.\tools\build\build-release.ps1     # runtime DLL + boot executable
```

## Before you open a pull request

- Read [docs/INVARIANTS.md](docs/INVARIANTS.md).
- **Never commit game-derived data**: no NSO, RomFS or add-on content, lifted C++, compiled objects or binaries, shader caches, keys or saves. `tools/ci/check_no_game_data.py` checks it, and the pull request check runs it.
- One change per pull request and one atomic commit per change, so each can be reviewed, tested and reverted alone. Commit messages are one short line in English.
- If you modify anything under `third_party/fefw-recomp/`, add a row to [third_party/fefw-recomp/MODIFICATIONS.md](third_party/fefw-recomp/MODIFICATIONS.md) (GPL-3.0 requires it).
- Add a test for the behaviour you change when it can run without the game (`python -m unittest discover -s tools/tests -p "test_*.py"`; the runtime has its own ctest suite), and run the tests of what you touched.
- Say which GPU, driver and upscaler you tested on, and give measured numbers (fps, frame times, log lines). Say what you could not test (AMD, Intel, a real pad, 4K).
- When you take code from another project, say where it comes from in the commit and in `MODIFICATIONS.md`, and keep its licence.

## Code organisation

- `xc1de/`: game-specific boot code, hook and site tables, module config, split-DLL build.
- `third_party/fefw-recomp/`: the Switch OS and NVN to Vulkan runtime (patch log in `MODIFICATIONS.md`).
- `launcher/`: the Tauri launcher.
- `tools/`: build, setup, shader and analysis tooling, with tests in `tools/tests/`.

## Licence

This project is **GPL-3.0-or-later**; by contributing you agree to license your work under the same terms. Third-party components keep their own licences, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and [third_party/fefw-recomp/MODIFICATIONS.md](third_party/fefw-recomp/MODIFICATIONS.md).
