# Vegas Shader Light

**A lighter build of [Vegas Shaders](https://github.com/adeesababa/VegasShaders) 1.1.5 for Fallout: New Vegas**, made
to run on the game's own Direct3D 9. It keeps the Vegas Shaders lighting, materials, sky and post-processing, drops
the parts this build does not use, and makes several effects cheaper on the GPU.

It is an unofficial fork: it is not made, endorsed or supported by the Vegas Shaders or New Vegas Reloaded authors, so
please report problems with it in this repository's issues, not in their channels.

## What is different from Vegas Shaders 1.1.5

Every change is its own commit in this repository's history, with the reasons in its message.

- **Native Direct3D 9 only.** The DXVK loader, the Vulkan passes, FSR / DLSS upscaling and HDR output are not built.
  DXVK is neither needed nor used.
- **Removed:**
  - ray tracing and the sun and lamp shadow maps;
  - GunFX, lit particles, GPU particles, gear weather, world surface, Dream and the material SSS prototype;
  - the weather and water effects: Wet World and its cover map, puddles, wetness, rain, snow, snow accumulation,
    underwater, water lens and the water surface shaders (the game draws its own water).
- **Cheaper:** the volumetric clouds and the sky layers, the grass, the object and first-person motion buffers, TAA
  (it resolves through the frame chain without full-screen copies) and the ambient occlusion.
- **Lighter on the main thread** (1.1): an object's material rule, class and `_rmaos` map, and a texture's plant, tree
  and `_rmaos` answers, are worked out once a frame instead of at every lamp pass; shader constant uploads are
  compared with SSE2; the menu does no work while closed; the ForwardLightKill test hooks are installed only when on.
- **Fixed:** the checkered cloud shadow on faces, coats and other curved surfaces.
- **Settings** are read only from the `VegasShaders.*.toml` files, never from an old `NewVegasReloaded.dll.toml`.

## Requirements

- Fallout: New Vegas (1.4.0.525) with [xNVSE](https://github.com/xNVSE/NVSE).
- LOD Flicker Fix and Vanilla Plus Terrain (the game closes with a message if one is missing).
- Recommended: [JIP LN NVSE](https://github.com/jazzisparis/JIP-LN-NVSE).

## Install

There is no packaged release yet: build the DLL (below) and copy the files by hand, with the game closed.

| What | From this repository | To (in `Data`) |
|---|---|---|
| plugin | the build's `VegasShaderLight.dll` (and `.pdb`) | `NVSE\Plugins\` |
| defaults, Max Quality, material table | `resource\VegasShaders.defaults.toml`, `.maxquality.toml`, `.materials.txt` | `NVSE\Plugins\` |
| shaders | `src\hlsl\NewVegas\Shaders\`, `Effects\` | `Shaders\VegasShaders\Shaders\`, `Effects\` |
| textures | `resource\Textures\` | `Textures\` |

Your settings are written to `NVSE\Plugins\VegasShaders.toml` on the first Save. Presets, variants and menu skins live
in `Data\VegasShaders\`, the logs in `VegasShaders-Logs\` in the game folder. Press <kbd>O</kbd> in game to open the
menu.

**Coming from Vegas Shaders:** the runtime files keep the Vegas Shaders names, so your `VegasShaders.toml`, presets
and folders keep working. Remove `NVSE\Plugins\VegasShaders.dll` (or untick the Vegas Shaders mod in your mod manager):
only one of the two plugins may load, and a red warning says so while both are there. Replace the shader folder rather
than merging into the old one, and if an effect looks wrong, delete the `Cache` folders inside
`Data\Shaders\VegasShaders\`. Mods that look for the plugin still find it (its xNVSE name stays `NewVegasReloaded`, and
the console commands keep the `NVR` prefix).

## Using it

- <kbd>O</kbd> opens the menu: File (Save, Revert), View (text size, skin), Tools (presets, lighting, dev tools),
  Help (install check, About and credits). Changes apply at once; **Save** keeps them.
- **F10** starts and stops the performance meter; the cost of each effect goes to the log.
- **Bug reports:** attach the log of the session (`VegasShaders-Logs` in the game folder).

## Building from source

Requirements: Visual Studio 2022 (or Build Tools) with the v143 C++ toolset for x86. The D3DX package is restored by
NuGet (`Microsoft.DXSDK.D3DX`). After cloning, fetch the submodules:

```shell
git submodule update --init --recursive
```

Then build `TESReloaded.sln` or `NewVegasReloaded/NewVegasReloaded.vcxproj` (Release, Win32). The plugin comes out as
`NewVegasReloaded\Release\VegasShaderLight.dll`. Shaders are compiled by the game at runtime from `src/hlsl/NewVegas`,
which maps to `Data\Shaders\VegasShaders\`. Each effect's code, settings defaults and notes are in
`src/effects/<Name>/` (index: `src/effects/INDEX.md`). `tests/effect_compile.vcxproj` and
`tests/template_compile.vcxproj` compile the shaders offline.

## Versions

- **1.0** (tag `v1.0`): the native Direct3D 9 build of Vegas Shaders 1.1.5: the removals, the cheaper clouds, sky,
  grass, motion buffers, TAA and ambient occlusion, the cloud shadow fix and the settings file names.
- **1.1** (tag `v1.1`): the main-thread savings for scenes with many draws (lamp-heavy interiors).

## Credits

Vegas Shader Light is a fork of **[Vegas Shaders](https://github.com/adeesababa/VegasShaders)** (adeesababa), which is
based on **New Vegas Reloaded / TESReloaded** by Alessio Tamburini (Alenet), maintained by Llde, with the New Vegas
Reloaded team and contributors (Timeslip, scanti, ShadeMe, Ethatron, GBR, mcfurston, noonemusteverknow, Mathieu U and
others, see [License.md](License.md)).

Vegas Shaders was made with work from:
- [macrimmon12-tech](https://github.com/macrimmon12-tech/TESReloaded10): the fork Vegas Shaders grew from (volumetric
  fog v2, skin and lighting fixes, the first ImGui menu).
- [Conor (mrfury97)](https://github.com/mrfury97): terrain shadow sweep, terrain variation, many lamps, skin work, Pip-Boy
  fit, the game MSAA block.
- [PixelsSquared](https://github.com/PixelsSquared): the Perceptual tone mapper, eye adaptation, cloud moonlight and sky light.
- macintroll: snow accumulation and the snow look, captured normals, lens and underwater shaders.
- Balebandro (Physically-Based-Reloaded): PBR weather scales, the grass size fade.
- VHeyes (mirjomi): fixes including SMAA and the material pass
  ([docs/upstream-cherry-picks.md](docs/upstream-cherry-picks.md)).
- The [Community Shaders](https://github.com/community-shaders/skyrim-community-shaders) team (GPL-3.0): terrain and
  cloud shadows, grass collision, skylighting, LOD blending, terrain variation and the True PBR layout
  ([docs/COMMUNITY-SHADERS-PORTS.md](docs/COMMUNITY-SHADERS-PORTS.md)).
- [WallSoGB](https://github.com/WallSoGB)'s Fallout: New Vegas database, behind the engine fixes; the NVSE / xNVSE
  projects and the community's reverse engineering of the game.
- [Bottled Shaders](https://github.com/InTheBottle/Bottled-Shaders) (GPL-3.0, a Community Shaders fork) via
  [mrfury97/VegasShaders@9107a20](https://github.com/mrfury97/VegasShaders/commit/9107a20): deferred Screen-Space
  Shadows, built on Bend Studio's screen-space shadows, Copyright 2023 Sony Interactive Entertainment (Apache-2.0).
- **iro**: extensive live testing, profiling, and root-cause engineering investigations for ReShade + DLAA sharpness
  (`VolumetricFog`), `NvrRtHelper` GPU priority preemption stalls, `ReplaceForward` panning dilation/reprojection,
  `ReflectionsTemporal` `RenderScale` history drift, `WeaponMask` sun-glare/blend stencil guards, Reflections `.spv`
  hash syncing, `NoCloud\SLS2023–2027` `X4505` register-budget unification, `AmbientLight` `AlbedoBuffer` bleed-through
  depth validation, `DlssBiasMask` reversed-depth alignment, `TESR_ShadowDynamic` fade strobing fix, per-target
  `TargetReleaseSeconds` RT AO/GI retention, and RT `ActorRebuildInterval` tuning.
- SMAA by Jorge Jimenez et al. (MIT).
- Polyphony Digital: the Perceptual tone mapper (their sample code, MIT) and the eye adaptation design, from "Driving Toward
  Reality" (SIGGRAPH 2025, Gran Turismo 7).

## License

GPL-3.0 with the additional terms in [License.md](License.md) (see also [COPYING.txt](COPYING.txt)). Binaries may not
be sold. Provided as is, without warranty.
