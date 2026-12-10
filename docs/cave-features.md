# Big rooms, the flooded stream level and formations

Steps 3 to 5 of the real-cave study (project files `cave-reference/`), on
top of the cave levels (`docs/cave-levels.md`). Generator code is in
`shaders/cave_gen.comp`. The level code now lives in
`shaders/cave_levels.glsl`, so `gas_seed.comp` can use it too.

## Big rooms

The giant caverns (the low-frequency giant noise above 0.45) now look like
real big rooms (Majlis al Jinn, Son Doong):

- **Flat roof on a bedding plane.** A voxel is open only if the giant noise is
  also high at the top of its 4 m bed (`BED_M`), so the roof is cut flat and
  the walls step out bed by bed going down, like bedding ledges.
- **Breakdown floor.** The floor is raised by slabs, one per jittered 2.6 m
  cell (`BREAKDOWN_M`), each its own height (0.3 to 3.3 m) and tilt, with a
  quarter of the cells left low as gaps. Where a room reaches the lava level
  the slabs stand in the lava lake as islands.
- **Few ways in.** A shell of solid rock around each room (giant noise 0.37 to
  0.45) that chambers, branches and climbing tunnels do not cut. Only trunk
  passages, pitches and water shafts get through it.

## The flooded stream level

The lowest cave level is the stream level, flooded to a water table
0.55 m over its storey's base (`STREAM_WATER_M`, about 16.35 m with the
default 64 m height):

- Its passages hold shallow water, and its canyons and keyhole slots are
  full.
- Where a passage **sags** (by up to 2.4 m, `SAG_M`, over about 40 m) its roof
  comes down to the water. A tube whose roof stays under the water is a
  **sump**: swim it or drain it. Where 0.2 to 1.4 m of air is left under the
  roof, that pocket is an **air bell**, and `gas_seed.comp` fills it with toxic
  gas, like Movile Cave.
- Under the water table a **sheath** of rock (out to 1.6 passage half-widths,
  up to 0.3 m over the water) seals the passages: halls, chambers, giant rooms
  and climbing tunnels do not cut it, and it holds no magma veins or vents. So
  the water starts at rest and stays at rest. Without the sheath, water
  leaking into chambers and boiling on magma veins doubled the flow tick.
- `occupancy_brick.comp` now wakes a new brick's liquid only if it can move
  (open dry space below or beside it, or the other liquid next to it). Level
  pools and the flooded level start asleep.

## Formations and gours

In the wet zones of the upper caves (the same noise as the aquifer seeps,
above 52% of the height, `FORMATION_FROM`), so a stand of formations means
water overhead:

- One drip point per 0.8 m square (35% of squares). Under a drip point a
  **stalactite** tapers down from the ceiling (0.5 to 1.4 m long), a
  **stalagmite** grows from the floor (half as long), or, where floor and
  ceiling are within 2.4 m, a **column** joins them, slim in the middle and
  flaring at the ends.
- **Gours**: on wet floors, every 0.2 m step down gets a one-voxel lip at its
  edge, so the floor turns into terraces of shallow pools that the seeps fill.

Helictites (the still-air warning) are not in yet: they need their own
material to read at this voxel size.

## Cost

llvmpipe, 200 m walk of 430 frames: liquid 43.3 ms average against 42.0 ms
before (the flooded level settles asleep), chunk generation 47.8 ms against
46.4 ms. The stream level adds about 2,800 m3 of still water per window.

## Testing

Cloud cameras: big room `--camera 46,22,42,180,0`; formations
`28,54.5,36.8,0,0`; flooded stream passage `76,17.3,40.8,45,-8`; air bell
`80.5,16.9,44.5,45,-5`. Screenshots in project files `cave-features/`.
