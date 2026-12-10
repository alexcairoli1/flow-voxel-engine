// Spot lights: the miner's helmet lamp and the vehicle's headlights. The host
// fills spotInfo and spots in the edit buffer (edits.glsl) every frame;
// spot_shadow.comp traces a square shadow map for each, and march.comp lights
// surfaces, gas and the dust in the air with them. Include after edits.glsl.

struct Spot {
    vec3 pos;        // voxels
    float range;     // voxels
    vec3 dir;
    float cosOuter;
    vec3 colour;
    float cosInner;
    vec3 right, up;  // shadow map axes
    float tanOuter;
};

Spot getSpot(uint i) {
    Spot s;
    vec4 a = spots[i * 3u], b = spots[i * 3u + 1u], c = spots[i * 3u + 2u];
    s.pos = a.xyz;
    s.range = a.w;
    s.dir = normalize(b.xyz);
    s.cosOuter = b.w;
    s.colour = c.rgb;
    s.cosInner = c.w;
    vec3 ref = abs(s.dir.y) > 0.95 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
    s.right = normalize(cross(ref, s.dir));
    s.up = cross(s.dir, s.right);
    s.tanOuter = sqrt(max(1.0 - s.cosOuter * s.cosOuter, 1e-6)) / max(s.cosOuter, 1e-3);
    return s;
}

// Shadow map coordinates of direction d (unit, from the spot), in [-1, 1]
// inside the cone's square.
vec2 spotUv(Spot s, vec3 d) {
    float z = max(dot(d, s.dir), 1e-3);
    return vec2(dot(d, s.right), dot(d, s.up)) / (z * s.tanOuter);
}

// A spot's direction for shadow map uv (the inverse of spotUv).
vec3 spotRay(Spot s, vec2 uv) { return normalize(s.dir + (uv.x * s.right + uv.y * s.up) * s.tanOuter); }

// How a spot's beam falls off across the cone: a bright core and a soft rim.
float spotCone(Spot s, float cosA) {
    float edge = smoothstep(s.cosOuter, s.cosInner, cosA);
    float core = smoothstep(s.cosInner, mix(s.cosInner, 1.0, 0.5), cosA);
    return edge * (0.5 + 0.5 * core);
}

// Distance falloff, metres: bright near the lamp, fading to nothing at its range.
float spotFalloff(Spot s, float distV, float voxelM) {
    float m = distV * voxelM;
    return 1.0 / (1.0 + 0.1 * m * m) * (1.0 - smoothstep(s.range * 0.6, s.range, distV));
}
