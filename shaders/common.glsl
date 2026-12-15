// Shared by every compute shader. All passes use one descriptor set layout
// (bindings listed in src/engine.cpp) and one push-constant block.

layout(push_constant) uniform PushConstants {
    vec4 camPos;    // xyz: camera position in voxel units
    vec4 camFwd;    // xyz: forward; w: tan(fov / 2)
    vec4 camRight;  // xyz: right;   w: aspect ratio
    vec4 camUp;     // xyz: up;      w: exposure
    ivec4 dims;     // xyz: voxel grid size; w: spring budget (water), micro-voxel radius in voxels (march)
    vec4 params;    // x: time (s); y: voxel size (m); z: light decay; w: lamp on (0/1)
    uvec4 misc;     // x: pass (flows), sonar range in voxels (march); y: parity (flows), bit 0 gas fog on (march); z: frame index; w: sim tick
    vec4 sonar;     // xyz: sonar pulse origin in voxel units; w: shell radius in voxels (<= 0: no pulse)
} pc;  // 128 bytes, the guaranteed push-constant minimum: keep it there.

const uint MAT_AIR = 0u;
const uint MAT_ROCK = 1u;
const uint MAT_BASALT = 2u;
const uint MAT_LAVA = 3u;
const uint MAT_SPRING = 4u;       // surface water inlet in the cap over a shaft, feeds the cell below
const uint MAT_MAGMA = 5u;        // glowing vein in the rock: emits light and heat, never flows
const uint MAT_LAVA_VENT = 6u;    // lava source, feeds the cell below
const uint MAT_TOXIC_VENT = 7u;   // toxic gas source in a floor, feeds the gas cell above
const uint MAT_FIRE_VENT = 8u;    // explosive gas source in a ceiling, feeds the gas cell below
const uint MAT_SEEP = 9u;         // aquifer seep in an upper ceiling: drips water into the cell below
const uint MAT_BEACON = 10u;      // light beacon the player placed: solid, glows blue, lights its cell
// Plants (plants.comp): they live only in a beacon's blue light.
const uint MAT_MOSS = 11u;        // living moss on a rock surface: solid, like the rock it covers
const uint MAT_FUNGUS = 12u;      // a fungus cap on mossy floor, in the air voxel above it: not solid to walk
const uint MAT_VINE = 13u;        // a living vine strand hanging from mossy ceiling: not solid to walk
const uint MAT_DEAD_VINE = 14u;   // a dead, dried vine strand (generated in the dark; revives in beacon light)
const uint MAT_GRANITE = 15u;     // the sinkhole's casing: the map's edge, no tool breaks it
// Crystals (plants.comp): glow purple, grow outward in light from other sources.
const uint MAT_CRYSTAL = 16u;     // crystal crust that replaced the rock face it grew on
const uint MAT_SPIKE = 17u;       // 17..22: a crystal spike voxel growing along +x -x +y -y +z -z
// Granular materials (sand.comp): fall when nothing holds them up.
const uint MAT_SAND = 23u;        // pours: falls into open space below and slides down slopes
const uint MAT_MUD = 24u;         // sticky: clings to rock beside it and drops in clumps; wet mud slumps
// Spore fungus (plants.comp): sealed in alien cocoons; once it meets open air
// it spreads over the rock and breathes out a spore cloud (gas_sim.comp).
const uint MAT_COCOON = 25u;      // the cocoon's shell: a hard, ribbed resin; holds the fungus sealed in
const uint MAT_SPORE = 26u;       // glowing fungus flesh: fills a cocoon, and covers rock it has spread over
const uint MAT_SPORE_CAP = 27u;   // a puffball on spore-covered floor, in the air voxel above it: not solid to walk
// Material ids fit in 6 bits (nearby.comp packs them so, with 2 bits of water).
const uint MAT_COUNT = 28u;
// MAT_LAVA is liquid: its amount lives in the fluid images like water's.
// A cell holds water when its material is AIR, lava when it is LAVA.

// Plants that stand in an air voxel: thin, not walls. Sonar reads them as air.
bool isThinPlant(uint m) { return (m >= MAT_FUNGUS && m <= MAT_DEAD_VINE) || m == MAT_SPORE_CAP; }
bool isPlant(uint m) { return m >= MAT_MOSS && m <= MAT_DEAD_VINE; }

