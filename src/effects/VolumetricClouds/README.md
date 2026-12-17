# VolumetricClouds - notes

**Native D3D9 fork (2026-11-28): no shadows.** The shadow effects (ShadowsExteriors, ShadowsInteriors, SunFar, PointShadows, CloudShadows, ContactHardening) are gone from this build. Forward cloud shadows are gone; the cloud shadow is drawn by the composite alone (its strength is the Shadows setting), see "Composite cloud shadow" below.


The shader's own header (`src/hlsl/NewVegas/Effects/VolumetricClouds.fx.hlsl`) describes the passes. This file holds what the header does
not: how the composite tells sky from surface, and the game's MSAA.

## Sky or surface: the composite

The composite (technique 0, full resolution) puts the clouds over a pixel only where it is sky. Without the game's MSAA that is the depth
alone: `TESR_DepthBuffer` at the far plane. An alpha-tested cutout (a pylon's lattice, foliage) writes depth only where its texture is kept,
so the holes read as sky and get the clouds; that case is exact.

With the game's MSAA (`iMultiSample` above 1; since 1.0.4 it is no longer blocked) and transparency multisampling
(`bTransparencyMultisampling`, the TMS shaders), the game draws cutouts with alpha to coverage: a pixel where the texture's alpha is 0.4
gets about 40 % of its samples. Far off, where the texture's smaller mips average the holes into the bars, the whole outline of a lattice or
a bush is such mixed pixels. One depth per pixel cannot describe that: the NVR DXVK fork resolves the nearest sample (the whole mixed area
reads as surface), stock DXVK and native D3D9 sample 0 (each pixel surface or sky by chance).

- 2026-11-04 (PR #5): `TESR_SkyCoverage` (core/SkyCoverage.h): a far-plane quad drawn against the multisampled depth before the resolve
  gives each pixel's exact sky share. The composite gave the clouds over that share, but only to pixels that are surface by depth, and it
  took the colour of the sky behind from pixels 1-2 px away that are sky by depth, else the pixel's own colour (part bar).
- 2026-11-05 `[Main.Main.Quality] MsaaEdgeFix` (on by default, live; off = the 2026-11-04 behaviour): every pixel by its exact share
  (`Includes/MsaaSkyEdge.hlsl`): all sky (share >= 0.998) the clouds as before, none (<= 0.002) the cloud shadow as before, mixed the clouds
  over the share only, also for pixels that are sky by depth (sample-0 resolves gave them the clouds whole, over the bars). The sky behind
  comes from pixels all sky by their share, 1, 2, 4 and 8 px away along the axes (a lattice far off is all mixed pixels: within 2 px there
  was often none). Only while this frame's shares were made (`TESR_GameMultisample.y`, set by SkyCoverage::Draw).
- `[Main.Main.Quality] MsaaEdgeDebugView 1` (test only): the composite shows red where the depth says sky, green the exact sky share.
- The Vulkan composite (`Compute/VolumetricCloudsComposite.frag`, only with `[Main.Main.Performance] NvrDxvkClouds`) had no sky shares at
  all; since 2026-11-05 it has MsaaEdgeFix (binding 5 `TESR_SkyCoverage`, `TESR_GameMultisample` at the end of the uniform block), not
  the 2026-11-04 form.

Bench 2026-11-05 (og-desert, cloudy, lattice pylon heads against a cloud band, `bench/foundations/lists/alphacut-fix.txt`): with MSAA 4
the bars under the cloud brightened +56 (fork) / +64 (native) luma with the 2026-11-04 composite, +44 / +54 with MsaaEdgeFix (the bars
keep their dark lattice instead of turning cream). Without MSAA on vs off differ only by noise (|diff| 0.12).

Left: a mixed pixel takes no cloud shadow on its surface part (as before).

## March exit (native D3D9 fork, 2026-11-28)

In the ordinary techniques (March, Reflection) the loop's `break` compiled as never taken (`break_ne -c, -c`), so every ray ran all
64 steps. MarchRay now puts the exit in the loop's condition, with the constant 64 bound kept (`i < count` alone took the compiler
past 27 minutes): a ray stops once the cloud in front is opaque (transmittance under 0.01) or after `count` steps. `count` is
`steps` for a ray that reaches the top of the layer (every later sample is above it, density 0) and 64 for a ray capped near the
horizon, so the horizon is drawn as before. The only light left out is what came through an already opaque cloud (under 1 %).
No setting: FixedMarchExit and the storm techniques are unchanged. Not checked pixel by pixel; measured in game with F10.

## Composite cloud shadow (native D3D9 fork)

This fork has no SunFar, RT sun or ForwardCloudShadows, the paths that took the cloud shadow upstream (the composite's own apply was
switched off while one of them ran: `Constants.Extra.x = 0`). So the composite's apply is always the one in use: it darkens the whole
pixel under a cloud's shadow, weighted by how much the surface faces the sun (`smoothstep(0, 0.25, N.L)`: surfaces turned away keep
their light).

