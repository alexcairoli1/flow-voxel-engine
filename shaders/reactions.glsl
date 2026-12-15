// Flow and reaction rates for every element, in one place.
//
// The plan wants reactions as a data table that can be tuned live; this file
// is that table's first form (compile-time constants). Amounts are 0..255 per
// cell; rates are per 30 Hz tick.

// --- Water (20 cm cells) -----------------------------------------------------
const uint WATER_MIN_SPREAD = 12u;  // thinner water does not spread sideways
const int WATER_SPREAD_DIV = 4;     // sideways flow = difference / this
// Water enters from above: surface inlets pour, aquifer seeps drip. Most each
// voxel adds per tick, before the source throttle (liquid_sim.comp).
const uint INLET_RATE = 255u;
const uint SEEP_RATE = 24u;

// --- Lava (20 cm cells, same images as water) --------------------------------
// Viscous: falls slower, needs a thicker layer to spread, spreads slowly.
const uint LAVA_FALL_RATE = 32u;
const uint LAVA_MIN_SPREAD = 40u;
const int LAVA_SPREAD_DIV = 12;
const uint LAVA_VENT_RATE = 40u;
// A thin, still lava cell with no thick lava beside it crusts to basalt with
// this chance per tick (1 in N), so flows leave rock behind as they thin out.
const uint LAVA_CRUST_CHANCE = 24u;

// --- Water meets lava ---------------------------------------------------------
// Water touching anything hot boils off this much per tick and becomes steam.
const uint BOIL_RATE = 24u;
// Lava touching at least this much water quenches to basalt, 1 in N per tick.
const uint QUENCH_MIN_WATER = 8u;
const uint QUENCH_CHANCE = 3u;
// Water boiled per unit of steam made (a 20 cm cell's water fills a lot of
// the 80 cm gas cell above it).
const uint STEAM_PER_WATER_DIV = 1u;

// --- Gases (80 cm cells) ------------------------------------------------------
// Buoyancy: share of the gas that moves one cell up (steam, explosive) or down
// (toxic) per tick, as a divisor. Diffusion: difference / divisor to each of
// the four sideways neighbours (>= 5 keeps it conservative).
// Divisor 6 moves a plume roughly 4 m/s at 80 cm cells and 30 Hz.
const uint STEAM_RISE_DIV = 6u;
const uint FIRE_GAS_RISE_DIV = 8u;
const uint TOXIC_SINK_DIV = 8u;
// Toxic and explosive gas come to rest stacked: each cell nearer the floor
// (toxic) or ceiling (explosive) holds this much more than the next one away.
// Smaller spreads a pocket deeper and thinner. Steam always rises.
const int TOXIC_LEAN = 48;
const int FIRE_GAS_LEAN = 48;
const uint STEAM_DIFFUSE_DIV = 12u;
const uint TOXIC_DIFFUSE_DIV = 14u;
const uint FIRE_GAS_DIFFUSE_DIV = 10u;
const uint GAS_MIN_DIFFUSE = 3u;
// Steam away from heat condenses (vanishes, for now): one unit every N ticks.
const uint STEAM_COOL_TICKS = 2u;
// Vents stop adding gas once their cell holds this much.
const uint VENT_GAS_CAP = 200u;
const uint VENT_GAS_RATE = 2u;  // per vent voxel per tick
// Vents blow for this many ticks of every cycle (30 ticks a second).
const uint VENT_CYCLE_TICKS = 1800u;
const uint VENT_ON_TICKS = 450u;

// Explosive gas ignites from heat (lava or magma in the cell) or a burning
// neighbour, then burns fast as a front; the flame fades over a few ticks.
const uint IGNITE_MIN = 6u;
const uint IGNITE_NEIGHBOUR_FIRE = 96u;
const uint BURN_RATE = 96u;
const uint FIRE_DECAY = 40u;
const uint SMOKE_PER_BURN_DIV = 3u;  // burnt gas leaves some vapour behind

