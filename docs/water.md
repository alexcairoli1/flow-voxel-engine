# Water from the surface

Water used to come from springs on a 13 m grid in every ceiling of the upper half,
about 250 small outlets in the 128 m world, each adding up to 48/255 of a cell a
tick. Now it comes from above, collects into pools, and there is much more of it.

## Where water comes from

- **Surface inlets.** The top 2 m of the volume is the surface cap. Under it, one
  candidate inlet per 40 m square of the map (jittered inside the square, 80% of
  squares kept) drops a straight shaft, 2.6 m in radius with rough walls, down to a
  plunge basin 30-55% of the way up the world: a flattened bowl 10 m across. A 2 m
  radius patch of inlet voxels (`MAT_SPRING`, renamed "inlet") in the cap pours water
  down the shaft at up to a full cell per voxel per tick (`INLET_RATE` 255). The 128 m
  world has 7 inlets, the 256 m world about 20.
- **Aquifer seeps.** In the top 28% of the height, wet zones in the rock (a noise field)
  drip from cave ceilings: one ceiling voxel in 700 there is a seep (`MAT_SEEP`, new
  material 9) adding 24/255 a tick. About 90 in the 128 m world.
- Lava vents and gas vents are unchanged.

Shafts drop straight because a wobbling shaft leaves ledges that catch the falling
water: in the first version the water backed up on them near the top and the inlets
throttled themselves.

## How it flows and pools

The basin catches the waterfall; once full, water rises up the shaft until it reaches
the first cave the shaft crosses and spills out across that cave's floor, where it pools.
Pools of still, full cells sleep, so a lake costs nothing once it has settled; only the
falling column and the spreading edge stay awake. Sideways spreading is a little faster
(`WATER_SPREAD_DIV` 5 -> 4, the fastest that keeps the pair flows conservative: a cell
can never send out more than it holds), so spilled water reaches the low spots sooner.

### Source throttle

Water sources no longer switch off all at once at the awake-brick budget. They run at
full rate up to three quarters of `--spring-budget`, then ease off linearly to nothing
at the budget, so the inlets pour thinner instead of the whole map pulsing on and off.
Lava and gas vents keep the old on/off rule.

## Results in the cloud (llvmpipe, 128 x 64 m world, 900 frames = 30 s)

`--water-stats` (new, headless) reads the volumes back at the end and prints the water
in the world, how much of it is pooled (nearly full cells resting on rock or on pooled
water all the way down, so a waterfall does not count), and the biggest pools by 8 m
column.

| | main | this branch |
| --- | --- | --- |
| Water in the world after 30 s | 467 m3 | 3931 m3 (8.4x) |
| Share pooled | 49% | 70% |
| Awake liquid bricks at 30 s | 12161 (at the budget) | 6244 |
| Liquid tick (llvmpipe, relative) | 1.0 | about 0.55 |

On main the springs hit the brick budget after about 10 s and spend the rest of the run
paused, while thin films dry out: the world holds less water at 30 s than at 10 s. Here
the water arrives in a few heavy columns and settles into pools, so the awake set stays
at about half the budget.

## Results on the RTX 3070 Laptop (50d1a1d, 2560x1440 headless, settled light)

| World | Liquid | Gas | Liquid + gas | main (flows.md) | GPU total | Awake bricks at end | Water / pooled |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 128 m (gate), 900 frames | 0.65 | 0.16 | **0.81** | 0.97 | 3.25 | 9956 | 6545 m3 / 57% |
| 256 m, 600 frames | 1.03 | 0.19 | **1.22** | 1.23 | 3.91 | 13112 | 1171 m3 / 76% |
| 128 x 64 m, 900 frames | 0.41 | 0.13 | 0.54 | - | 2.47 | 6302 | 3930 m3 / 71% |

Gate kept: under 1.5 ms a tick at 128 m, and cheaper than main. The slowest 128 m tick
(4.27 ms) is frame 7, the start-up flood when every brick is checked once. At 256 m the
awake set reaches the budget by 10 s (shafts there are up to 100 m tall and their falling
columns keep many bricks awake), so the inlets run throttled and the world holds less water
at 20 s than the 128 m one; pools there were still about 30 m3 each.

## Known limits

- A shaft that crosses no cave above its basin fills to the cap and its inlet stops (the
  cell under it is full). Harmless, but that inlet then adds nothing.
- A full falling column moves as alternating full and empty cells (a cell can only fall
  into one that was empty at the start of the tick), so a shaft carries about half its
  inlet rate.
- The world has no outflow apart from boiling on lava and magma, so over many minutes the
  caves under the inlets fill up.
