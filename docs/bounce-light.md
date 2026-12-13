# Bounce light

Light from lava, magma, beacons, burning gas and (in the sinkhole) the sky
now bounces off the rock and reaches across big caverns: a hall's far wall
and ceiling pick up the glow of a lava floor 30 m away, with real occlusion
(a pillar between them leaves its shadow). Before, the only light of that
kind was the 80 cm light volume, a diffusion that fades within a few metres
and settles, then stops.

F8 turns it on and off (on by default); `--no-bounce` starts with it off.
F1's stats show its cost as `BOUNCE` (part of `LIGHT`).

## Where the idea comes from

Douglas's devlog on *hierarchical voxel irradiance caching* (HVIC, YouTube
nc9-v_5cYF4), itself after EA SEED's surfel GI talk:

- an octree over the scene whose nodes each hold an estimate of the light
  arriving there; parents pool every sample of their children;
- one ray per sample: a ray that hits a surface adds that surface's albedo
  times the cache's own light there, so a single ray carries any number of
  bounces;
- a ray budget handed out to the nodes that need it;
- the final gather walks from the leaf up through its parents until enough
  samples are pooled, so a fresh node shows its parent's coarser light
  instead of noise, and detail fills in as samples arrive;
- trilinear filtering at each level against blockiness.

## How it is built here

`shaders/bounce.glsl`, `bounce_trace.comp`, `bounce_reduce.comp`; the gather
is `bounceLight` in `march.comp`.

Our world is one dense voxel window, not a scene of objects, so the octree
is a fixed pyramid over the light grid instead of per-object sparse trees:

| Level | Node | Image (128 m window) |
| --- | --- | --- |
| 0 | 80 cm (one light cell) | 160 x 80 x 160 rgba16f |
| 1 | 1.6 m | 80 x 40 x 80 |
| 2 | 3.2 m | 40 x 20 x 40 |
| 3 | 6.4 m | 20 x 10 x 20 |

About 19 MB, fixed. Each level is a ring like the other world grids, so it
follows the window as it moves (new ground starts with no samples:
`light_init` clears its leaves). A node stores premultiplied `(mean * a, a)`
with `a` = its samples over `64 * 8^level`, which makes a parent exactly the
average of its eight children: it holds all their samples, like an octree
node pooling its subtree.

**Sampling** (`bounce_trace.comp`, one invocation per light cell): a cell
that holds air and touches rock casts one ray, cosine weighted around the
way its open space faces, from an air voxel inside it. The ray walks the
coarse cells, bricks and voxels like the spot shadows do (water does not
stop it), out to 64 m. What it brings back:

- lava, magma or a lava vent: their average glow;
- rock: its albedo times the light there, which is the light volume's glow
  plus the cache's own bounce light (nearest node, through the hierarchy);
- burning gas along the way: the flame's glow (4 samples of the gas grid);
- in the sinkhole, a ray that leaves upwards or ends in the daylit hole: sky.

Very bright single rays are clamped. A leaf keeps a running mean over its
last ~64 samples, so the cache follows lava that moves and light that
changes. The ray budget: cells within 16 m of the camera take a turn every
other frame, to 32 m every 4th, beyond every 8th.

**Pooling** (`bounce_reduce.comp`): levels 1, 2 and 3 are rebuilt from the
level below every frame.

**Gather** (`march.comp`): at a surface, every level is sampled with linear
filtering (premultiplied, so nodes inside the rock do not darken it), then
blended from the coarsest up: a level counts in full once it stands for 40
samples. The result is added to the light volume's glow. Under horror
lighting it is steepened (`b^2 / (b + 0.25)`) so only real bounce near lit
walls shows and far corners stay dark. Water, charges and the vehicle get it
too; dust, motes and gas fog keep using the light volume only.

## What it does not do (yet)

- Beacons are small, so rays rarely hit one: their light enters the cache
  through the light volume's glow on the rock near them, and bounces on
  from there. Direct beacon light stays as it was.
- The helmet lamp and headlights do not bounce (they move fast, and a
  cache that remembers ~64 samples would trail behind them).
- No screen-size split/collapse: the pyramid is dense. The world is already
  a dense window, so the fixed budget comes for free; a sparse octree would
  only pay off with a much larger window.

## Costs

See the PR for RTX 3070 numbers (`project files bounce-light/run-bounce.ps1`
runs on/off pairs and the 1 km walk). On the cloud's software renderer the
passes cost ~80-100 ms a frame against a ~500 ms frame, which says little
about a real GPU.

## Screenshots

Cloud renderer, 1280x720, horror lighting, off (F8) then on, after ~200
frames.

Big room (`--camera 46,22,42,180,0`): the ceiling and far walls pick up the
magma veins' glow.

![off](images/bounce-light/room-off.jpg)
![on](images/bounce-light/room-on.jpg)

Hall with six beacons (`--camera 28,30.2,46,80,-14`): small change, the floor
between the lava channels lifts a little.

![off](images/bounce-light/hall-off.jpg)
![on](images/bounce-light/hall-on.jpg)

Sinkhole garden (`--world sinkhole --camera 80,206,57,30,8`): skylight and
green bounce from the moss under the trees.

![off](images/bounce-light/garden-off.jpg)
![on](images/bounce-light/garden-on.jpg)
