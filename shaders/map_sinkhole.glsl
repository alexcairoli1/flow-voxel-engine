// The first map: a jungle sinkhole, dug down through. Included by
// cave_gen.comp (after the cave functions it reuses) and used when the world
// is the sinkhole (--world sinkhole). The layout follows the plan doc and the
// Blender concept (concept_art/scripts/sinkhole.py), in map coordinates:
// metres, x east, y north, z up, z = 0 the jungle floor (common.glsl).
//
//   jungle rim     z > 0        trees, a stream from a spring under a boulder
//                               that pours over the north lip
//   the hole       0 .. -64     a bell: 30 m across at the lip, 43 m over the
//                               garden; daylight comes down it
//   the garden     -64          mossy floor, trees, the plunge pool, a stream
//                               to a swallet in the east wall
//   drowned        -72 .. -130  cave levels flooded up to the water table at
//                               -82; a cenote gallery under the garden with a
//                               crack of daylight; the swallet drains into it
//   seal           -129 .. -131 solid rock between the water and the dry caves
//   dry series     -130 .. -190 cave levels and wide halls, a big flat hall,
//                               toxic gas on floors, explosive gas under roofs
//   hot zone       -190 .. -238 levels, magma veins, lava vents, basalt
//   lava floor     -235 .. -262 a chamber 80 m across, lava up to -250 with
//                               basalt crust islands
//   old mine shaft garden -> dry series, sealed through the drowned band,
//                               ledges on alternate sides every 10 m
//   granite casing everywhere 50 m out from the axis below z = -5: the map's
//                               edge, which no tool breaks
//
// The cave levels, their passage shapes, pitches and halls are the cave
// generator's own (cave_levels.glsl, cave_gen.comp), worked out in a virtual
// height: storey s of the virtual world is map height -234 + 12 s, so storeys
// 0..8 are the hot zone and dry series and 9..13 the drowned band.

const float SK_WT = -82.0;          // water table of the drowned band
const float SK_SEAL_TOP = -129.0;   // the seal between drowned and dry
const float SK_SEAL_BOT = -131.5;
const float SK_HOT = -190.0;        // top of the hot zone
const float SK_LAVA_TOP = -250.0;
const float SK_LIMIT = 48.0;        // half-width of the playable column
const vec3 SK_EXT_V = vec3(128.0, 260.0, 128.0);
const float SK_V_OFF = 289.0;       // virtual height = map z + this
const vec3 SK_DROWN_C = vec3(-14.0, -16.0, -80.0);
const vec3 SK_DRY_C = vec3(-8.0, 12.0, -154.0);
const vec2 SK_POOL = vec2(0.0, 27.0);
const vec2 SK_SPRING = vec2(-3.0, 47.0);  // the rim stream's source
const vec2 SK_SHAFT = vec2(22.0, 20.0);   // the old mine shaft
const float SK_SHAFT_R = 2.0;
const float SK_SHAFT_BOT = -139.0;

// The garden stream, plunge pool to swallet; the rim stream, spring to lip.
const int SK_STREAM_N = 8;
const vec2 SK_STREAM[8] = vec2[8](vec2(0, 27), vec2(-6, 18), vec2(-4, 8), vec2(6, 2), vec2(12, -6), vec2(22, -8),
                                  vec2(31, -11), vec2(39, -12));
const int SK_RIM_N = 5;
const vec2 SK_RIM[5] = vec2[5](vec2(-3, 47), vec2(1, 41), vec2(-1, 36), vec2(0, 31), vec2(0, 24));  // ends inside the hole
// The swallet tunnel, from the end of the garden stream down into the cenote gallery.
const int SK_SWALLET_N = 5;
const vec3 SK_SWALLET[5] = vec3[5](vec3(36, -12, -63.5), vec3(44, -16, -70), vec3(40, -24, -77), vec3(20, -22, -80.5),
                                   vec3(-6, -16, -80.5));

float skSegDist(vec2 p, vec2 a, vec2 b) {
    vec2 v = b - a;
    float t = clamp(dot(p - a, v) / dot(v, v), 0.0, 1.0);
    return length(p - a - t * v);
}

