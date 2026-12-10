# Wide cave floors and light beacons

## Halls: caverns with floors to walk on

The cave generator (`shaders/cave_gen.comp`, `hallAt`) adds **halls**: wide caverns with flat floors, one storey of them every 12 m from 3 m above the lava level up (with the default 64 m height: floors at about 16, 28, 40 and 52 m).

- A storey's halls are where a low-frequency 2D noise of the map is high, so they are tens of metres across (the largest in a 96 x 96 m test patch is about 4,400 m² of floor). Storeys are offset so halls do not stack.
- The floor rolls by under a metre (0.05 to 0.85 m over the storey's base), well under the miner's 0.45 m step-up per voxel step, so you can walk and drive across it.
- The ceiling is low (about 2 m) where the hall meets the rock and up to about 8 m in the middle.
- Under a hall's floor 2.5 m of rock is kept whole. Only the water shafts go through it, so the old chambers and tunnels below do not punch holes in the floor. Chambers above can still open the ceiling up.
- The old chambers, giant caverns, tunnels, spawn chamber, shafts, vents and veins are all still there. Magma veins in the band below 45% of the height show as glowing seams in some hall floors.

Measured with a CPU copy of the generator on a 96 x 96 m patch (0.4 m columns; floor points with 1.8 m of headroom above the lava): floor in connected walkable areas of at least 100 m² went from about 10,900 m² to 19,300 m², and the share of open space at eye level on the 28 m storey from 43% to 63%.

## Light beacons

Tool 4 places a **light beacon**: a 0.6 m post (3 voxels of `MAT_BEACON`) standing out of the face under the crosshair, within 5 m: up from a floor, down from a ceiling, sideways out of a wall. It only grows into open air and pushes water out of its way.

- A light cell (4^3 voxels) holding any beacon emits `BEACON_LIGHT`, a cold blue, through the same light flow as lava (`cellLightSource` in `common.glsl`, used by `light_init`, `edit` and `liquid_sim`). The post itself glows and breathes slowly in `march.comp`.
- Beacons are terrain, so they are kept when the window moves away and in saves, like dug holes.
- They show on the sonar map as bright blue cells (`MAP_BEACON`), so a trail of beacons is a way back.
- The pickaxe, the drill, the vehicle's bore and blasts knock them down.
- Thermal views (sonar, map) weigh light by `lightHeat`, so lava's red light reads warm as before and a beacon's blue hardly does.

Headless: `--beacon F:x,y,z` places one standing up from the air voxel at x,y,z metres at frame F; `--use F:beacon` uses the tool at the crosshair.

Note for llvmpipe: counting beacons in the same 64-voxel loop as lava and air in `edit.comp` made llvmpipe's compiled shader crash on any edit, so beacons are counted in a second loop there, only for cells that are not all air.
