# Crystals, sand and mud, bigger blasts

Four additions from one request: a purple crystal that grows in light, veins
of sand and mud that collapse when undermined, explosive gas that does much
more damage, and a second, bigger plastic charge.

## Material ids now take 6 bits

Every one of the 16 ids that fit in 4 bits was in use. The material image was
always 8 bits; only the copy for the CPU's collision (`nearby.comp`) packed
the id into 4 bits next to 2 bits of water. It now packs 6 bits of material
and 2 of water (`physics.cpp` reads `& 63`, water at bits 6 and 7), so ids go
up to 63. New ids (`common.glsl`):

| id | material |
|----|----------|
| 16 | `MAT_CRYSTAL`: crystal crust on a rock face |
| 17-22 | `MAT_SPIKE + d`: a crystal spike voxel growing along +x -x +y -y +z -z |
| 23 | `MAT_SAND` |
| 24 | `MAT_MUD` |

All of them are solid to walk on and to liquids, break with every tool
(`isBreakable`), and save, stream and load like any other terrain.

## Crystals

- **Glow.** A light cell with crystal in it (and some air) emits
  `CRYSTAL_LIGHT`, a deep purple with no green, scaled by how much crystal it
  holds (full at `CRYSTAL_GLOW_FULL` voxels). Counted wherever light sources
  are counted: `light_init`, `edit`, `liquid_sim`, `sand` and `plants`.
- **Growth** (`plants.comp`, in the plants' box around the camera, same
  sampling and `--plant-speed`). Crystals grow where *other* light falls on
  them, measured by the light's green part: beacons, lava and daylight have
  green, the crystals' own purple has none, so a cluster never feeds itself.
  - crust spreads over lit bare rock beside it, but only inside its
    cluster: a sphere of `CRYSTAL_CLUSTER_M` around a centre set per 4 m cell;
  - lit crust starts spikes into the open air in front of it (on a share of
    its voxels), and a lit spike's tip grows on along its way, up to a length
    set per spike (`SPIKE_MIN_LEN`..`SPIKE_MAX_LEN` voxels);
  - a spike whose base is gone shatters.
  Each change refreshes its light cell's emission and counts as a material
  change, so the light around it updates. Rates are in `reactions.glsl`.
- **Seeds.** After the generator fills a box, the same pass that hangs dead
  vines puts dormant clusters on cave floors and ceilings: crust in the middle
  of a cluster (`CRYSTAL_SEED_REACH` of its radius) with a few short spikes,
  in `CRYSTAL_SEED_CELLS` of the 4 m cells. They glow faintly in the dark and
  wake up when a beacon (or lava) lights them.
- **Plants** ignore crystal light: their "blue" is now
  `min(b - 0.6 r, 2.5 g)`, which leaves beacon light and daylight as they were
  and gives purple light nothing.
- **Look** (`march.comp`). Crust is traced like rock (eroded sub-voxels) in a
  dark violet with an emissive glow; spikes are always traced as sub-voxels:
  a core with two to four arms (set per voxel), so a shaft looks faceted, and
  the last voxel narrows to a point. Emission is uneven per facet, a few flare,
  brighter on spikes than crust and brighter again while fed by other light.

## Sand and mud (`sand.comp`)

A new pass after the liquids each tick, on the liquids' active brick list
(indirect dispatch), so a still map costs only a check per awake brick.
Digs, blasts and flowing water wake bricks; sand that moves keeps its brick and
the bricks around the move awake.

- **Sand** falls a voxel a tick (6 m/s) into open space below: air, water or a
  thin plant (it buries fungi and vines). A column falls together within a
  brick, so a sand roof comes down in slabs. Sand that can't fall slides one
  voxel to the side and down, so heaps settle at about 45 degrees. The side is
  the same over the map on one tick and turns every tick.
- **Mud** clings: with anything rock-like beside it, it stays. Unheld it drops
  in clumps (a column 1 tick in `MUD_DROP_CHANCE`) and slides only now and then,
  so mud keeps steep sides. Water beside it (`MUD_WET_MIN`) turns it to slurry
  that drops and slides like sand.
- Both sink through water more slowly and trade places with it.
- **Generation.** Flat-lying beds in the limestone (sand in dry rock, mud near
  the stream level and in wet patches; in the sinkhole, mud in the drowned
  band and sand in the dry series, never in the seal). A bed starts out held:
  rock is left under it where a cave roof would be and beside it where a wall
  would be, so beds show in cave floors and come down once dug or blasted out.
- **Races.** A moving voxel writes its own target (which may be in the next
  brick) and clears itself unless something falls into it. Within a brick
  everything is decided from one snapshot, so no two voxels pick the same
  target; across bricks a neighbour may have moved first, and the worst case
  is a grain lost where two meet (accepted, like the liquids' fronts).
- Sand arriving in another brick marks it solid at once (the ray marcher sees
  it) and flags it so its light cells are refreshed next tick.
- Landing sand raises a little dust (steam channel, which is drawn as haze).

## Explosive gas

Burning gas blasts are much bigger and more frequent (`reactions.glsl`):

| | before | now |
|---|---|---|
| burn needed in a cell | 64 | 40 |
| chance per burning cell per tick | 1 in 6 | 1 in 3 |
| radius | 0.5-0.9 m | 0.9-2.1 m |
| share of rock broken inside | 59% | 88% |
| dust | none | some |

A dense pocket going up now blows its space out by a metre or two all round,
and the blasts wake whatever sand and mud they undermine.

## Big plastic charge (tool 5)

Key 5 (or `--use F:bigcharge`, `--bigcharge F:x,y,z`). A block of putty with
two straps and the usual blinking light; 4.6 m radius against the charge's
2.4 m (about 7 times the rock), lighting the air 7 m out, a bigger, longer
bang. Detonated, it is sent as 8 edits, one octant of the crater each, split
on a light cell boundary at the centre so every light cell is refreshed by
exactly one workgroup and all eight share one seed (their ragged edges meet).
Chain reach scales with the radius. Charges of both kinds count towards the 16.

## Tests

- `--plant-stats` prints crystal, sand and mud counts; `--find-material N`
  with it lists where (every 97th voxel of) material N is.
- Cloud (llvmpipe), 128 x 64 m window, 60 frames from the default spawn: awake
  bricks average about 3190 against 2217 on main. Almost all of the extra is
  the bigger gas blasts (with the sand switched off: 2699 at frame 30, main
  2206); sand adds about 5%.

## Pictures (cloud software renderer)

The crystal pictures use a test build with clusters in half the 4 m cells
(the game has 3.5%), so one is in view.

![Crystal growth](images/crystals-sand/crystal-growth.jpg)
![Crystal clusters](images/crystals-sand/crystal-clusters.jpg)
![Big charge](images/crystals-sand/big-charge.jpg)
![Sand falling into the crater](images/crystals-sand/sand-falling.jpg)