bool isSpike(uint m) { return m >= MAT_SPIKE && m < MAT_SPIKE + 6u; }
bool isCrystal(uint m) { return m >= MAT_CRYSTAL && m < MAT_SPIKE + 6u; }
// The way a spike grows (0..5 = +x -x +y -y +z -z) as a unit step.
ivec3 spikeDir(uint m) {
    uint d = m - MAT_SPIKE;
    ivec3 v = ivec3(0);
    v[d >> 1] = (d & 1u) == 0u ? 1 : -1;
    return v;
}
bool isGranular(uint m) { return m == MAT_SAND || m == MAT_MUD; }
bool isSporeFungus(uint m) { return m >= MAT_COCOON && m <= MAT_SPORE_CAP; }
// What a pickaxe, drill or blast breaks (sources and granite stay).
bool isBreakable(uint m) {
    return m == MAT_ROCK || m == MAT_BASALT || m == MAT_BEACON || isPlant(m) || isCrystal(m) || isGranular(m) ||
           isSporeFungus(m);
}

bool isHot(uint m) { return m == MAT_LAVA || m == MAT_MAGMA || m == MAT_LAVA_VENT; }
bool isSource(uint m) { return m == MAT_SPRING || (m >= MAT_LAVA_VENT && m <= MAT_SEEP); }

const uint OCC_SOLID = 1u;
const uint OCC_WATER = 2u;
const uint OCC_SPRING = 4u;  // brick holds a source (spring or vent): always simulated
const uint OCC_GAS = 8u;     // coarse cells only: gas present (the ray marcher draws fog there)
const uint OCC_PLANT = 16u;  // holds fungi or vines (thin plants in the air); OCC_SOLID is for everything else
// A brick's or cell's flag for a non-air material.
uint occFor(uint m) { return m == MAT_AIR ? 0u : isThinPlant(m) ? OCC_PLANT : OCC_SOLID; }

const uint WATER_CAP = 255u;

// Light emitted by a 4x4x4 light cell that is all lava (scaled by how much is).
const vec3 LAVA_LIGHT = vec3(1.0, 0.32, 0.06) * 6.0;
// Light emitted by a light cell holding a beacon (any amount of one): a cold blue.
const vec3 BEACON_LIGHT = vec3(0.10, 0.42, 1.0) * 5.0;
// Light emitted by a light cell of crystal (up to CRYSTAL_GLOW_FULL voxels of
// it): a deep purple with NO green, so crystals can tell their own light
// from other light (they grow in the green part: plants.comp).
const vec3 CRYSTAL_LIGHT = vec3(0.55, 0.0, 1.0) * 0.8;
const float CRYSTAL_GLOW_FULL = 6.0;
// Light from a cell of spore fungus (flesh and puffballs; up to
// SPORE_GLOW_FULL voxels): a sickly yellow-green, dim, so a sealed cocoon
// only shows as a glow leaking through its shell.
const vec3 SPORE_LIGHT = vec3(0.42, 0.75, 0.10) * 0.3;
const float SPORE_GLOW_FULL = 40.0;
// Light sources count crystal and spore voxels in one number: a crystal
// voxel adds 1, spore flesh 256, a puffball 4 x 256 (they glow most);
// a cell has 64 voxels.
uint glowCount(uint m) { return isCrystal(m) ? 1u : m == MAT_SPORE ? 256u : m == MAT_SPORE_CAP ? 1024u : 0u; }

// What a light cell (4x4x4 voxels) gives light propagation, from how many of
// its voxels are hot, beacon, crystal and air: emission (rgb) and openness (a). Hot
// voxels emit only with some air in the cell (an exposed surface). Used by
// light_init, edit and liquid_sim alike.
vec4 cellLightSource(float hot, float beacon, float glowers, float air) {
    float lava = hot * step(0.5, air) / 64.0;
    float crystal = mod(glowers, 256.0);
    float spore = floor(glowers / 256.0);
    float glow = sqrt(min(crystal / CRYSTAL_GLOW_FULL, 1.0)) * step(0.5, air);
    float sporeGlow = sqrt(min(spore / SPORE_GLOW_FULL, 1.0)) * step(0.5, air);
    return vec4(LAVA_LIGHT * lava + BEACON_LIGHT * min(beacon, 1.0) + CRYSTAL_LIGHT * glow + SPORE_LIGHT * sporeGlow,
                air / 64.0);
}

// How warm light reads on the thermal views (sonar, map): lava's red light
// counts, a beacon's blue hardly does. Same scale as before for lava light.
float lightHeat(vec3 l) { return dot(l, vec3(0.45, 0.15, 0.0)); }

