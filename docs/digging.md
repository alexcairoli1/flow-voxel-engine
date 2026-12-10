# Digging and explosives

The player can now change the cave: a pickaxe and a drill cut rock, and charges blast it.
Opened space joins the flows straight away, so digging and blasting reroute water, lava
and gas. Burning explosive gas blows out rock too, and fire or a blast sets off nearby
charges, so explosions chain.

Gate kept from the flows work: **the flow tick (liquid + gas, now including edits) stays
under 1.5 ms at 128 m on the RTX 3070 laptop.**

## Tools

| Key | Tool | What it does |
| --- | --- | --- |
| 1 | Pickaxe | Left click (or hold) knocks out a ragged 0.5 m chunk of rock or basalt within 4 m, one swing every 0.3 s |
| 2 | Drill | Hold left mouse: bites into rock or basalt within 3 m every flow tick, about 1.5 m/s into a face |
| 3 | Charges | Left click places a charge on the surface under the crosshair (within 6 m, at most 16) |
| 4 | Light beacon | Left click stands a 0.6 m blue light post on the face under the crosshair (within 5 m): up from a floor, down from a ceiling, out of a wall. It lights the cave around it, shows on the sonar map, and the pickaxe, drill or a blast knocks it down |
| Right mouse or X | Detonator | Sets off every placed charge, 0.12 s apart |

A crosshair marks what the tools aim at; the stats overlay's last line shows the tool, the
distance to the surface and the number of charges. Placed charges are small dark spheres
with a blinking red light that blinks fast once lit.

Neither the pickaxe nor the drill cuts magma, lava, or the springs and vents.

## What a blast does

A charge blast (radius 2.4 m, ragged edge):

- turns rock and basalt into air;
- frees magma veins as full lava cells, which then flow (blasting a vein in a ceiling makes a lavafall);
- boils the water inside the crater into steam;
- sets the air alight out to 1.6 times its radius: explosive gas there burns, and charges there go off;
- raises dust (drawn with the steam) and lights the cave for a moment through the burning-gas light.