// --- Digging and blasting -----------------------------------------------------
// Explosive gas burning this much in one tick (dense gas) blows out rock, 1 in
// N cells per tick, as a blast of radius GAS_BLAST_MIN_R + burnt * GAS_BLAST_R_PER.
// A dense pocket going up blows its space out by a metre or two all round
// (it was 0.5-0.9 m, 1 cell in 6, cracking 60% of the rock).
const uint GAS_BLAST_MIN_BURN = 40u;
const uint GAS_BLAST_CHANCE = 3u;
const float GAS_BLAST_MIN_R = 4.5;      // voxels (0.9 m)
const float GAS_BLAST_R_PER = 1.0 / 16.0;  // + 6 voxels at the full burn rate: up to 2.1 m
// Chance (of 255) that a gas blast breaks a breakable voxel inside its radius:
// a little ragged, so the pocket's walls come out torn rather than round.
const uint GAS_BLAST_BREAK = 225u;
const uint GAS_BLAST_DUST = 60u;
// Charges: the blast sets the air alight this far out (times its radius) and
// raises this much dust (drawn with the steam).
const float BLAST_FIRE_REACH = 1.6;
const uint BLAST_DUST = 90u;
// Spores raised by the scraper scrubbing moss off (dust, 0..255, in its gas cell).
const uint SCRUB_DUST = 18u;

// --- Sand and mud (sand.comp) -------------------------------------------------
// Sand falls a voxel a tick (6 m/s at 20 cm) into open space below, whole
// columns at once within a brick, and slides down a slope steeper than 45
// degrees. Mud clings to rock beside it; unheld, it drops in clumps (1 in
// MUD_DROP_CHANCE ticks per column) and keeps steep sides (slides 1 in
// MUD_SLIDE_CHANCE). Water beside it (WET_MIN) makes it slump like sand.
const uint MUD_DROP_CHANCE = 3u;
const uint MUD_SLIDE_CHANCE = 10u;
const uint MUD_WET_MIN = 24u;
// Sinking through water is slower: 1 in N ticks.
const uint SAND_SINK_CHANCE = 2u;

// --- Plants (plants.comp) -----------------------------------------------------
// Moss, fungi and vines live only in a beacon's cold blue light. Each tick
// every light cell (80 cm) near the camera looks at PLANT_SAMPLES random
// voxels of its own and applies the rules below; chances are of 65536 per
// look. A voxel is looked at about once a second at 2 samples a cell.
const uint PLANT_SAMPLES = 2u;
// How blue the light must be: light.b minus 0.6 light.r (lava's light is red, so
// it does not count). Below MIN plants die back; growth ramps up to FULL.
const float PLANT_LIGHT_MIN = 0.03;
const float PLANT_LIGHT_FULL = 0.2;
// Heat that burns plants (lightHeat of the light in the cell; lava's own
// surface cell is ~2.7), toxic gas and flame that kill them (0..255).
const float PLANT_HEAT_MAX = 0.35;
const uint PLANT_TOXIC_MAX = 24u;
const uint PLANT_FLAME_MIN = 16u;
// Moss: spreads from mossy neighbours, and seeds itself on bare lit rock
// (scaled by the light squared, so it starts close to the beacon).
const uint MOSS_SPREAD = 12000u;
const uint MOSS_SEED = 90u;
const uint MOSS_WITHER = 600u;  // in the dark, back to bare rock
// Fungi: caps on lit mossy floor, in patches (share of floor that can hold one).
const uint FUNGUS_GROW = 500u;
const uint FUNGUS_ROT = 400u;
const float FUNGUS_PATCHES = 0.4;  // share of 1.6 m patches with fungi
const float FUNGUS_DENSITY = 0.3;  // share of a patch's voxels
// Vines: start under lit mossy ceiling, grow down a voxel at a time to a
// length set per strand, die back to dead vines in the dark, revive in light.
const uint VINE_START = 1200u;
const uint VINE_GROW = 4000u;
const uint VINE_DIE = 500u;
const uint VINE_REVIVE = 2500u;
const float VINE_STRANDS = 0.10;  // share of ceiling voxels that can start a strand
const int VINE_MIN_LEN = 3;       // voxels
const int VINE_MAX_LEN = 22;
// Dead vines the generator hangs from cave ceilings (plants.comp, seed mode):
// share of 3.2 m ceiling patches that have them, share of a patch's ceiling
// voxels that start a strand, and strand length in voxels.
const float DEAD_VINE_PATCHES = 0.15;
const float DEAD_VINE_DENSITY = 0.06;
const int DEAD_VINE_MIN_LEN = 2;
const int DEAD_VINE_MAX_LEN = 11;