// Per-brick water activity, written by water_sim and read by water_list:
// CHANGED_BIT if water moved, plus one bit per face that has water on it.
const uint FACE_POS_X = 1u;
const uint FACE_NEG_X = 2u;
const uint FACE_POS_Y = 4u;
const uint FACE_NEG_Y = 8u;
const uint FACE_POS_Z = 16u;
const uint FACE_NEG_Z = 32u;
const uint CHANGED_BIT = 64u;
const uint MATERIAL_BIT = 128u;  // liquids: a material changed this tick (light sources need a refresh)

// --- Streaming window ----------------------------------------------------------
// The volume is a window onto an endless world (endless in x and z; y is the
// full height). Shaders work in window coordinates: 0..pc.dims on each axis,
// the camera near the middle. The images are a ring: window cell p is stored
// at (p + ring) mod dims, so when the window moves only the cells that come
// into view are written, and nothing is copied. Every load and store of a
// world grid goes through pV / pL / pB / pC (voxels, light and gas cells,
// bricks, coarse cells); brick and tile indices are of the stored cell.
// win.origin is the world voxel at window (0, 0, 0): looks that must not
// change as the window moves (colours, erosion, noise) use world positions.
layout(binding = 22, std140) uniform WorldWindow {
    ivec4 ring;    // xyz: ring offset in voxels (multiples of 32; y 0 unless the world is taller); w: world (0 caves, 1 sinkhole)
    ivec4 origin;  // xyz: world voxel of window cell (0, 0, 0); w: world height in voxels
} win;

ivec3 wrapGrid(ivec3 p, int shift) {
    ivec3 d = pc.dims.xyz >> shift;
    ivec3 r = p + (win.ring.xyz >> shift);
    return r - d * ivec3(greaterThanEqual(r, d));
}
ivec3 unwrapGrid(ivec3 s, int shift) {
    ivec3 d = pc.dims.xyz >> shift;
    ivec3 r = s - (win.ring.xyz >> shift);
    return r + d * ivec3(lessThan(r, ivec3(0)));
}
ivec3 pV(ivec3 p) { return wrapGrid(p, 0); }  // voxel
ivec3 pL(ivec3 c) { return wrapGrid(c, 2); }  // light or gas cell (4 voxels)
ivec3 pB(ivec3 b) { return wrapGrid(b, 3); }  // brick (8 voxels)
ivec3 pC(ivec3 c) { return wrapGrid(c, 5); }  // coarse cell, gas tile (32 voxels)
// Texture coordinates for the light and gas volumes (sampled with repeat).
vec3 lightUvw(vec3 voxelPos) { return (voxelPos + vec3(win.ring.xyz)) / vec3(pc.dims.xyz); }
ivec3 worldVoxel(ivec3 p) { return p + win.origin.xyz; }
vec3 worldPos(vec3 p) { return p + vec3(win.origin.xyz); }

// --- The first map: the jungle sinkhole ----------------------------------------
// (generated by map_sinkhole.glsl). Map coordinates are metres with x east,
// y north and z up, z = 0 the jungle floor around the hole, the hole's axis
// at map (0, 0). Shared here because the hole lets daylight in: air cells
// open to the sky emit it into the light volume (cellLightSourceAt), so the
// garden at the bottom of the hole is lit and plants grow there.
bool sinkholeWorld() { return win.ring.w == 1; }
const float SK_SURF_Y = 268.8;              // world height of map z = 0
const vec2 SK_CENTRE = vec2(64.0, 64.0);    // world x, z of the hole's axis
const float SK_FLOOR = -64.0;               // the garden floor
// Small: light propagation keeps 99.6% a step, so a whole hole of glowing
// air adds up to hundreds of times this.
const vec3 SKY_LIGHT = vec3(0.80, 0.90, 0.92) * 0.06;

vec3 skMap(vec3 w) { return vec3(w.x - SK_CENTRE.x, w.z - SK_CENTRE.y, w.y - SK_SURF_Y); }

float skSmooth(float a, float b, float x) { return smoothstep(a, b, x); }

// Radius of the hole at height z: 30 m at the lip, narrowing a little under
// it, then bellying out to 43 m over the garden (an overhanging bell).
float skHoleR(float z) {
    float t = clamp(-z / -SK_FLOOR, 0.0, 1.2);
    return 30.5 - 1.5 * smoothstep(0.0, 0.3, t) + 13.0 * pow(smoothstep(0.35, 1.0, t), 1.4);
}

