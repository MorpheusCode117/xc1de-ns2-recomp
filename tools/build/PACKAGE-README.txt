Xenoblade Chronicles: Definitive Edition - Nintendo Switch 2 Edition, static recompilation for Windows
=====================================================================================================

This folder is the player package. It contains no game files: the executable is built on your PC from your own
.nup (Switch 2 Edition, v2.0.0), and the shaders are translated from it.

What changed in this version is in RELEASE-NOTES.md next to this file.

Requirements: Windows 10/11 x64, a Vulkan 1.3 GPU with a current driver, about 16 GB of RAM, about 60 GB of free
disk (the .nup is only read; extraction is about 36 GB, plus the build and caches).

Start here
----------
1. Run  xc1de-launcher.exe
2. Choose your .nup file.
3. Press "Set up". The first setup takes a long time: it extracts the game, recompiles its code, links it,
   and translates the shaders. The step list and the log keep moving; it is not hung.
4. Press "Play".

Controls: left mouse / E / Enter = A, Space / Esc = B, Tab = Plus, WASD or arrows = move, IJKL = camera,
gamepad supported. F1 opens the settings overlay, F10 toggles the FPS counter.

What is in here
---------------
The first time you run the launcher it moves the program files it came with into app/ and leaves everything else
where it is. Program files live in app/, your own files at the root.

  app/tools/python            Python with the lifter inside (nothing to install)
  app/tools/build/zig         the compiler that builds the game
  app/tools/spirv_harness     translates the game's shaders
  app/tools/spirv-val         validates every translated shader
  app/tools/shader-cache      shader extraction and cache builder
  app/tools/cxxfilt           demangles the game's symbol names for crash reports
  app/runtime/                the runtime (NVN/NVN2 -> Vulkan) and its DLLs
  app/engine/                 the setup program (xc1de_setup.py)
  app/xc1de/                  the module hook lists and stub sources the lift reads
  app/third_party/            the recompiler's headers

  xc1de-launcher.exe          the launcher: game file, set up, play, settings
  xc1de_boot.exe              built by Set up (the recompiled game)
  fonts/                      the face the launcher and the overlay draw with
  licenses/                   our licence and every third-party one

xc1de_rt.dll, xc1de_rt.map and the FFmpeg DLLs also sit at the root beside xc1de_boot.exe, because Windows loads
them from the game's own folder; Set up copies them out of app/runtime. Leave them there. xc1de_rt.map turns
"xc1de_rt.dll+0x1a2b" in a crash report into a function name. xc1de_boot.names is written by Set up from your own
copy of the game and is never shipped.

An update replaces app/ as a whole and swaps the launcher, README.txt, fonts/ and licenses/. Nothing else is
written, moved or deleted: your save, shader cache and extracted game files stay where they are.

Your own files
--------------
An update never reads, moves or deletes anything in this list.

  save/                       your save data
  shader_cache/               translated shaders (built from your game files)
  build/                      what Set up generates: the lift, objects, install manifest
  game/                       the add-on content and the RomFS link
  exefs/ romfs/               the extracted game files
  work/                       scratch: prefill logs, reports
  work/logs/                  play logs, one per session
  setup/                      the setup's own state and logs
  nxrt.ini controls.ini       the runtime settings and your controls
  launch.env                  the switches the game needs, written by Set up
  nxrt.log                    the runtime log of the last session
  setup.log                   the log of the last Set up

Every path here is relative to this folder, so the whole thing can be moved or renamed and the game still finds
its saves.

FSR 3
-----
The launcher can download AMD's amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll into
upscalers\fsr3 beside the exe. Pick FSR 3 in the F1 overlay afterwards.

If something goes wrong
-----------------------
Attach setup\setup.log and the newest file in work\logs\ to the issue, with your GPU and driver version.
See docs/TROUBLESHOOTING.md in the source repository for the usual causes.

Legal
-----
Independent, non-commercial fan project, unaffiliated with Nintendo or MONOLITH SOFT. GPL-3.0-or-later.
You must own the game and dump it yourself; no game files, keys or shader caches are included.
