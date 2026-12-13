# Traced shadows: beacons and the sun, and the A/B shader toggle

Idea from the video "I Coded Raytracing That Doesn't Burn Your GPU": for a lit
pixel, send a ray toward the light through the voxel hierarchy and darken it
if rock is in the way. The engine already had the hierarchy the video builds
(32^3 coarse cells of 4x4x4 bricks of 8^3 voxels: the video's 64-way tree), so
the shadow rays reuse the march's empty-space skipping.

## Shadow rays

`shaders/shadow_ray.glsl`: `shadowRayDistance(ro, rd, tSkip, tEnd, maxSteps, exitT)`
walks coarse cells, bricks and voxels like the main march and returns how far
the ray gets before rock. Water, gas and thin plants (fungi, vines) let light
through; moss (tree crowns) blocks it. Solid voxels closer than `tSkip` are
ignored, so a micro-voxel pit does not shadow itself. It reports where the ray
left the window (`exitT`), or -1 if it ran out of steps.

## Beacon shadows

`shaders/beacon_list.comp`, `beaconShadowedLight()` in `shaders/march.comp`.

- Each frame `beacon_list.comp` looks at the light cells within 24 m of the
  camera (`BEACON_LIST_M`); a cell whose light source glows blue holds a beacon,
  and the middle of its beacon voxels goes into a list of up to 64 in the edit
  buffer (`beaconInfo`, `beacons`, after the spots). The CPU clears the count.
- The light volume (80 cm cells) carries lava, beacon and sky light added up.
  Their hues are far enough apart to split a sample back into the three (a 3x3
  inverse, `beaconAmount`). At a surface lit by beacons, every listed beacon is
  weighted by distance and by how the surface faces it; the two that matter
  most get a shadow ray to the middle of their post. The blocked share of the
  beacon light is taken out, keeping 12% as bounce (`BEACON_FILL`).
- So beacon light no longer seeps through thin rock, the far side of a rock is
  dark, and bumps on the floor cast shadows away from the beacon. Plants still
  grow from the unshadowed light volume (the simulation is unchanged).
- Rays are only sent where the volume has beacon light, so caves without
  beacons pay nothing but the colour split.

## Sun in the sinkhole

`shaders/sun.glsl`, `sunVisibility()` and `applySunShafts()` in `shaders/march.comp`,
`shaders/sun_shadow.comp`.

- The sun is 70 degrees up in the north-east (`SUN_DIR`). Every lit surface
  in the sinkhole above the garden floor sends one ray toward it, up to the
  height of the tallest trees (`SUN_CLEAR_Y`); where the ray leaves the window
  first, the hole's analytic shape (`skyLight`) decides. Hard sunlight
  (`SUN_LIGHT`) is added on top; the light volume's skylight is cut to 60%
  (`SKY_KEEP`) so the shade reads. Water takes 35% of the sun, or it turns
  milky.
- Tree crowns throw shadows on the rim's floor; the hole's lip shadows most of
  the garden, with a sunlit patch on its south-west side.
- **Shafts**: the haze in the hole scatters sunlight toward the camera where
  it is lit. 24 samples per 2x2 pixels (like the dust), out to 90 m, closer
  together near the camera. They read a sun shadow map instead of sending
  rays: `sun_shadow.comp` traces 768 x 768 rays down the sun's direction over
  the hole each frame (16 cm texels, r32f, binding 31). Rays per sample were
  about twice the whole march's cost on lavapipe; the map costs a small
  fraction of that.

## A/B shader toggle

From the video: two builds of a shader and a key to flip between them, to
compare their frame times on the same view.

- CMake builds `march.comp` twice: `march.comp.spv` and `march_b.comp.spv`
  (with `AB_B` defined). F4 flips which one draws; `--ab b` starts with B.
- The F1 overlay's first line shows which is on and each one's smoothed march
  time (`MARCH A 3.10  B 2.85`), so flip, wait a second, flip back.
- For now B is the march without traced shadows (and the beacon list and sun
  map passes are skipped), so A vs B is the whole cost of this feature. To
  compare another change, wrap it in `#ifndef AB_B` (or put the old code under
  `#ifdef AB_B`).

## Headless cameras

```
fve --headless --world sinkhole --camera 64,276,114,180,-28 --frames 150     # rim: tree shadows
fve --headless --world sinkhole --camera 82,207,80,225,14 --frames 200       # garden: shafts
fve --headless --height-m 64 --camera 33,29.6,47,120,-25 --frames 150 \
    --beacon 1:34,28.7,46 --beacon 1:40,28.5,44 --beacon 1:36,28.7,40       # beacon close up
```

Add `--ab b` for the same view without traced shadows.