// Distance to the garden stream, and to the rim stream with how far
// downstream (metres from the spring) the nearest point is.
float skStreamDist(vec2 p) {
    float d = 1e9;
    for (int i = 0; i + 1 < SK_STREAM_N; ++i) d = min(d, skSegDist(p, SK_STREAM[i], SK_STREAM[i + 1]));
    return d;
}
vec2 skRimStream(vec2 p) {
    float d = 1e9, along = 0.0, run = 0.0;
    for (int i = 0; i + 1 < SK_RIM_N; ++i) {
        vec2 a = SK_RIM[i], b = SK_RIM[i + 1], v = b - a;
        float t = clamp(dot(p - a, v) / dot(v, v), 0.0, 1.0);
        float di = length(p - a - t * v);
        if (di < d) {
            d = di;
            along = run + t * length(v);
        }
        run += length(v);
    }
    return vec2(d, along);
}

float skSwalletDist(vec3 m) {
    float d = 1e9;
    for (int i = 0; i + 1 < SK_SWALLET_N; ++i) {
        vec3 a = SK_SWALLET[i], v = SK_SWALLET[i + 1] - a;
        float t = clamp(dot(m - a, v) / dot(v, v), 0.0, 1.0);
        d = min(d, length(m - a - t * v));
    }
    return d;
}

// The jungle floor's height around the hole (before the rim stream's bed).
float skSurf(vec2 p) { return 1.2 * snoise(vec3(p / 30.0, 5.0)) + 0.4 * snoise(vec3(p / 6.0, 6.0)); }

// Bed of the rim stream: falls steadily from the spring to the lip.
float skRimBed(float along) { return -1.1 - 0.1 * along; }

// The garden floor's height at p (inside the hole).
float skGardenFloor(vec2 p) {
    float u = length(vec2(p.x, p.y / 1.08)) / skHoleR(SK_FLOOR);
    float g = SK_FLOOR + 0.8 * snoise(vec3(p / 12.0, 21.0));
    g += 9.0 * pow(smoothstep(0.72, 1.05, u), 2.0) + 1.5 * snoise(vec3(p / 5.0, 22.0)) * smoothstep(0.7, 1.0, u);
    float pd = length(p - SK_POOL);
    if (pd < 7.0) g = min(g, SK_FLOOR - 1.6 + 1.6 * pow(pd / 7.0, 2.0));
    float sd = skStreamDist(p);
    if (sd < 2.2) g = min(g, SK_FLOOR - 0.9 + 0.5 * pow(sd / 2.2, 2.0));
    return g;
}

// Radius of the hole's wall at m, noise included, compared with skHoleR.
float skWallR(vec3 m) {
    float n = 0.07 * snoise(vec3(m.x, m.y, m.z * 0.35) / 14.0 + 11.0) + 0.012 * snoise(vec3(m.x, m.y, m.z * 0.3) / 3.0 + 12.0);
    return length(vec2(m.x, m.y / 1.08)) * (1.0 + n);
}

bool skCasing(vec3 m, float surf) {
    vec2 a = abs(m.xy);
    float d = pow(pow(a.x, 4.0) + pow(a.y, 4.0), 0.25) + 4.0 * snoise(vec3(m.xy / 25.0, 81.0));
    return d > SK_LIMIT + 2.0 && m.z < surf - 5.0;
}

float skEllip(vec3 m, vec3 c, vec3 r) { vec3 d = (m - c) / r; return dot(d, d); }

bool skShaftSheath(vec3 m) {
    return m.z > SK_SEAL_BOT && m.z < -66.0 && length(m.xy - SK_SHAFT) < SK_SHAFT_R + 2.5;
}