// Daylight given off by an open cell at world position w (metres): the sky
// above the jungle, and the air inside the hole, dimmer with depth (light
// scattered down the shaft).
vec3 skyLight(vec3 w) {
    vec3 m = skMap(w);
    if (m.z > 1.0) return SKY_LIGHT * 0.7;
    float rr = length(vec2(m.x, m.y / 1.08));
    if (m.z > SK_FLOOR + 1.5 && rr < skHoleR(m.z) - 1.0) return SKY_LIGHT * (0.45 + 0.6 * exp(m.z / 30.0));
    return vec3(0.0);
}

// How much daylight the camera stands in, 0..1, for the march's haze and to
// turn off the dust and motes (which would read as snow in daylight). Unlike
// skyLight it does not cut off 1.5 m above the garden floor or at the hole's
// edge: it fades over a few metres, so walking or flying low over the garden
// (or into a dip) doesn't flip the whole view into dusty night haze.
float daylightAt(vec3 w) {
    if (!sinkholeWorld()) return 0.0;
    vec3 m = skMap(w);
    if (m.z > 1.0) return 1.0;
    float z = max(m.z, SK_FLOOR + 1.5);
    float rr = length(vec2(m.x, m.y / 1.08));
    float radial = 1.0 - smoothstep(skHoleR(z) - 1.0, skHoleR(z) + 4.0, rr);
    float vertical = smoothstep(SK_FLOOR - 4.0, SK_FLOOR + 0.5, m.z);
    float bright = clamp((0.45 + 0.6 * exp(z / 30.0)) / 0.7, 0.0, 1.0);
    return radial * vertical * bright;
}

// cellLightSource for window light cell c, with the daylight of the sinkhole.
vec4 cellLightSourceAt(ivec3 c, float hot, float beacon, float crystal, float air) {
    vec4 s = cellLightSource(hot, beacon, crystal, air);
    if (sinkholeWorld() && air > 0.0) s.rgb += skyLight(worldPos(vec3(c * 4 + 2)) * pc.params.y) * (air / 64.0);
    return s;
}

// Per-chunk flags (binding 24): what a chunk holds that the generator would
// not give back, so it is kept when the window moves away.
const uint DIRTY_TERRAIN = 1u;  // materials or liquids changed
const uint DIRTY_MAP = 2u;      // the sonar has mapped some of it

// --- Sonar map -----------------------------------------------------------------
// One byte per light cell (4^3 voxels), binding 25: what the sonar found there.
// Bits 0-2 the class, bits 3-7 heat (0..31).
const uint MAP_UNKNOWN = 0u;
const uint MAP_AIR = 1u;      // open
const uint MAP_SOLID = 2u;    // all rock
const uint MAP_SURFACE = 3u;  // rock and open space: a cave wall
const uint MAP_WATER = 4u;
const uint MAP_LAVA = 5u;     // lava, magma or a lava vent
const uint MAP_BEACON = 6u;   // a light beacon

ivec3 brickDims() { return pc.dims.xyz / 8; }
ivec3 coarseDims() { return pc.dims.xyz / 32; }
ivec3 lightDims() { return pc.dims.xyz / 4; }
// Gas lives on the light grid (one cell per 4x4x4 voxels); a gas tile is
// 8x8x8 gas cells, which is exactly one 32^3 coarse occupancy cell.
ivec3 gasDims() { return pc.dims.xyz / 4; }
ivec3 gasTileDims() { return pc.dims.xyz / 32; }
uint gasTileIndex(ivec3 t) {
    ivec3 d = gasTileDims();
    t = pC(t);
    return uint(t.x + d.x * (t.y + d.y * t.z));
}
ivec3 gasTileCoord(uint index) {
    ivec3 d = gasTileDims();
    int i = int(index);
    return unwrapGrid(ivec3(i % d.x, (i / d.x) % d.y, i / (d.x * d.y)), 5);
}

// Gas sources reach the gas simulation through an r32ui image on the gas
// grid, added to with atomics: 12 bits of steam, 10 each of toxic and
// explosive gas. Each voxel adds at most EMIT_MAX per pass, so a cell's 64
// voxels over two passes can't overflow a field.
const uint EMIT_STEAM_SHIFT = 0u;
const uint EMIT_TOXIC_SHIFT = 12u;
const uint EMIT_FIRE_SHIFT = 22u;
const uint EMIT_STEAM_MAX = 24u;
const uint EMIT_GAS_MAX = 7u;
const uint EMIT_STEAM_MASK = 4095u;
const uint EMIT_GAS_MASK = 1023u;

