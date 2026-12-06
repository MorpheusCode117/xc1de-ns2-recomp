# tools/shader/PATCHES.md

Every shader this project modifies, how it is made, and whether a clean build can reproduce it.

**Why this file exists**: a patched shader is a modified copy of the game's own module, so it cannot be published.
A clean build gets only what a tool can regenerate from the player's own cache.

## Made by a tool (reproducible)

### The stencil-plane samplers - `patch_ds_samplers.py`

Some fragment shaders read a depth-stencil texture's **stencil plane** through a **float** sampler. The console lets
the 8-bit value land in the float register with its bits unchanged; Vulkan cannot, and an `S8_UINT` view against a
float sampler is `VUID-vkCmdDrawIndexed-format-07753` (AMD tolerates it, NVIDIA does not and can lose the device).

```powershell
$env:NXRT_NVN_DS_DEBUG = 1; .\tools\run\play.ps1
python tools/shader/patch_ds_samplers.py --cache <cache>\spirv --log work\logs\play-<stamp>.log
```

The runtime names the shaders (`ds_debug:` lines with the set and binding); the tool declares the sampler `uint` and
bitcasts the fetched value back to float, so the bits are identical and the descriptor is legal. The setup and
`tools\run\fill-cache.ps1` run it for you.

## Hand-made

None are known for this game. No shader of the XC1 DE cache is edited by hand.

## The rule

Before adding a hand-made patch, ask whether the change can be expressed as a **rule over the player's own cache**
(like `patch_ds_samplers.py`) instead of a file. A rule can be published; a file cannot. If a hand-made patch is ever
added, record here which shader it changes, why, and why it cannot be a rule, and remove it once the reason is gone.
