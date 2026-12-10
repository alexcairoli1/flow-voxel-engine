# Flows: lava, steam, toxic gas, explosive gas

The plan's flow simulation (its Phase 2), built ahead of streaming and edits. Water,
lava, steam, toxic gas, explosive gas and light now move and react in the same world.

Gate from the plan: **water meets lava and makes steam; the simulation stays under 1.5 ms.**

## What happens in the world

| Element | Where it comes from | How it moves | What it does |
| --- | --- | --- | --- |
| Water | From above: surface inlet shafts and aquifer seeps (see [water.md](water.md)) | Falls, then levels out sideways | Boils to steam where it touches lava, magma or a lava vent; quenches lava to basalt |
| Lava | Pools at the bottom (one flat level, so they start at rest); lava vents in mid-level ceilings | Same rules as water but viscous: falls at most 32/255 a tick, needs a thick layer to spread, spreads slowly | Thin, still lava crusts to basalt; touching water it quenches to basalt; lights its surroundings as it moves |
| Magma veins | In the rock (were static "lava" in Phase 0) | Never moves | Glows, heats: boils water and ignites gas |
| Steam | Made by boiling water | Rises about 4 m/s, spreads under ceilings | Condenses away from heat; dims light; drawn as white fog lit by the lava |
| Toxic gas | Vents in floors; pockets in toxic zones from the start | Sinks, pools in low pockets, spreads slowly | Dims light; drawn as a green haze |
| Explosive gas | Vents in ceilings; pockets in firedamp zones from the start | Rises, collects in ceiling pockets | Ignites from heat or flame next door; burns as a fast front that lights the cave and leaves some vapour |

All rates are in `shaders/reactions.glsl`, the first form of the plan's reaction table
(compile-time constants for now; live tuning through a debug UI comes later).

## How it works

### Liquids: water and lava share one set of images

A cell's fluid amount (0 to 255, in the `waterA`/`waterB` images) is water when the
cell's material is AIR and lava when it is LAVA, so no extra memory was needed. Lava
flowing into an empty cell turns its material to LAVA; lava draining away turns it back to
AIR; quenching or crusting turns it to BASALT.

`liquid_sim.comp` (was `water_sim.comp`) keeps Phase 0's scheme: one workgroup per awake
8x8x8 brick, two steps (fall, then spread), every flow computed from the old state for a
pair of cells so the steps are conservative without atomics. Both steps run in one
dispatch: the workgroup loads a 12^3 tile once, runs the fall step for the brick and the
ring of cells around it into shared memory (neighbouring bricks compute that ring the same
way), then the spread step, and writes the brick once into the other water image. The
engine keeps two descriptor sets with the water bindings swapped and flips them each
tick, so binding 1 is always the current water for every other pass. A brick falls asleep
only after a tick where nothing moved, so both images agree wherever bricks sleep. Bricks
with no liquid and no source within two cells skip the steps. Reactions are decided per
cell from the same old state, so both cells of a pair agree: water beside something hot
boils, lava beside water quenches (1 in 3 per tick, so the crust grows as a front), and a
cell that receives both water and lava in the same pass becomes basalt.

Material changes are written in place. A neighbouring brick can read the old or the new
material during the same pass, which can lose or duplicate a little liquid at a lava
front. Accepted for now: the front is where liquid is being destroyed anyway.

The tick also refreshes, for the 2x2x2 light cells the brick covers, the light
source (how much hot material, if it has an exposed surface) and how open the cell is.
That keeps the light and the gas walls up to date as lava moves, at no cost to sleeping
bricks.

### Gases: a coarse grid of their own

Gas lives on the light grid: one cell per 4x4x4 voxels (80 cm). Each cell holds steam,
toxic and explosive gas (they mix) plus a flame value, as RGBA8. At 256 m that is 2 x
64 MB, plus 64 MB for new gas arriving from the liquids. A gas tile is 8x8x8 cells, which
is exactly one 32^3 coarse occupancy cell.

`gas_list.comp` and `gas_sim.comp` mirror the liquids: tiles sleep unless they changed
last tick or a neighbour changed a cell on the face they share; pass 0 moves gas up or
down between cell pairs (buoyancy), pass 1 mixes with the four sideways neighbours, then
adds new gas and runs ignition, burning and condensation. A cell is open when at least a
tenth of its voxels are air.

Settling. Steam always rises. Toxic and explosive gas use one vertical rule (`lean` in
`gas_sim.comp`) that comes to rest: gas moves towards the floor (toxic) or ceiling
(explosive) until the cell on that side holds `TOXIC_LEAN`/`FIRE_GAS_LEAN` (48) more,
and back if it holds more than that, with a dead zone so small differences don't move.
Before, buoyancy always pushed and six-way mixing pushed back across every layer's
surface, so amounts cycled by a unit or two forever and gas tiles never slept; and any
neighbour holding gas was woken whenever a tile changed, which kept about as many idle
tiles in the list as busy ones.

Vents breathe: each blows for 15 s of every 60 s (`VENT_ON_TICKS`, `VENT_CYCLE_TICKS`),
at its own phase, so its plume settles and sleeps in between. A vent that blew forever
kept its whole plume busy, and that was most of the gas cost. The hiss stops and comes
back, which is something to listen for.

Liquids hand gas over through `gasEmit`, an r32ui image on the gas grid that the liquid
pass adds to with atomics (12 bits of steam, 10 each of toxic and explosive) and the gas
pass reads and clears. Whoever emits also marks the gas tile changed, so it wakes.

### Gas zones

