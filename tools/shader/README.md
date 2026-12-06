# tools/shader

Working on the game's own shaders: the translated modules in `<install>\shader_cache\spirv` (or
`xc1de\build\xc1de\shader_cache\spirv` in a source checkout).

Nothing here contains game data. Each tool reads the player's own files or cache and writes next to them.

`cache/` extracts the shaders from the game's RomFS and builds the cache; see `cache/README.md`.
`PATCHES.md` lists every shader modification and how it is reproduced.

## patch_ds_samplers.py

Fixes the one thing the console does and Vulkan cannot: a **float sampler reading a depth-stencil texture's
stencil plane**. On the console the 8-bit value lands in the float register with its bits unchanged. Vulkan has no
such format, so the runtime binds an `S8_UINT` view while the shader declares a float sampler, which is
`VUID-vkCmdDrawIndexed-format-07753` and undefined behaviour. AMD tolerates it; NVIDIA does not.

The tool declares the sampler as `uint` and bitcasts the fetched value back to float, so the bits are identical and
the descriptor is legal.

```powershell
# 1. once, with the probe on: the runtime names every shader that takes that path
$env:NXRT_NVN_DS_DEBUG = 1
.\tools\run\play.ps1

# 2. rewrite those modules in your own cache
python tools/shader/patch_ds_samplers.py --cache <cache>\spirv --log work\logs\play-<stamp>.log
```

Which samplers need it depends on what the game binds at draw time, so it cannot be known statically; the runtime
reports it and the tool reads that report. Each module is backed up as `<hash>.spv.orig` the first time it is
patched. The setup runs this automatically after the prefill.

### What it does to the module

```
OpTypeImage %float ...            ->  a private copy with %uint, so sibling samplers of the same type are untouched
%r = OpImageSample* %v4float ...  ->  %r = OpImageSample* %v4uint ...
                                      %f = OpBitcast %v4float %r   (new; every use of %r now uses %f)
```

Downstream code is untouched: it still sees a `v4float` whose bits are the stencil byte.

## spv_rename.py

Renames `OpName` strings. glslang names a uniform block's instance `<block>_1` when the block and the instance
share a name, and NVN finds a descriptor by the name the translator baked in, so a hand-built module has to be
renamed back before the runtime will use it. When installing a rebuilt shader into a cache, also remove
`spirv.preload.pack` if one exists, because it is read before loose files and shadows them.