// --- Crystals (plants.comp) ---------------------------------------------------
// Purple crystals glow (CRYSTAL_LIGHT, common.glsl) and grow where other
// light falls on them: the light's green part (beacons, lava, daylight; their
// own purple light has none), from CRYSTAL_LIGHT_MIN, ramping to FULL.
// Chances are of 65536 per look, like the plants'.
const float CRYSTAL_LIGHT_MIN = 0.02;
const float CRYSTAL_LIGHT_FULL = 0.25;
// Crust spreads over the rock face from crust beside it, within a cluster.
const uint CRYSTAL_SPREAD = 6000u;
// Spikes start from lit crust into the open air in front of it, and grow
// a voxel at a time along their way to a length set per spike.
const uint SPIKE_START = 6000u;
const uint SPIKE_GROW = 14000u;
const float SPIKE_STRANDS = 0.32;  // share of crust voxels that can start a spike
const int SPIKE_MIN_LEN = 2;
const int SPIKE_MAX_LEN = 12;
// Clusters: crust spreads only within CRYSTAL_CLUSTER_M of a cluster's
// centre (cells of 4 m, one cluster at most per cell).
const float CRYSTAL_CLUSTER_M = 1.2;
// Seeds the generator puts in cave walls: share of 4 m cells with a
// dormant cluster (a patch of crust and a few short spikes, glowing faintly).
const float CRYSTAL_SEED_CELLS = 0.035;
// A seed is the middle of its cluster (this share of the radius); light grows the rest.
const float CRYSTAL_SEED_REACH = 0.4;

// --- Spore fungus (plants.comp) and its spore cloud (gas_sim.comp) -------------
// Sealed in its cocoon the fungus sleeps; a fungus voxel with open air beside
// it is awake. Awake, each look (about once a second per voxel; chances of
// 65536) it may spread onto rock, moss or cocoon shell next to it that also
// has open air beside it, grow a puffball in the air above it, and breathe
// spores into the air. Flame or lava touching it burns it.
// SPORE_SPREAD: a patch's edge creeps about a metre a minute.
const uint SPORE_SPREAD = 5000u;
const uint SPORE_CAP_GROW = 2500u;
const float SPORE_CAP_DENSITY = 0.22;  // share of spore floor that can carry a puffball
const uint SPORE_EMIT_CHANCE = 55000u;  // of 65536, per look at awake flesh
const uint SPORE_EMIT_FLESH = 12u;      // spores added (of 255 in an 80 cm cell)
const uint SPORE_EMIT_CAP = 30u;        // a puffball, every look
const uint SPORE_CELL_CAP = 230u;       // no more breathed into a cell this thick
const uint SPORE_BURN = 40000u;         // chance a look at burning fungus burns it away
// The cloud: drifts down slowly (spores are a little heavier than air) and
// comes to rest stacked SPORE_LEAN per cell; spreads sideways slowly; settles
// out at random, a unit at a time with a chance of amount / SPORE_SETTLE_TICKS
// per tick: it fades with a time constant of SPORE_SETTLE_TICKS (3 minutes),
// so a cloud lasts a few minutes once its fungus is gone.
const int SPORE_LEAN = 6;
const uint SPORE_SINK_DIV = 10u;
const uint SPORE_DIFFUSE_DIV = 16u;
const uint SPORE_SETTLE_TICKS = 5400u;
// Spores this thick catch fire from heat or a burning neighbour, burn off
// this much a tick, and flare up (gas flame channel) with a little smoke.
const uint SPORE_IGNITE_MIN = 40u;
const uint SPORE_BURN_RATE = 80u;
const uint SPORE_FLAME = 200u;
const uint SPORE_BURN_SMOKE = 6u;
// Cocoons (plants.comp, seed mode): a nest of 1-4 pods may sit on a cave
// floor in this share of chunks (6.4 m cubes); each pod an upright egg of
// fungus in a shell, 1-1.6 m wide.
const float COCOON_NEST_CELLS = 0.03;
