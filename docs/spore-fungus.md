# Spore fungus in alien cocoons

A glowing, poisonous fungus lies sealed inside cocoons in the caves. Left
alone it sleeps. Break a cocoon open (pickaxe, drill, charge, a gas blast)
and the fungus meets the air: it creeps out over the rock, grows puffballs and
breathes a spore cloud into the cave. Breathe that cloud for long enough and
it kills you.

## Materials (`common.glsl`)

| id | material | |
|----|----------|---|
| 25 | `MAT_COCOON` | the shell: dark, oily resin with a web of faintly lit seams; solid |
| 26 | `MAT_SPORE` | the fungus flesh: fills a cocoon, and covers rock it has spread over; solid |
| 27 | `MAT_SPORE_CAP` | a puffball standing in the air voxel above spore-covered floor; a thin plant (walk through it, sonar sees air) |

All break with every tool (`isBreakable`) and stream, save and load like the
rest of the terrain. `isSporeFungus(m)` is 25..27.

## Cocoons (`plants.comp`, seed mode)

After the generator fills a box, the pass that hangs dead vines also lays
nests: in `COCOON_NEST_CELLS` of the chunks (6.4 m cubes), if the chunk has a
cave floor near its middle, 1 to 4 pods stand on it. A pod is an upright egg
(1 to 1.6 m wide, a little taller than wide, narrowing upward, a quarter sunk
in the floor): the outer 1.6 voxels shell, the rest fungus. Each nest lies
wholly inside its chunk and decides everything from that chunk's own voxels,
treating what this pass itself writes (dead vines, cocoon) as open and crystal
as rock, so the result does not depend on the order the columns run in or on
which box the chunk arrives in.

A sealed pod's flesh glows a little into the cells round it (`SPORE_LIGHT`), so
a nest shows in the dark as a dim sickly green before you reach it.

## Spreading (`plants.comp`, `sporeTick`)

Spore fungus runs in the plants' growth pass (same box round the camera, same
sampling: each voxel is looked at about once a second; `--plant-speed`
speeds it up). It needs no light.

- **Asleep while sealed.** Flesh with no open air beside it (inside its shell,
  or under water) does nothing.
- **Awake** once a face is open to the air:
  - spreads onto a neighbour (a face, or a step up or down beside it) that is
    rock, basalt, moss, mud or cocoon shell, if that neighbour has open air
    beside it too; so it eats out through its own shell and creeps over cave
    surfaces, about a metre a minute at the edge (`SPORE_SPREAD`);
  - grows puffballs in the air above spore-covered floor (`SPORE_CAP_GROW`, on
    `SPORE_CAP_DENSITY` of it);
  - breathes spores into the air cell in front of it (flesh a little, now and
    then; puffballs a lot, every look).
- **Fire kills it.** Flame in the air beside it, or lava touching it, burns
  flesh to basalt and puffballs away. A puffball with no flesh under it
  withers.

## The spore cloud (`gas_sim.comp`)

The spores are a fifth gas, in their own image on the gas grid (`spore_`,
rgba8; binding 33, sampled as binding 34). Its r and g channels take turns
like `gasA` and `gasB`: pass 0 reads r and writes g, pass 1 the other way, and
every write puts the read channel back unchanged so a neighbouring tile reading
it in the same pass sees the same value. The fungus adds to r after the gas
tick and marks the tile changed, so it wakes next tick.

- hangs in the air, drifting down slowly and coming to rest stacked a little
  thicker towards the floor (`SPORE_LEAN`, `SPORE_SINK_DIV`);
- spreads sideways slowly (`SPORE_DIFFUSE_DIV`);
- settles out a unit at a time at random, thicker clouds faster (a time
  constant of `SPORE_SETTLE_TICKS`, 3 minutes), so a cloud lasts a few minutes
  once its fungus is gone;
- **burns**: spores thicker than `SPORE_IGNITE_MIN` catch from heat or a burning
  neighbour and flash off, the flame running on through the cloud. A charge
  thrown into a spore-filled chamber clears it (and burns the fungus).

It is drawn with the other gases: a dusty, drifting yellow-green haze that
glows faintly, with specks that light up and go out. The sonar's x-ray wave
shows spore clouds behind the rock too.

## Breathing (`src/breath.{h,cpp}`, `Lungs`)

Each frame the engine reads back the gas cell at the player's head
(`Engine::setAirProbe`, `Engine::air()`). The lungs:

- **load** rises while the air holds spores (`breatheIn` times the cloud's
  thickness, per second) and clears slowly in clean air;
- above `harmFrom` (35%) the load eats health, faster the higher it is; under
  `healBelow` health comes back slowly;
- the player coughs (the view jolts) more often as the load grows;
- health at zero: the player chokes, the view fades out and they come round
  where they started (charges are dropped).

Roughly: a thin haze takes a minute or more before it starts to hurt; a thick
cloud hurts within seconds and kills in about half a minute. Measured
(lavapipe, real speed, standing a metre from a cocoon just dug open): spores
reach the head after about 12 s, the air is at 13% after 37 s, and the lungs
pass 35% and health starts to go after about 55 s; it only gets worse as the
fungus spreads (about 60 voxels a minute from one 0.6 m hole at first). The vehicle's
cab is sealed and filtered: nothing gets in while driving.

On screen (`march.comp`, `applyBreath`, from the `playerBreath` vec4 the CPU
puts in the edit buffer): a yellow-green haze creeps in from the edges and the
colour drains as the load grows; as health goes the view closes in and darkens
with a heartbeat; choking fades it out. A meter (health, with the spore load
above it) sits bottom left while either matters, and a line of text warns
("SPORES IN THE AIR", "THICK SPORE CLOUD", "GET TO CLEAN AIR").

## Tests

- `--plant-stats` prints counts of shell, flesh and puffball voxels;
  `--plant-stats --find-material 25` lists cocoons with a camera view of each.
- `--lungs L,H` starts with that spore load and health, to see the screen.
- Headless runs print `breath:` lines (spores at the head, load, health,
  coughs, choking) every second while there is anything to report.