// Is m open (air, water or lava)? w is the same point in world metres.
bool skAir(vec3 m, vec3 w) {
    vec2 rim = skRimStream(m.xy);
    float surf = skSurf(m.xy);
    if (rim.x < 1.6) {
        float bed = skRimBed(rim.y) + 0.7 * pow(rim.x / 1.6, 2.0);
        // The spring rises under a boulder: rock over the first two metres.
        if (rim.y < 2.0) {
            if (m.z > bed && m.z < bed + 0.8) return true;
            return m.z > surf + 1.2;
        }
        surf = min(surf, bed);
    }
    if (m.z > surf) return true;
    // The hole and the garden.
    if (m.z > SK_FLOOR - 3.0) {
        float r = skWallR(m);
        if (r < skHoleR(m.z) && m.z > skGardenFloor(m.xy)) return true;
    }
    if (skCasing(m, surf)) return false;
    // The old mine shaft: ledges on alternate sides every 10 m.
    float sd = length(m.xy - SK_SHAFT);
    if (m.z < SK_FLOOR + 2.0 && m.z > SK_SHAFT_BOT && sd < SK_SHAFT_R) {
        float k = floor((m.z + 70.0) / 10.0);
        float ledge = fract((m.z + 70.0) / 10.0);
        float side = mod(k, 2.0) < 1.0 ? 1.0 : -1.0;
        if (m.z < -72.0 && ledge < 0.06 && (m.x - SK_SHAFT.x) * side > 0.3) return false;
        return true;
    }
    if (skShaftSheath(m)) return false;
    if (m.z > SK_SEAL_BOT && m.z < SK_SEAL_TOP) return false;
    if (m.z < -262.0) return false;
    // The swallet tunnel.
    if (m.z > -84.0 && skSwalletDist(m) < 2.6 + 0.6 * snoise(m / 4.0 + 31.0)) return true;
    // The cenote gallery and its crack of daylight up to the garden floor.
    if (m.z > -90.0) {
        if (skEllip(m, SK_DROWN_C, vec3(20.0, 13.0, 7.0)) < 1.0 + 0.12 * snoise(m / 6.0 + 51.0)) return true;
        vec2 d = m.xy - SK_DROWN_C.xy - vec2(3.0, 0.0);
        if (abs(d.x * 0.8 + d.y * 0.6 + snoise(m / 5.0 + 52.0)) < 0.7 && abs(d.x * -0.6 + d.y * 0.8) < 3.5 &&
            m.z > SK_DROWN_C.z && m.z < SK_FLOOR + 2.0) {
            return true;
        }
    }
    // The big flat hall of the dry series.
    float dh = length(vec2((m.x - SK_DRY_C.x) / 26.0, (m.y - SK_DRY_C.y) / 18.0)) + 0.15 * snoise(vec3(m.xy / 9.0, 61.0));
    if (dh < 1.0 && abs(m.z - SK_DRY_C.z - 4.0) < 6.0) {
        float roof = SK_DRY_C.z + 8.5 + 0.5 * snoise(vec3(m.xy / 4.0, 62.0)) - 3.0 * smoothstep(0.75, 1.0, dh);
        float fl = SK_DRY_C.z + 0.4 * snoise(vec3(m.xy / 3.0, 63.0));
        // Fallen blocks on its floor.
        if (m.z < fl + 1.6 && dh < 0.95 && snoise(m / 2.2 + 64.0) > 0.45) return false;
        if (m.z > fl && m.z < roof) return true;
    }
    // The lava chamber.
    if (m.z < -233.0 && skEllip(m, vec3(0.0, 0.0, -244.0), vec3(40.0, 38.0, 9.0)) < 1.0 + 0.1 * snoise(m / 10.0 + 71.0)) {
        return m.z > SK_LAVA_TOP - 4.0;
    }
    // Cave levels (storeys 0..13) and the halls of the dry series.
    if (m.z < -72.0 && m.z > -238.0) {
        vec3 v = vec3(w.x, m.z + SK_V_OFF, w.z);
        if (m.z > -190.0 && m.z < SK_SEAL_BOT) {
            int hall = hallAt(v, SK_EXT_V);
            if (hall == 1) return true;
            if (hall == 2) return false;
        }
        Levels lv = levelsAt(v, SK_EXT_V);
        if (lv.s <= 13 && levelAir(lv, v)) return true;
        // A few climbing tunnels between the levels of the dry series and hot zone.
        if (m.z < SK_SEAL_BOT) {
            float t1 = snoise(w / 24.0 + vec3(11.3, 0.0, 0.0));
            float t2 = snoise(w / 24.0 + vec3(-7.1, 3.3, 5.5));
            if (abs(t1) < 0.05 && abs(t2) < 0.05) return true;
        }
    }
    return false;
}

bool skAirAt(ivec3 p) {
    vec3 w = vec3(p) * pc.params.y;
    return skAir(skMap(w), w);
}