`shaders/gas_zones.glsl` marks blobs of rock, from low-frequency noise, where gas
gathers. Each spans several chambers and the tunnels between them, so it is an area to
cross, seal off, vent or blow up rather than one vent's puff.

- **Toxic zones** sit in the low and middle levels (24% to 58% of the height, above the
  lava pools). **Firedamp zones** sit in the upper levels (above 53%, clear of the magma
  veins and lava vents below). The spawn chamber is kept clear.
- Inside a zone, `cave_gen.comp` adds vents on a denser, jittered grid (one 3x3 column
  candidate per 48 voxels square, against 128 for the world-wide grid): toxic vents in
  floors, explosive vents in ceilings. At 128 x 64 m that is 44 toxic and 136 explosive
  vents, against 27 and 78 before.
- `gas_seed.comp` runs once after `light_init` and fills the zones' pockets so gas is
  there from the start: toxic gas (170) in open cells on a level patch of floor,
  explosive gas (150) in open cells under a level patch of ceiling, except within 1.6 m
  of anything hot so nothing burns at load. Seeded tiles start asleep, like the lava
  pools: the gas rests until something nearby moves (a vent, steam, a blast, a dug
  opening) and wakes it. Waking them all at load kept 15,000 gas tiles busy at 256 m.
- Explosive gas is drawn very faintly on purpose (firedamp you hear, smell or sense
  rather than see); toxic gas shows as the green haze.

Gas vents still pause above an eighth of `--spring-budget` in awake gas tiles (1500 at
the default); with gas settling and vents breathing the 128 x 64 m window stays near 900.

### Light

Light propagation used to stop once settled, because lava never moved. Now, while lava
moves or gas burns or drifts, it runs 4 steps a frame in a 77 m cube around the camera
(`--light-window-m`); far away the light keeps its last converged state until the camera
comes near. Burning gas adds light; steam and toxic gas dim it.

### Drawing gas

After the surface is found, `march.comp` walks the ray again through coarse cells flagged
as holding visible gas (other cells are skipped in one step), sampling the gas volume
once per gas cell (4 voxels, more further out, jittered per pixel), at most 128 samples. Fog is lit by the lava light
volume and the head lamp; flame glows. **G** toggles it, `--no-fog` turns it off headless.

### Budgets

Sources (springs and lava vents) pause while more than `--spring-budget` liquid bricks
are awake. The default is now 12000 (it was 24000): the first RTX 3070 run showed the
128 m world settling at the old budget, about 24,000 awake bricks and 1.6 ms a tick, and
main's water alone reaches the same count after about 16 s. The active set overshoots the
budget by up to a third while flows already under way finish. Gas vents also pause above
an eighth of the budget in awake gas tiles (1500).

Light sources (emission and openness) are only refreshed for bricks where a material
changed that tick. Toxic and explosive gas do not decay, so pockets fill up to the
vent's cap and settle; steam always condenses away.

## Testing tools

- `--list-sources` prints every water inlet, seep and vent in metres, to aim test cameras.
- `--also-camera x,y,z,yaw,pitch` (repeatable) saves more views of the final headless
  frame, named after `--screenshot` with `_1`, `_2`, ...

Good views in the 128 x 64 m world (`--extent-m 128 --height-m 64`) after 300 frames:
`--camera 20,15,13,180,-5` (waterfall onto a lava pool, with crust and steam) and
`--camera 51.2,27,30,0,10` (lava fall from a vent).

## Known limits

- Steam condenses into nothing rather than back into water.
- Gas does not mix up or down by diffusion any more, only sideways; stacked layers
  come from the lean rule.
- Burning gas does not push other fluids. (Dense burning gas now blows out rock; see
  [digging.md](digging.md).)
- Lava cells draw as full blocks whatever their amount, so a thin flow looks chunky
  until it crusts.
- Gas cells are 80 cm, so a gas pocket's edge follows the rock only roughly, and a crack
  narrower than that does not pass gas.
- The light only updates near the camera while flows run.
- Determinism: in-place material writes make lava fronts slightly order-dependent.

## Results (RTX 3070 Laptop, 2560x1440 headless, one flow tick per frame)

First run (4bcf5b7, budget 24000), settled light, ms per tick or frame:

| World | Liquid | Gas | Light | March | GPU total |
| --- | --- | --- | --- | --- | --- |
| 256 m | 2.01 | 0.21 | 0.21 | 2.09 (1.84 no fog) | 4.53 |
| 128 m (gate) | 1.44, rising to 1.6 | 0.20 | 0.22 | 3.08 | 4.93 |
| 128 x 64 m, steam in view | 0.73 | 0.13 | 0.17 | 2.95 (1.94 no fog) | 3.98 |

Gate missed (1.64 ms at 128 m), from the awake-brick count.

After the budget change (8a731df, budget 12000), settled light:

| World | Liquid | Gas | Liquid + gas | Light | March | GPU total |
| --- | --- | --- | --- | --- | --- | --- |
| 256 m, 600 frames | 1.15 | 0.08 | 1.23 | 0.21 | 1.97 | 3.42 |
| 128 m (gate), 900 frames | 0.85 | 0.12 | **0.97** | 0.21 | 2.47 | 3.67 |
| 128 x 64 m, steam in view | 0.72 | 0.13 | 0.85 | 0.17 | 2.74 (1.96 no fog) | 3.75 |

**Gate passed:** water meets lava and makes steam, and the simulation is under 1.5 ms
(0.97 ms at 128 m, steady from about 4 s to 30 s). At 256 m the liquid cost cycles between
about 0.9 and 1.25 ms as sources pause and resume. Looking into thick steam the fog still
adds about 0.8 ms to the march: the next thing to optimise if it matters in play.
