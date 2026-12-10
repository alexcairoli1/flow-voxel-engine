# Cave levels, branching passages and passage shapes

Real caves are not an even sponge. Survey maps show passages in a few
near-level tiers (old water tables) joined by shafts, and each passage's
cross-section shows how water carved it. The cave generator
(`shaders/cave_gen.comp`) now builds those on top of the existing chambers,
giant caverns and halls. Background: the real-cave reference study
(project files `cave-reference/`).

## Cave levels

- Every hall storey (12 m apart from 3 m above the lava level; with the default
  64 m height, floors at about 16, 28, 40 and 52 m) is also a **cave level**.
- A level's passages run where a 2D noise of the map is near zero. The noise is
  divided by its gradient, so a passage keeps its width where the noise is flat.
  - **Trunks**: noise at 56 m scale, 4 m wide (half-width `TRUNK_HALF_M` 2.0 m).
  - **Branches**: noise at 26 m scale, 2.6 m wide, only where a broad mask
    allows (about half the map), so their loops break into dead ends and side
    passages that join a trunk.
  - The map is domain-warped (9 m) so passages meander. Each level has its own
    offset, so levels do not repeat each other.
- Passage floors roll by ±0.5 m around 0.3 m above the storey's base, so
  passages leave the halls at about floor level.
- **Pitches**: where passages of two levels cross, about a third of the
  crossings (one draw per 24 m cell, `PITCH_KEEP`) get a shaft from the lower
  floor up to 1.5 m above the upper one.
- The older climbing worm tunnels are kept, thinner (`WORM_WIDTH` 0.055, was
  0.075), for the passages that do climb.

## Passage shapes

A slow noise along the passage (34 m scale) picks the cross-section:

| Shape | Share | Shape in the rock |
|---|---|---|
| Tube | about half | round roof over a flat floor (sediment), 3 m high on trunks, 2.4 m on branches |
| Canyon | about a fifth | narrow (1.4 m at the floor to 2 m higher up), floor 2.5 to 7.5 m below the level, rounded off 3.8 m above it |
| Keyhole | about a quarter of trunks | a tube with a 1.1 m slot cut 2.5 to 7.5 m down into its floor |
| Crawl | under a tenth, branches only | a lens under 0.9 m high: dig through or go round |

Canyons and slots of the lowest level stop 1.5 m above the lava level.

## Cost

`main()` works out the levels of a voxel's column once (`levelsAt`) and shares
them with the checks of the voxels above and below. The level above is only
worked out where its canyons can reach or a pitch can join. On llvmpipe a
generated chunk box costs about 37% more than before (stream step on move
frames 46 vs 34 ms there); open space at the section tested went down a
little (41% to 38%), since the chamber threshold is unchanged and the worm
tunnels are thinner.

## Testing

- Headless cameras (cloud, 0.2 m voxels): tube on level 28 m
  `--camera 38.4,29.6,24.8,0,-5`; canyon from `38.0,29.6,29.5`; keyhole
  `32.0,29.6,31.6`; crawl on level 40 m `38.8,40.6,28.4`.
- A CPU copy of the generator (numpy) drew `levels-plan-256m.png` (all four
  levels' passages over 256 m, coloured by level, pitches white) and
  `section-before-after.png` in project files `cave-levels/`.