// --- Plants and trees --------------------------------------------------------------
// Trees: a basalt trunk with a crown of moss, one per jittered cell where a
// hash keeps it. The garden's are smaller than the rim's. Returns the
// material at m, or MAT_AIR.
uint skTree(vec3 m, bool garden) {
    float cell = garden ? 6.5 : 8.0;
    ivec2 c0 = ivec2(floor(m.xy / cell));
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            ivec2 c = c0 + ivec2(i, j);
            uint h = hash3(uvec3(uvec2(c + 4096), garden ? 707u : 808u));
            if ((h & 0xffu) > (garden ? 70u : 120u)) continue;
            vec2 t = (vec2(c) + 0.25 + 0.5 * vec2(float((h >> 8) & 0xffu), float((h >> 16) & 0xffu)) / 255.0) * cell;
            float s = float(h >> 24) / 255.0;
            float crown = garden ? 2.2 + 1.2 * s : 3.0 + 1.5 * s;
            vec2 d = m.xy - t;
            if (length(d) > crown * 1.4) continue;
            float rr = length(vec2(t.x, t.y / 1.08));
            float ground;
            if (garden) {
                if (rr > skHoleR(SK_FLOOR) * 0.8 || length(t - SK_POOL) < 9.0 || skStreamDist(t) < 3.5 ||
                    length(t - SK_SHAFT) < 5.0 || length(t - vec2(-14.0, 4.0)) < 4.0) {
                    continue;
                }
                ground = skGardenFloor(t);
            } else {
                if (rr < skHoleR(0.0) + 3.0 || skRimStream(t).x < 3.5) continue;
                ground = skSurf(t);
            }
            float height = garden ? 4.5 + 4.5 * s : 7.0 + 5.0 * s;
            if (length(d) < 0.4 && m.z > ground - 1.0 && m.z < ground + height) return MAT_BASALT;
            vec3 cc = vec3(t, ground + height);
            float e = skEllip(m, cc, vec3(crown, crown, crown * 0.6));
            if (e < 1.0 + 0.35 * snoise(m / 0.9 + float(h & 63u)) && snoise(m / 0.7 + 3.0) > -0.55) return MAT_MOSS;
        }
    }
    return MAT_AIR;
}

// Where daylight reaches rock: the jungle floor, the garden and the hole's walls.
bool skSunlit(vec3 m, float surf) {
    if (m.z > surf - 1.5) return true;
    float r = length(vec2(m.x, m.y / 1.08));
    return m.z > SK_FLOOR - 4.0 && r < skHoleR(m.z) + 2.0;
}

