# Micro-voxel look and sonar

The chosen look (concept "micro-voxel", with the sonar from concept "thermal sensor"),
built into `shaders/march.comp`.

## Voxel size: 20 cm blocks, 3x3x3 sub-voxels of ~6.7 cm

The concepts used 25 cm blocks split into ~8.3 cm cells. The engine keeps its 20 cm
voxel, because water, light, occupancy and memory are all sized on it (640^3 for
128 m), and splits each voxel 3x3x3 instead. That keeps the concept's proportion
(three sub-voxels per block edge) with slightly finer cells. Nothing is stored per
sub-voxel: erosion is a pure function of position, so the look costs no memory and
stays in step with digging and flow for free.

## Near: real sub-voxels

Within `--micro-m` metres (default 12, jittered per voxel so the edge of the zone is not
a clean sphere) a hit on a solid voxel runs a second DDA through its 27 sub-voxels.
Sub-voxels on faces that touch an open voxel are removed by a hash: 40% of face cells,
62% of edge cells, 82% of corner cells, plus a per-voxel bias so some blocks crumble and
their neighbours stay nearly whole. The core cell is never removed. If every sub-voxel on
the ray's path is gone, the ray carries on into the next voxel, so chipped corners are
really see-through.

## Far: shaded sub-cells (the LOD)

Beyond that the voxel stays a cube, and the same sub-cells are only shaded: a groove at
each sub-cell edge, a per-cell tint, and the cells that would be eroded drawn as dark
pits. The detail fades out as a sub-cell drops below ~2 px, and is skipped entirely
once it has.

## Sonar

`Q` sends a pulse from where the player stands. The shell grows at 30 m/s to
`--sonar-range-m` (default 40). Its front outlines the 20 cm voxel edges in cyan; inside
it the view switches to a thermal palette driven by the lava light volume (cold rock deep
purple, through magenta and orange, to white-hot lava); water reads cool. After the range
the reveal fades out by 1.4x the range.

**Through the walls.** The band just behind the front (7 m deep, brightest at the front)
also shows what lies behind the visible rock, from the sonar map that the same pulse is
filling: hidden caves and tunnels as cyan-edged ghost cells tinted by heat, water deep
blue with streaks sliding down, lava white-hot, and toxic and explosive gas (read live from
the gas volume) pulsing green and amber, so hazards stand out through rock. The first
1.2 m behind a surface is skipped so walls don't outline themselves again.
`applySonarXray` in `march.comp`: each 2x2 block of pixels walks one ray (through its
centre), each of the four invocations a quarter of the band, at most 10 map cells each,
and the parts are composited through shared memory. Only while a pulse is out.
`--no-xray` turns it off (for A/B timings).

## Options and keys

- `--micro-m N` radius of real sub-voxels in metres; 0 keeps only the shaded look
- `--sonar-range-m N` sonar reach in metres
- `--sonar-m N` headless only: a pulse frozen at radius N metres from the camera
- `--no-xray` the pulse does not show what is behind the rock
- `M` toggles micro-voxels in the window (A/B for timings), `Q` sends a sonar pulse

Push constants are kept at 128 bytes: the march pass reuses `dims.w` (micro radius) and
`misc.x` (sonar range), which only the water passes use otherwise.
