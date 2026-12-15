// Bounce light: a hierarchical irradiance cache over the light grid
// (bounce_trace.comp writes it, bounce_reduce.comp builds the coarser
// levels, march.comp reads it). See docs/bounce-light.md.
//
// Four levels, each a ring like the light volume (pL-style addressing at
// shift 2 + level): level 0 has one node per light cell (80 cm), level 1 per
// 2x2x2 of them (1.6 m), level 2 3.2 m, level 3 6.4 m. Every node holds
// premultiplied (mean * a, a), where a = samples / (BOUNCE_CAP0 * 8^level):
// a parent is then simply the average of its eight children, which pools
// all of their samples, the way an octree node pools its subtree's.
//
// The mean is the average light arriving at the node over its hemisphere
// (cosine weighted), in the same units as the light volume: a surface's
// colour is albedo * (light volume glow + bounce).

// Samples a leaf (level 0 node) keeps: older ones fade out, so the cache
// follows lava that moves and beacons that are placed (about BOUNCE_CAP0
// rays' worth of memory).
const float BOUNCE_CAP0 = 64.0;
// Samples a looked-up node should stand for: below this a node's light is
// blended with its parent's, which is coarser but has more samples.
const float BOUNCE_TARGET = 40.0;

float bounceCap(int level) { return BOUNCE_CAP0 * float(1 << (3 * level)); }

ivec3 bounceDims(int level) { return pc.dims.xyz >> (2 + level); }
ivec3 pBounce(ivec3 c, int level) { return wrapGrid(c, 2 + level); }

// Light (rgb) and sample count of a stored node value.
vec3 bounceMean(vec4 s) { return s.a > 1e-6 ? s.rgb / s.a : vec3(0.0); }

// The hierarchical gather: start from the coarsest level and refine while
// the finer level has enough samples to be trusted. A node with few samples
// (newly in view, newly lit) shows its parent's smoother light instead of
// noise; as it collects samples, detail comes in.
vec3 bounceBlend(vec4 s0, vec4 s1, vec4 s2, vec4 s3) {
    vec3 m = bounceMean(s3);
    float w2 = clamp(s2.a * bounceCap(2) / BOUNCE_TARGET, 0.0, 1.0);
    m = mix(m, bounceMean(s2), s2.a > 1e-6 ? w2 : 0.0);
    float w1 = clamp(s1.a * bounceCap(1) / BOUNCE_TARGET, 0.0, 1.0);
    m = mix(m, bounceMean(s1), s1.a > 1e-6 ? w1 : 0.0);
    float w0 = clamp(s0.a * bounceCap(0) / BOUNCE_TARGET, 0.0, 1.0);
    m = mix(m, bounceMean(s0), s0.a > 1e-6 ? w0 : 0.0);
    return m;
}

// Average radiance of lava and magma as the view draws it (lavaEmission in
// march.comp, crust and hot spots mixed), what a bounce ray sees when it
// hits it.
const vec3 BOUNCE_LAVA = vec3(1.9, 0.62, 0.11) * 0.6;

// Rough albedo of a material, for light bouncing off it (march.comp's
// materialColour without the per-voxel variation).
vec3 bounceAlbedo(uint m) {
    if (m == MAT_ROCK) return vec3(0.35, 0.31, 0.27);
    if (m == MAT_BASALT) return vec3(0.135, 0.13, 0.135);
    if (m == MAT_SPRING || m == MAT_SEEP) return vec3(0.22, 0.30, 0.33);
    if (m == MAT_TOXIC_VENT) return vec3(0.20, 0.30, 0.08);
    if (m == MAT_FIRE_VENT) return vec3(0.40, 0.34, 0.10);
    if (m == MAT_MOSS) return sinkholeWorld() ? vec3(0.11, 0.22, 0.055) : vec3(0.075, 0.27, 0.17);
    if (m == MAT_GRANITE) return vec3(0.17, 0.18, 0.20);
    if (m == MAT_BEACON) return vec3(0.3, 0.4, 0.5);
    return vec3(0.25);
}
