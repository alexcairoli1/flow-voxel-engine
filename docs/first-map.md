# The first map: the jungle sinkhole

`fve --world sinkhole` starts the first map: a hole 60 m across in a jungle floor, a garden at the bottom of it, and under that 200 m of caves to dig and swim down through, water, then dry caves, then lava. It follows the plan doc and the Blender concept (`concept_art/scripts/sinkhole.py`). The endless caves are still the default (`--world caves`).

![The garden from the spawn: waterfall, plunge pool, stream](images/first-map/garden.jpg)

## Layout

Map coordinates are metres, x east, y north, z up, z = 0 the jungle floor. The hole's axis is world (64, 64); map z = 0 is world height 268.8 m; the world is 288 m tall.

| Depth | Layer | What is there |
| --- | --- | --- |
| above 0 | Jungle rim | Trees (basalt trunks, moss crowns), moss and a stream that rises from a spring under a boulder and runs to the north lip |
| 0 to -64 | The hole | A bell: 30 m radius at the lip, 43 m over the garden, so the walls overhang. Vines hang from the overhang. A waterfall bursts from a spring line in the north wall and falls 35 m |
| -64 | The garden | Mossy floor in daylight, trees, the plunge pool, a stream to a swallet in the east wall, fungi |
| -72 to -130 | Drowned galleries | Cave levels flooded up to the water table at -82: sumps to swim, dry tubes above the water. A cenote gallery under the garden with a crack of daylight; the swallet drains into it |
| -129 to -131 | Seal | Solid rock between the water and the dry caves: dig through it and the galleries drain down |
| -130 to -190 | Dry series | Cave levels and wide halls (the cave generator's), a big flat hall with fallen blocks at (-8, 12, -154), toxic gas on floors, explosive gas under roofs |
| -190 to -238 | Hot zone | Levels, magma veins, lava vents in roofs, basalt |
| -235 to -262 | Lava floor | A chamber 80 m across, lava up to -250 with basalt crust islands |

Two ways down from the garden: swim through the swallet into the drowned galleries, or drop down the **old mine shaft** at map (22, 20), which goes straight to the dry series (-139) inside a sheath of rock through the drowned band, with ledges on alternate sides every 10 m. Below that, the cave levels' pitches, digging and charges.

**The edge** is a granite casing about 50 m out from the axis, from 5 m under the jungle floor down: a new material (`MAT_GRANITE`, id 15) that no tool, blast or drill breaks.

The cave levels, their passage shapes (tubes, canyons, keyholes, crawls), pitches and halls are the cave generator's own functions, worked out in a virtual height: storey `s` of the virtual world is map height `-234 + 12 s`, so storeys 0 to 8 are the hot zone and dry series and 9 to 13 the drowned band.

## What changed in the engine

- **The window moves up and down.** A world taller than the window (`EngineConfig::worldHeight`) streams in y as well: a flat slab comes in and goes out as the camera goes down or up, generated in rows of chunks over the next frames; changed chunks are kept and come back as in x and z (chunk keys and pack/unpack now carry the y origin). The caves world is unchanged: its window is the world's full height. Saves record which world they are of (save version 3).
- **The sinkhole window** is 128 x 128 x 128 m (`--height-m` changes the height), still across (the map fits, so it does not move in x and z; the camera is kept inside it), and its middle sits 16 m above the camera, so the rim stays in view from the garden.
- **Daylight.** Air in the open sky and in the hole gives off daylight into the light volume (dimmer with depth), so the garden is lit by light propagation and the cave beyond a dug opening gets it too. Rays that leave the window above ground draw an overcast sky; in daylight, haze goes towards the sky's colour and the dust and motes are off. How much daylight the camera is in comes from `daylightAt()` (common.glsl), which fades over a few metres below the garden floor and past the hole's edge; an earlier hard cut-off 1.5 m above the floor switched night dust on when the camera dipped low over the garden, and the dust, lit by the daylight in the light volume, filled the view with white fog. The dust and motes also take only the coloured part of the light volume in the sinkhole (`dustLight()`), so daylight that reaches side caves does not turn their dust white. Plants take daylight as they take beacon light (moss, fungi and vines live in it); daylight does not count as heat for them.
- **Sources at a brick's edge.** A spring, seep or lava vent just above a brick now keeps that brick simulated. Before, a source sitting on the top row of a brick could pour into a sleeping brick below and nothing came out (the caves' inlets happened to sit inside their bricks).
- `--list-sources` no longer treats material ids above 9 as sources.

## Running

```
fve --world sinkhole
```

You start on foot on the garden floor facing the waterfall; the drill vehicle is parked nearby (E). F flies.

Headless cameras used for the PR screenshots (20 cm voxels, 1280 x 720):

```
fve --headless --world sinkhole --frames 240                                   # garden, from the spawn
fve --headless --world sinkhole --camera 64,276,114,180,-28 --frames 200        # the rim, looking into the hole
fve --headless --world sinkhole --camera 60,207.5,74,5,38 --frames 240          # the waterfall from the garden
fve --headless --world sinkhole --camera 64,31,30,0,-10 --frames 120            # the lava floor
fve --headless --world sinkhole --camera 36,117.5,76,90,-3 --frames 150 \
    --beacon 2:50,115.4,72 --beacon 2:62,115.4,80 --beacon 2:72,115.4,70         # the dry hall, lit by beacons
```

Descent test (down the mine shaft and back up, 40 cm voxels for speed on a CPU renderer):

```
fve --headless --world sinkhole --voxel-cm 40 --validation --camera 86,207,84,0,-30 \
    --dig 5:86,205.5,90,1.5 --waypoint 30:86,207,84 --waypoint 330:86,133,84 --waypoint 630:86,207,84
```

The window moves 10 times, keeps 243 changed chunks, no validation errors, and the hole dug at the start is there on the way back.

## RTX 3070 laptop, 2560 x 1440 (headless)

| Run | Average | Slowest GPU frame | Frames over 10 ms |
| --- | --- | --- | --- |
| Sinkhole, spawn (900 frames, twice) | 6.62 / 6.67 ms | 9.39 / 8.94 ms | 0 / 0 |
| Sinkhole, descent down the shaft to the lava and back (1300 frames, 48 window moves) | 3.04 ms | 6.64 ms | 0 |
| Sinkhole, rim | 5.89 ms | 8.21 ms | 0 |
| Caves 1 km walk, this branch / main | 3.50 / 3.52 ms | 10.32 / 10.82 ms | 2 / 4 |

At the spawn and rim about 90% of the frame is the ray march (the open hole is a long view, 5.2 to 6 ms). Liquid, gas and light stay under 0.35 ms there. The slowest window move on the descent took 1.88 ms; frames that moved the window averaged 3.97 ms. The sinkhole window holds 918 MB of GPU volumes (the caves' 467 MB).

| | |
| --- | --- |
| ![Rim](images/first-map/rim.jpg) | ![Waterfall](images/first-map/waterfall.jpg) |
| ![Lava floor](images/first-map/lava.jpg) | ![Dry hall with beacons](images/first-map/dryhall.jpg) |

## Not in this version

- Trees use moss and basalt (material ids are full): no separate leaf or bark material.
- The rim stream's water pools near its spring more than it flows; the waterfall comes from the wall's spring line.
- No air bells of toxic gas in the drowned galleries yet, and no timbered mine works.
- The sky is a flat overcast colour; no sun direction or shadows from it.
