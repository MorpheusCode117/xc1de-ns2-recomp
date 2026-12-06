# Hook sites

The addresses the lifter turns into hooks, so that the `hook_add_entry` calls in `xc1de/src/xc1de_boot.cpp` have
somewhere to fire. One file per module.

| file | what it carries |
|---|---|
| `sites-main.txt` | empty on purpose: the `main`-relative sites of the fork's other binary point at unrelated code here. They have to be re-found in this game's `main` (frame boundary, frame rate, native resolution) before any is added |
| `sites-sdk.txt` | the `nn::os` thread manager constructor and the VAMM address-region initialiser (they read state the console's boot loader would have set up), plus `nn::fs` path and mount functions for tracing |
| `sites-rtld.txt` | a few `rtld` helpers |

## How they are used

`tools/build/build.ps1` passes `--sites` to the lifter for every module, in this order:

1. `xc1de/build/sites-<module>.txt`: yours, if you made one; it wins, so local experiments never touch this folder;
2. `xc1de/sites/sites-<module>.txt`: this folder.

Without `--sites` the lifter emits no `nx_hook_entry` at all, and every hook in `xc1de_boot.cpp` silently does
nothing, which is why these files ship with the repository instead of living in the git-ignored build tree. After
editing one, delete `<lift>\<module>\.base` or the lift is not redone.

## Format

```
entryhook <address>     # called when the function is entered
midhook   <address>     # called mid-function, where a return address is on the stack
```

Addresses are the guest's virtual addresses (`0x71xxxxxxxx` for `main`, `0x75` for `sdk`, `0x77` for `rtld`).

**ASCII only.** The lifter reads this file with the system's locale encoding; a non-ASCII byte, even in a comment,
fails the lift with a `UnicodeDecodeError`.

## What is deliberately not here

`patch` lines. A `patch` line carries the original instruction word of the game, and this repository contains no game
bytes. If you need one, put it in `xc1de/build/sites-<module>.txt` (git-ignored):

```
patch <address> <original-word> <new-word>   # the lifter checks the original before replacing it
```
