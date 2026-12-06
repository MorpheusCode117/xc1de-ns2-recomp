# Project invariants

Three rules the project holds itself to. Breaking one has cost a session's work, a corrupted cache or a lost build.

## 1. The game runs in a single instance, owned by the operator

The game runs on the operator's machine, in one instance, and the operator decides when it starts and stops.
Automation must not terminate or restart it. Reading logs and snapshots is always fine. An experiment that needs a
different launch configuration is prepared as a command and run by the operator. After the process exits, wait about
25 seconds before the next launch: the runtime releases its memory mapping lazily, and an early relaunch fails with
`MapViewOfFileEx error 487`. Linking while the game runs fails with `permission denied`.

## 2. The shader cache is append-only

The translated shader cache (`<install>\shader_cache\spirv`) is only ever added to. It is not rebuilt or deleted
wholesale: a rebuild costs the whole corpus (about 11.8k shaders, a long translation) and can shadow hand-edited
`.spv` files. If a shader changes, translate the affected hashes and replace those entries. The extract and
translate scripts only translate what is missing, so re-running them is safe.

## 3. No game data, lifted code, shader cache or keys are committed or released

The repository contains tooling, runtime code and documentation only. The game's files, the C++ the lift produces
from them, the shader cache built from them and any key material stay on the machine that owns the game.
Game-derived builds (`xc1de_boot.exe` and the lifted module libraries) are not distributed: the release package ships
only the launcher, the generic runtime and the build toolchain, and anything embedding lifted game code is built
locally from the player's own `.nup`. `.gitignore` excludes `xc1de/game/`, `xc1de/build/`, `work/`, `*.nup` and
`*.ard`/`*.arh`.

### Where the rule has an edge: the hook tables

`xc1de/sites/sites-<module>.txt` is tracked, and it lists addresses inside the game. They stay public because without
them the lifter emits no hooks at all, and a fresh clone builds a binary that runs but cannot be diagnosed.

The line is **bytes**. An `entryhook` or `midhook` line is an address and a name: no game bytes. A `patch` line
carries the instruction word it expects and the one it writes, which is the game's own code, so patch lines belong
only in the untracked `xc1de/build/sites-<module>.txt`.

### Where the rule has an edge: the runtime's linker map

`xc1de_rt.map` ships in a package because nearly every frame of a crash report is inside `xc1de_rt.dll`, and the
exe is Zig-linked with no map of its own. It is the symbol table of our own binary: names and addresses of code we
ship anyway, no game bytes. Check that it holds no paths, no lifted `f_<VA>` names and no dump identifiers before
changing how it is produced.
