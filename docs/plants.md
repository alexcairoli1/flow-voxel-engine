# Plants in beacon light

Moss, fungi and vines live only in the cold blue light of a beacon. Everywhere else plant life is dead: dried vines hang from cave ceilings. Place a beacon and life creeps out from it over the next minutes; take it away and it dies back.

## What grows

| Material | Id | Where | Walk through? |
| --- | --- | --- | --- |
| `MAT_MOSS` | 11 | covers a rock or basalt voxel that has open air beside it | no (it is the rock's surface) |
| `MAT_FUNGUS` | 12 | a cap standing in the air voxel above lit, mossy floor, in patches | yes |
| `MAT_VINE` | 13 | a strand hanging into the air below lit, mossy ceiling, a voxel at a time | yes |
| `MAT_DEAD_VINE` | 14 | dried strands the generator hangs from ceilings everywhere | yes |

Material ids fit in 4 bits (`nearby.comp` packs them so); 15 is the last free id.

## How it grows (`shaders/plants.comp`, rates in `shaders/reactions.glsl`)

Every flow tick (30 a second), each 80 cm light cell in a box around the camera (96 cells, about 77 m across, full height) looks at two random voxels of its own. A voxel is looked at about once a second. What it does depends on the light in the air beside it:

- **Blue light**: `light.b - 0.6 * light.r` (lava's light is red, so it counts against). Growth starts above `PLANT_LIGHT_MIN` and is at full speed from `PLANT_LIGHT_FULL`.
- **Moss** takes over bare lit rock from mossy neighbours (beside it, or a step up or down), and now and then seeds itself on bare lit rock, most often close to the beacon (chance goes with the light squared). So a patch starts at the beacon and creeps outward.
- **Fungi** come up on lit mossy floor in patches (`FUNGUS_PATCHES` of 1.6 m squares, `FUNGUS_DENSITY` of their voxels).
- **Vines** start under lit mossy ceiling (`VINE_STRANDS` of ceiling voxels) and grow down a voxel at a time, up to a length set per strand (0.6 to 4.4 m).
- **Dark**: moss withers back to bare rock, fungi rot away, vines die to dead vines. A dead vine in beacon light comes back to life.
- **Heat**: red light hotter than `PLANT_HEAT_MAX` (close to lava) kills living plants (moss to rock, vines to dead vines, fungi gone).
- **Toxic gas** over `PLANT_TOXIC_MAX` kills them the same way.
- **Fire**: flame in the gas cell, or lava touching the plant, burns it away. Dead vines burn too.
- A vine or fungus with nothing under or over it to hold it falls away (dig out the ceiling and the strand drops a voxel at a time).

Plants are terrain: they are kept when the window moves away and saved, and the pickaxe, drill, vehicle bore and blasts clear them. A change marks the chunk as kept; a new plant in the air marks its brick and coarse cell as solid for the ray marcher; a plant that goes away wakes the liquid brick so water or lava can move in. Liquids treat plants as solid.

Dead vines are hung by `plants.comp` in its seed mode (`pc.misc.x == 1`), right after the generator fills a box and before stored chunks go back, so kept terrain (burnt or living vines) wins. One invocation per voxel column: wherever bare rock has air under it, `DEAD_VINE_PATCHES` of 3.2 m patches carry strands on `DEAD_VINE_DENSITY` of their ceiling voxels, 0.4 to 2.2 m long.

## How they look (`shaders/march.comp`)

Fungi and vines are always traced as sub-voxels (like the near micro-voxels, but at any distance): a vine is a strand one sub-voxel (6.7 cm) thick whose column is set per strand so it lines up from voxel to voxel, with a leaf here and there on living ones; a fungus is a stalk under a cap. Moss is the rock's surface in deep blue-green. Living plants glow faintly: fungus caps a slow cyan pulse, specks of moss and vine leaves. Dead vines are a dry grey-brown.

Drawing cost: bricks and coarse cells that hold fungi or vines but nothing else carry `OCC_PLANT` instead of `OCC_SOLID`, so the ray marcher skips them past 48 m, and per voxel it draws dead vines only within about 22 m and living fungi and vines within about 40 m (jittered per strand). Spot-light shadows and the sound rays ignore them. On the 3070 the first version's dead vines cost +1.0 ms of march in the hall view; fewer, shorter strands plus the reach cut that to about a third (measured on lavapipe: +17% march down to +6%).

The sonar reads fungi and vines as air. The miner walks through them (`physics.cpp`).

## Tests

- `--plant-speed N` runs N growth steps per flow tick (default 1, 0 stops plants); 30 shows a few minutes of growth in a 300-frame headless run.
- `--plant-stats` counts plant voxels in the window at the end of a headless run.

Cloud check (lavapipe, 2026-12-10), hall at storey 28 m with six floor beacons and one hung from the ceiling, `--plant-speed 30` for 300 frames (about 5 minutes of growth): 1,583 moss, 76 fungus and 488 vine voxels. A charge set off under the vines burned 94% of them; digging out every beacon let 80% of the moss wither and the vines die back to dead vines over the same time. Lava veins stop the moss at their edge. Validation layers clean over a 112 m walk.
