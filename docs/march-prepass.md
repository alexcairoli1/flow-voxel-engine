# March prepass

Idea from Douglas's voxel devlog ("beam optimisation"): trace a few rays
first, see how far they get, and start the full-resolution rays there. The
image does not change; only less empty air is walked per pixel.

`shaders/occupancy_near.comp`, `shaders/march_pre.comp`, `march.comp`
(`tFirst`), dispatched in `Engine::recordFrame` just before the march.

## How it works

1. **Near bricks** (`occupancy_near.comp`, every frame): a brick is marked
   when it, or any of its 26 neighbours, holds something a camera ray stops
   at or records (rock and every other non-air material, water, plants), from
   `brickOcc`. One invocation per brick; 4x4x4 bricks per group share a 6x6x6
   tile.
2. **Corner rays** (`march_pre.comp`): one ray per corner of every 8x8 pixel
   block (321 x 181 rays at 1440p, 1/64 of the pixels). Each walks the
   bricks, skipping unmarked ones, and inside marked bricks walks voxels until
   it reaches a "fat" voxel: one that is, or touches, a voxel that stops a
   camera ray. Moving one voxel only adds one new 3x3 layer to check.
3. **March**: each pixel starts at the smallest of its block's four corner
   distances (minus a quarter voxel).

## Why it never skips a surface

A pixel's ray lies inside the cone of its four corner rays, so at distance t
it is at most `t * 8 * 0.71 * pixelAngle` from the nearest corner ray at the
same t. While that is at most one voxel (about 37 m at 1440p), a pixel that
meets something at t has a corner ray inside a fat voxel at t, so that corner
stopped at or before t. From there to eight voxels (about 290 m) the same
holds with marked bricks instead of fat voxels; past that, and where a corner
leaves the window, the corner stops anyway.

Checked in the cloud (lavapipe) by rendering the same scenes with and
without (`--no-prepass`): hall with beacons, hall in classic lighting, the
spawn chamber long view, a frozen sonar pulse. Apart from the stats text, the
images are identical except for a handful of pixels (4 of 920k in the worst
scene) where a ray passes exactly through a voxel edge and float rounding
picks the neighbouring voxel.

## Measuring

- `--no-prepass` (or F6 in the window) turns it off; the image is the same.
- The march timing (`march` in the stats) includes the prepass passes.
- Cloud lavapipe numbers mean little here: the CPU rasteriser is bound by
  shading, and march time moved by about 3%. On a GPU the empty-space walk
  costs memory latency, which is what this removes; see the PR for RTX 3070
  numbers.
- Debug view used while building it: colour each pixel by
  `tFirst / hit.t`. In caves rays start on average 60-70% of the way to
  their surface (at 640x360; more at 1440p, where the voxel rule reaches
  farther).

A first version used bricks only. In caves the camera is almost always
within one brick (1.6 m) of rock, so corner rays stopped at once and 99% of
pixels started at 0; the voxel rule is what makes it work.