- 2026-11-28: the sun is turned into the normals' space once (`dot(V n, s) = dot(n, s V)`) instead of each normal into world space.
- 2026-11-29 (user's report: "checkered" shadows on faces, coats and a tent wall, gone with VolumetricClouds off): the normals
  here are rebuilt from the depth (CapturedNormals writes none with Skin and PBR off), one flat normal per triangle, so the test
  pixel by pixel (or over a 3 x 3 block, as before) lit or shaded whole triangles on either side of the line turned from the sun.
  `SunFacing` now reads the normal averaged over the surface round the pixel: 12 points on a disc of 6 game units (at most 256
  pixels across up close, at least 1.5 far off), turned per pixel by the blue noise, each weighted by its 3D distance (nothing
  past three radii: no background past an outline, no sky). Curved meshes read as smooth surfaces; a flat wall or the ground reads
  its own normal as before; noisy foliage outlines are averaged as the 3 x 3 block did.
- Same day: the cloud shadow and the sun's height are worked out first, and a pixel with no cloud over it (or the sun too low)
  is left as it is before any normal but its own (the water test) is read.
- Look: a mesh with triangles larger than the disc (a tent's big panels) can still show a soft edge where two panels straddle the
  line. Cost: up to 24 more reads per pixel, only where a cloud's shadow falls (check "Clouds composite" with F10 under a cloud).
- 2026-12-17 (user's report: the land checkered under a cloud's shadow, large light and dark triangles): the land's triangles are
  128 game units across (a 4096-unit cell in 32 squares), far wider than the 6-unit disc, so the land still read one flat normal
  per triangle. With a low sun the ground's N.L sits in the 0 .. 0.25 the test turns on, and each triangle, tilted a little
  differently, took the shadow whole or in part. Ground-like surfaces (the averaged normal under about 60 degrees from up, faded
  in between about 66 and 53) whose N.L is between -0.5 and 0.75 now average again over a wide disc: 8 points over 192 game units
  (1.5 land squares; at most 1024 pixels, so the whole radius from about 3.5 m off at 2000 pixels wide), each weighted by its 3D
  distance (nothing past two radii) and by how alike its normal is to the surface's (full within about 18 degrees, none past
  about 32: the next triangles of the land count, a rock, a wall or a roof's other side standing on it do not).
  - Right: the land under a cloud's shadow is evenly shaded at any sun height; with `ShadowDebug` the ground shows no triangles.
  - Unchanged: walls and steep rock (over about 66 degrees from up), and any surface with N.L above 0.75 (the land with a high sun:
    no extra reads) or below -0.5.
  - Cost: up to 16 more reads per pixel, only on ground-like pixels under a cloud's shadow with N.L in that range (a low sun, or
    slopes turned from it). The points are blue-noise turned per pixel, so the average is a little noisy; TAA evens it out.
  - Tested in game on 2026-12-17 (user): the land's checkered triangles under a cloud's shadow are gone.
- The Vulkan composite (`Compute/VolumetricCloudsComposite.frag`, the DXVK fork only) is not changed.