Other charges within 1.6 times the blast radius go off 0.1 s later, and any charge whose
80 cm gas cell catches fire (burning gas, or another blast's fire) goes off 0.05 s later.

Burning explosive gas that is dense (at least 64 of 255 burning in one tick) asks for a
gas blast, 1 in 6 such cells per tick: a smaller blast (0.5 to 0.9 m) that breaks about
60 % of the rock inside it. A gas pocket that goes up cracks and enlarges its chamber
rather than cratering it. Sparse gas that burns as it seeps out of a vent never blasts.

## How it works

- `shaders/edit.comp` carries out edits, one workgroup per edit, at the start of a flow
  tick before the liquid bricks are listed: first the player's edits for this frame
  (uploaded with `vkCmdUpdateBuffer`, at most 64 a tick), then the blasts burning gas asked
  for last tick (an indirect dispatch, at most 256). Each edit carves its ragged sphere,
  sets fire and dust in the gas grid, recomputes the light sources and openness of the
  light cells it touched (the rule in `light_init.comp`), and marks the liquid bricks and
  gas tiles around it changed, so this tick's lists wake them and the liquid and gas next
  to the new space start moving into it on the same tick.
- `shaders/gas_sim.comp` appends gas blasts to the same edit buffer (`shaders/edits.glsl`).
- `shaders/march.comp` writes what the centre pixel hits (the tools' aim), draws the
  charges and the crosshair.
- `src/tools.h` / `src/tools.cpp` hold the tools (reach, size, pace in `Tools::Tuning`),
  the charges, their fuses and the chain rules. Each frame reads back the pick result and
  the gas cell of every charge, one frame late at most.
- Opening space wakes the light window around the camera for 3 s, like moving lava does.
- Edit and gas-blast rates live with the other rates in `shaders/reactions.glsl`.

## Testing tools

Headless runs can script the tools (positions in metres):

- `--dig F:x,y,z[,r]` digs a hole of radius r (default 0.5 m) at frame F.
- `--charge F:x,y,z` places a charge, `--detonate F` sets them all off.
- `--use F:pickaxe|drill|charge[,N]` uses a tool on whatever the crosshair is on, holding
  the button for N frames.
- `--snap F` also saves frame F (named after `--screenshot` plus `_fF`).

The run prints when charges go off and where burning gas blew out rock, the slowest flow
tick, and what the crosshair is on (handy for aiming test charges).

Scenes in the 128 x 64 m world (`--extent-m 128 --height-m 64`):

- Ceiling blast that frees magma into a lavafall:
  `--frames 300 --camera 118,17,11,299,12 --charge 200:105.5,21.4,19.1 --charge 200:103,21,19.1 --detonate 250 --snap 253 --snap 262`
- Gas fire setting off charges in a tunnel (the pocket ignites by itself at about frame 576 since the vents breathe, and again around frame 2274; it was frame 270):
  `--frames 300 --camera 28.8,25.0,123.5,180,35 --charge 100:28.8,30.4,121.4 --charge 100:28.8,27.6,121.4 --snap 270 --snap 273`
- Drilling the floor where a waterfall lands: `--frames 330 --camera 24,17,13,212,-28 --use 150:drill,60`

## Known limits

- Dug and blasted rock disappears; there is no rubble or inventory yet.
- Charges stay where they were placed even if the rock under them is blasted away.
- A blast does not push liquids or gas outward; it only opens space, boils water and sets fire.
- Edits only remove material. Building (placing rock, sealing a leak) is not in yet.
- Light outside the window around the camera updates only when the camera comes near.

## Results (RTX 3070 Laptop, 2560x1440 headless, d258376)

Nothing else heavy on the GPU. Flow tick = liquid + gas, edits included; ms.

| Run | Liquid | Gas | Light | March | GPU total (settled) | Slowest tick |
| --- | --- | --- | --- | --- | --- | --- |
| 128 m gate, 900 frames, no edits | 0.89 | 0.12 | 0.21 | 2.57 | 3.79 | 1.59 |
| 128 x 64 m, ceiling blast frees magma | 0.90 | 0.15 | 0.19 | 2.25 | 3.49 | 6.58 (frame 265, lava pouring) |
| 128 x 64 m, gas fire sets off 2 charges | 0.92 | 0.15 | 0.19 | 2.44 | 3.69 | 6.20 (frame 283, second charge) |
| 128 x 64 m, 16 charges at once | 0.79 | 0.13 | 0.17 | 2.52 | 3.61 | 1.48 |
| 256 m, 600 frames | 1.21 | 0.08 | 0.22 | 2.10 | 3.61 | 2.22 |

**Gate kept:** 1.01 ms per tick at 128 m (main: 0.97). The edit passes cost nothing
measurable when idle.

### The "6 ms tick after a blast" was the benchmark, not the blast

The two blast runs above had one tick of about 6 ms. Both were the only runs that saved
snapshots mid-run (`--snap`); the 16-charge run, which frees more magma, saved none and
stayed at 1.48 ms. The awake brick count did not jump either (about 12,200, as before the
blast). Saving an 11 MB snapshot leaves the GPU idle for a moment, the laptop GPU drops its
clocks, and the next frames run slow on every pass, march and light included.

Headless runs now print every tick over 2.5 ms (or twice the running average) with all
pass times, flag the ones within 30 frames of a snapshot, and report the slowest tick away
from snapshots separately. Snapshots are also written in one go instead of per pixel.

Re-run on the RTX 3070 Laptop (8ec5ca3, nothing else on the GPU), ms:

| Run | Snapshots | Slowest tick | Slowest away from snapshots | Liquid | Gas | Light | March | GPU total (settled) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Ceiling blast frees magma | 2 | 3.86 (after a snapshot; march 5.7 ms then) | 2.04 | 0.88 | 0.14 | 0.18 | 2.27 | 3.47 |
| Ceiling blast frees magma | none | **1.91** | | 0.79 | 0.13 | 0.16 | 2.04 | 3.12 |
| Same, repeated | none | 1.85 | | 0.80 | 0.13 | 0.16 | 2.04 | 3.13 |
| Gas fire sets off 2 charges | 2 | 3.94 (after a snapshot; march 9.3 ms then) | 2.01 | 0.87 | 0.14 | 0.17 | 2.51 | 3.70 |
| Gas fire sets off 2 charges | none | **1.81** | | 0.79 | 0.13 | 0.17 | 2.21 | 3.30 |

Without snapshots no run had a spike: the worst single tick is 1.8 to 1.9 ms (about the
gate run's 1.59 ms worst plus noise), and the average stays at 0.9 ms. So freed lava does
not need its own budget yet; the source budget already bounds the awake set. Benchmark
spikes with `--snap` in the command line are expected and are marked in the output.
