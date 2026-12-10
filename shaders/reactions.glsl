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
const uint GAS_BLAST_MIN_BURN = 64u;
const uint GAS_BLAST_CHANCE = 6u;
const float GAS_BLAST_MIN_R = 2.5;      // voxels
const float GAS_BLAST_R_PER = 1.0 / 48.0;
// Chance (of 255) that a gas blast breaks a rock voxel inside its radius: gas
// cracks and enlarges a pocket rather than cratering it.
const uint GAS_BLAST_BREAK = 150u;
// Charges: the blast sets the air alight this far out (times its radius) and
// raises this much dust (drawn with the steam).
const float BLAST_FIRE_REACH = 1.6;
const uint BLAST_DUST = 90u;
