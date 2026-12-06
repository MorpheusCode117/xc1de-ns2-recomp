# Xenoblade Chronicles DE Recomp launcher

Tauri 2 launcher for the Xenoblade Chronicles: Definitive Edition (Nintendo Switch 2 Edition) static recompilation. It ships no game
files and never writes to your .nup. It unpacks your own `.nup` into the install folder (`nup_dump/`), runs the setup engine
(`xc1de_setup.py`) on your PC, and starts `xc1de_boot.exe` with the game's `game/romfs` and `game/dlc` folders.

- Build: `npm install`, then `npm run tauri build -- --no-bundle`; the exe is `src-tauri/target/release/xc1de-launcher.exe`.
- Development: `npm run tauri dev`; `cargo test` in `src-tauri` runs the unit tests.
- Setup state is read from `<install>/setup/status.json`, so a paused setup continues where it stopped. The full log is `setup.log`
  in the same folder.
- Settings edit `nxrt.ini` in the install folder (graphics, upscaler, frame rate); `launch.env` is read at Play.
- The icon is drawn by `icon/make_icon.py` (no outside artwork); `npx tauri icon icon/icon.png -o src-tauri/icons` makes the sizes.
