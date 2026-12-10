// Cave levels: shared by cave_gen.comp (which carves them) and gas_seed.comp
// (which fills the air bells of the flooded stream level with toxic gas).
// Needs noise.glsl first.

const float CAP_M = 2.0;              // solid rock under the top of the volume (the surface cap)
const float HALL_STOREY_M = 12.0;     // halls and cave levels: one storey every 12 m ...
const float HALL_ABOVE_LAVA_M = 3.0;  // ... the first 3 m above the lava level

// --- Cave levels ------------------------------------------------------------------
// Real caves are not an even sponge: their passages run in a few near-level
// tiers (old water tables), joined by shafts. Here every hall storey is also a
// cave level. On each level a network of passages runs where a 2D noise of the
// map is near zero: wide trunks from a low-frequency noise, narrower branches
// from a higher one. The branches are masked out over broad patches, so their
// loops break into dead ends and side passages that join a trunk. The map is
// domain-warped so passages meander. Where a trunk or branch of one level
// crosses one of the level above, some crossings get a pitch: a shaft between
// the two floors.
//
// Each stretch of passage has a cross-section, chosen by a slow noise along it:
//   - tube: a phreatic tube, round roof over a flat floor (about half of them)
//   - canyon: tall and narrow, its floor 2.5 to 7.5 m below the level
//   - keyhole: a tube with a narrow canyon slot cut into its floor
//   - crawl: under a metre high, on branches only: dig or go round
// The passage floor sits within a metre of the hall floors of the same storey,
// so passages leave the halls at floor level.
const float LEVEL_FLOOR_M = 0.3;     // passage floor over the storey base, middle of its roll
const float TRUNK_SCALE_M = 56.0;
const float TRUNK_HALF_M = 2.0;      // trunk half-width
const float BRANCH_SCALE_M = 26.0;
const float BRANCH_HALF_M = 1.3;
const float BRANCH_MASK = 0.05;      // branches where a broad noise is above this (about half the map)
const float PITCH_CELL_M = 24.0;
const float PITCH_KEEP = 0.35;       // share of crossings that get a pitch
const float CANYON_KIND = -0.3;      // kind noise below this: canyon
const float KEYHOLE_KIND = 0.2;      // above this: keyhole (trunks) ...
const float CRAWL_KIND = 0.5;        // ... and above this on branches: crawl

// The lowest level is the stream level. It is flooded up to STREAM_WATER_M
// over its storey's base (a water table): its passages hold shallow water,
// its canyons and keyhole slots are full, and where a passage sags (by up to
// SAG_M) its roof meets the water: a sump to swim, or an air bell, a pocket
// of air under the roof full of toxic gas (gas_seed.comp).
const float STREAM_WATER_M = 0.55;
const float SAG_M = 2.4;
const float AIR_BELL_M = 1.4;        // an air gap under the roof at most this tall is an air bell
// Under the water table a sheath of rock seals the stream level's passages
// (nothing else cuts it), so their water stays put: up to STREAM_SEAL_M over
// the water, out to STREAM_SHEATH passage half-widths.
const float STREAM_SEAL_M = 0.3;
const float STREAM_SHEATH = 1.6;

struct Level {
    float u;       // distance from the passage's centre line / its half-width (>= 1: rock)
    float floorY;  // passage floor, world metres
    float kind;    // cross-section selector
    float depth;   // canyon depth under the floor
    float trunk;   // 1 on a trunk, 0 on a branch
};

// Cave levels around one height: storey s (its passages) and s + 1 (its
// canyons reach down into this storey's band, and pitches join the two).
float storeyBase(int s, vec3 ext) { return ext.y * 0.2 + HALL_ABOVE_LAVA_M + float(s) * HALL_STOREY_M; }

bool storeyOk(int s, vec3 ext) { return s >= 0 && storeyBase(s, ext) + 4.0 <= ext.y - CAP_M - 3.0; }

int storeyBelow(float y, vec3 ext) { return int(floor((y - storeyBase(0, ext)) / HALL_STOREY_M)); }

// Distance from a channel's centre line (the zero line of a 2D noise at
// scale scaleM), over its half-width. The noise is divided by its gradient,
// so a channel keeps its width where the noise is flat. Far from the line
// (|n| large) the gradient is not worked out: 9 is returned.
float channel(vec2 mw, float scaleM, float z, float halfM) {
    float n = snoise(vec3(mw / scaleM, z));
    // The noise's gradient is under about 4 / scaleM per metre.
    if (abs(n) > 1.3 * halfM * 4.0 / scaleM) return 9.0;
    const float e = 0.25;
    float nx = snoise(vec3((mw + vec2(e, 0.0)) / scaleM, z));
    float nz = snoise(vec3((mw + vec2(0.0, e)) / scaleM, z));
    float g = max(length(vec2(nx - n, nz - n)) / e, 0.2 / scaleM);
    return abs(n) / (g * halfM);
}

Level levelAt(vec2 xz, int s, vec3 ext) {
    Level l;
    l.u = 9.0;
    l.floorY = -1000.0;
    l.kind = 0.0;
    l.depth = 0.0;
    l.trunk = 0.0;
    if (!storeyOk(s, ext)) return l;
    float fs = float(s);
    vec2 m = xz + fs * vec2(-61.0, 137.0);  // levels do not repeat each other
    vec2 warp = vec2(snoise(vec3(m / 48.0, fs * 5.0 + 11.0)), snoise(vec3(m / 48.0, fs * 5.0 + 19.0)));
    vec2 mw = m + 9.0 * warp;
    float n1 = channel(mw, TRUNK_SCALE_M, fs * 3.7 + 200.0, TRUNK_HALF_M);
    float n2 = 9.0;
    if (snoise(vec3(m / 80.0, fs * 2.9 + 600.0)) >= BRANCH_MASK) {
        n2 = channel(mw, BRANCH_SCALE_M, fs * 3.7 + 300.0, BRANCH_HALF_M);
    }
    l.trunk = n1 <= n2 ? 1.0 : 0.0;
    l.u = min(n1, n2);
    if (l.u >= 1.3) return l;
    l.floorY = storeyBase(s, ext) + LEVEL_FLOOR_M + 0.5 * snoise(vec3(m / 70.0, fs + 400.0));
    if (s == 0) l.floorY -= SAG_M * smoothstep(0.3, 0.7, snoise(vec3(m / 40.0, 800.0)));
    l.kind = snoise(vec3(m / 34.0, fs * 2.3 + 500.0));
    l.depth = 5.0 + 2.5 * snoise(vec3(m / 23.0, fs + 700.0));
    // Canyons of the lowest level stop short of the lava.
    l.depth = max(min(l.depth, l.floorY - ext.y * 0.2 - 1.5), 0.0);
    return l;
}


// Passage roof height of a level, for its tubes (trunk or branch).
float tubeHeight(Level l) { return l.trunk > 0.5 ? 3.0 : 2.4; }

float streamWaterY(vec3 ext) { return storeyBase(0, ext) + STREAM_WATER_M; }

// Air pocket under the roof of a sagging stream-level tube, over the water.
bool airBellAt(vec3 w, vec3 ext) {
    float water = streamWaterY(ext);
    if (w.y < water || w.y > water + AIR_BELL_M) return false;
    Level l = levelAt(w.xz, 0, ext);
    if (l.u >= 0.9 || l.kind < CANYON_KIND || (l.trunk < 0.5 && l.kind > CRAWL_KIND)) return false;
    float roof = l.floorY + tubeHeight(l);
    return roof > water + 0.2 && roof < water + AIR_BELL_M && w.y < roof;
}