bool inVolume(ivec3 p) { return all(greaterThanEqual(p, ivec3(0))) && all(lessThan(p, pc.dims.xyz)); }

uint brickIndex(ivec3 b) {
    ivec3 bd = brickDims();
    b = pB(b);
    return uint(b.x + bd.x * (b.y + bd.y * b.z));
}

ivec3 brickCoord(uint index) {
    ivec3 bd = brickDims();
    int i = int(index);
    return unwrapGrid(ivec3(i % bd.x, (i / bd.x) % bd.y, i / (bd.x * bd.y)), 3);
}

// Coarse cell (32^3 voxels) index, for per-cell buffers such as the chunk
// dirty flags.
uint coarseIndex(ivec3 c) {
    ivec3 d = pc.dims.xyz / 32;
    c = pC(c);
    return uint(c.x + d.x * (c.y + d.y * c.z));
}

uint hash3(uvec3 v) {
    uint h = v.x * 0x8da6b343u ^ v.y * 0xd8163841u ^ v.z * 0xcb1ab31fu;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

float hash01(ivec3 p) { return float(hash3(uvec3(p)) & 0xffffffu) / 16777216.0; }

// --- Edits: digging, drilling and blasts (edit.comp) --------------------------
// One buffer (binding 19) holds every edit request and what the player's tools
// need back from the GPU:
//   blasts      explosions appended by burning gas during a tick, carried out
//               at the start of the next (indirect dispatch, header first);
//   cpuEdits    the player's digs, drill bites and charge blasts this frame;
//   pick        what the centre of the screen looks at (written by march);
//   charges     placed charges, drawn by march.
// Keep the layout in step with Engine::EditBuffer in src/engine.cpp.
const uint EDIT_DIG = 0u;        // pickaxe or drill: removes rock and basalt
const uint EDIT_BLAST = 1u;      // charge: removes rock and basalt, frees magma as lava,
                                 // boils water, sets the air alight
const uint EDIT_GAS_BLAST = 2u;  // burning explosive gas: a weaker, ragged blast
const uint EDIT_BORE = 3u;       // vehicle drill: removes rock and basalt, breaches magma as lava
const uint EDIT_BEACON = 4u;     // places a light beacon: a post of up to 3 voxels from the centre
                                 // voxel along direction info.w (0..5: +x -x +y -y +z -z)
const uint EDIT_SCRUB = 5u;      // scrapes plants off: moss back to bare rock, fungi and vines away,
                                 // nothing else (the scraper tool; a grazer's bite). info.w 1: raise spores
                                 // (dust in the gas grid that shows in the lamp beam)
// Every other kind but EDIT_SCRUB also removes beacons, plants, crystals, sand and mud it reaches.
// A big blast is sent as 8 EDIT_BLAST edits, one per octant of its box
// (info.w = 1 + octant; 0 = the whole box), so 8 workgroups share the work.
// The cave creatures' moss ring at the start of the nearby buffer (binding
// 26): word 0 counts the floor moss samples written, word 1 the moss voxels
// the growth ticks looked at; then ECO_RING_SIZE entries of 4 words (world
// voxel xyz, check word). Keep in step with kEcoRingSize in src/engine.cpp.
const uint ECO_RING_SIZE = 256u;
const uint MAX_GAS_BLASTS = 256u;
const uint MAX_CPU_EDITS = 64u;
const uint MAX_CHARGES = 16u;
// Spot lights (helmet lamp, vehicle headlights), each with a shadow map of
// SPOT_SHADOW_RES^2 distances, stacked in one image (binding 27).
const uint MAX_SPOTS = 3u;
const int SPOT_SHADOW_RES = 256;
// Beacons near the camera, found each frame by beacon_list.comp from the
// light cells that glow blue, for the march's traced shadows: at most
// MAX_BEACONS, within BEACON_LIST_M metres (a box of light cells).
const uint MAX_BEACONS = 64u;
const float BEACON_LIST_M = 24.0;

struct Edit {
    vec4 posRadius;  // centre in voxels, radius in voxels
    uvec4 info;      // x kind, y seed, z chance per voxel (1..255, 255 always), w beacon direction or blast part
};