void sinkholeGenerate(ivec3 q) {
    ivec3 p = worldVoxel(q);
    float vs = pc.params.y;
    vec3 w = vec3(p) * vs;
    vec3 m = skMap(w);
    float surf = skSurf(m.xy);
    uint mat = MAT_AIR;
    uint fluid = 0u;
    bool air = skAir(m, w);
    if (air) {
        // Trees stand in the open, on the rim and in the garden.
        if (m.z > 0.0 - 2.0 && m.z < 24.0) mat = skTree(m, false);
        else if (m.z > SK_FLOOR - 2.0 && m.z < SK_FLOOR + 14.0) mat = skTree(m, true);
        if (mat == MAT_AIR) {
            if (m.z < SK_LAVA_TOP) {
                // Lava, with basalt crust islands on top.
                float cr = snoise(vec3(m.xy / 9.0, 91.0));
                if (m.z > SK_LAVA_TOP - 0.7 && cr > 0.25) {
                    mat = MAT_BASALT;
                } else {
                    mat = MAT_LAVA;
                    fluid = WATER_CAP;
                }
            } else if (m.z < SK_WT && m.z > SK_SEAL_TOP) {
                fluid = WATER_CAP;  // the drowned band
            } else if (m.z < SK_FLOOR - 0.5 && m.z > SK_FLOOR - 3.0 &&
                       (length(m.xy - SK_POOL) < 7.0 || skStreamDist(m.xy) < 2.2)) {
                fluid = WATER_CAP;  // plunge pool and stream
            } else if (m.z < SK_FLOOR + 6.0 && skSunlit(m, surf) && hash01((p >> 3) + ivec3(5, 0, 11)) < 0.3 && hash01(p + ivec3(0, 1, 0)) < 0.1) {
                // Fungus caps on mossy ground.
                vec3 below = w - vec3(0.0, vs, 0.0);
                if (!skAir(skMap(below), below) && m.z > SK_FLOOR - 0.5) mat = MAT_FUNGUS;
            }
            // Vines hanging from the hole's overhang and the garden trees.
            if (mat == MAT_AIR && fluid == 0u && m.z > SK_FLOOR + 1.0 && m.z < -2.0 &&
                hash01(ivec3(p.x, 911, p.z)) < 0.012) {
                float r = skWallR(m);
                if (r > skHoleR(m.z) - 3.0) {
                    int len = int((3.0 + 13.0 * hash01(ivec3(p.x, 77, p.z))) / vs);
                    for (int k = 1; k <= len; ++k) {
                        vec3 u = w + vec3(0.0, float(k) * vs, 0.0);
                        if (!skAir(skMap(u), u)) {
                            mat = MAT_VINE;
                            break;
                        }
                    }
                }
            }
        }
    } else {
        mat = MAT_ROCK;
        if (skCasing(m, surf)) {
            mat = MAT_GRANITE;
        } else if (m.z < SK_HOT) {
            vec3 vw = vec3(m.x, m.y, m.z * 0.5);
            float vein = snoise(vw / 7.0 + vec3(9.5, 0.0, 0.0));
            float spread = snoise(vec3(m.x, m.y, m.z * 0.15) / 4.0 + vec3(0.0, 9.6, 0.0));
            if (abs(vein) < 0.014 + 0.02 * smoothstep(-200.0, -250.0, m.z) && spread > 0.1) mat = MAT_MAGMA;
            else if (m.z < -238.0 + 3.0 * snoise(w / 18.0)) mat = MAT_BASALT;
        }
        // Beds of sand (the dry series) and mud (the drowned series) under
        // the garden: they hold until something disturbs them (sand.comp).
        if (mat == MAT_ROCK && m.z < SK_FLOOR - 4.0 && m.z > SK_HOT + 4.0 && (m.z > SK_SEAL_TOP + 2.0 || m.z < SK_SEAL_BOT - 2.0)) {
            float bed = snoise(vec3(m.x / 14.0, m.y / 14.0, m.z / 2.2) + vec3(17.3, 4.1, 9.9));
            float patchN = snoise(m / 26.0 + vec3(2.0, 7.0, 1.0));
            // Held at the start: rock under it and beside it where caves are.
            if (bed > 0.50 && patchN > -0.05 && !skAirAt(p - ivec3(0, 1, 0)) && !skAirAt(p + ivec3(1, 0, 0)) &&
                !skAirAt(p - ivec3(1, 0, 0)) && !skAirAt(p + ivec3(0, 0, 1)) && !skAirAt(p - ivec3(0, 0, 1))) {
                mat = m.z > SK_SEAL_BOT ? MAT_MUD : MAT_SAND;
            }
        }
        if (mat == MAT_ROCK || mat == MAT_BASALT) {
            vec3 up = w + vec3(0.0, vs, 0.0), down = w - vec3(0.0, vs, 0.0);
            // The rim stream rises from a spring under a boulder, and the
            // waterfall bursts from a spring line in the north wall, where the
            // bell of the hole overhangs, and falls to the plunge pool.
            vec2 rim = skRimStream(m.xy);
            if (rim.x < 1.1 && rim.y < 1.8 && skAir(skMap(down), down)) mat = MAT_SPRING;
            if (abs(m.x) < 1.3 && m.y > 20.0 && m.z < -24.0 && m.z > -32.0 && skAir(skMap(down), down)) mat = MAT_SPRING;
            // Moss where daylight falls on the rock.
            if (mat == MAT_ROCK && skSunlit(m, surf) && snoise(m / 3.0 + 40.0) > (m.z > surf - 1.5 ? -0.5 : 0.15)) {
                bool open = skAir(skMap(up), up);
                for (int i = 0; i < 4 && !open; ++i) {
                    vec3 s = w + vs * vec3(i == 0 ? 1.0 : i == 1 ? -1.0 : 0.0, 0.0, i == 2 ? 1.0 : i == 3 ? -1.0 : 0.0);
                    open = skAir(skMap(s), s);
                }
                if (open) mat = MAT_MOSS;
            }
            // Gas vents: toxic in the floors of the dry series, explosive in
            // the roofs of the hot zone; lava vents in the hot zone's roofs.
            if (outletColumn(p, 96, 40, 8) && m.z < SK_SEAL_BOT && m.z > SK_HOT && skAir(skMap(up), up)) {
                mat = MAT_TOXIC_VENT;
            }
            if (outletColumn(p, 96, 8, 56) && m.z < -160.0 && m.z > -236.0 && skAir(skMap(down), down)) {
                mat = MAT_FIRE_VENT;
            }
            if (outletColumn(p, 160, 0, 80) && m.z < SK_HOT && m.z > -232.0 && skAir(skMap(down), down)) {
                mat = MAT_LAVA_VENT;
            }
        }
    }
    imageStore(materialImg, pV(q), uvec4(mat));
    imageStore(waterA, pV(q), uvec4(fluid));
    imageStore(waterB, pV(q), uvec4(fluid));
}
