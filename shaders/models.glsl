// Voxel models: characters, creatures and props (src/voxel_model.h), drawn by
// march.comp after the terrain, and by the asset editor's model_view.comp.
// traceModels needs boxIntersect; applyModels (march only) also needs the
// lighting helpers (sampleLight, spotLights, ambientFloor, faceEdgeDistance,
// hash01). Define MODELS_BINDING first to put the buffer elsewhere, and
// MODELS_NO_APPLY to leave applyModels out.
//
// A model is a set of parts, each a small grid of palette indices that moves
// rigidly with one bone. For every part the CPU sends the transform from
// window voxels to the part's grid cells (one cell per model voxel, 6.7 cm by
// default). The ray goes into each part's grid space unnormalised, so a
// distance along it is still a distance along the world ray, and a short
// DDA walks the cells. Instances whose bounding box the ray misses, or that
// lie behind what was already hit, are skipped whole.

const uint MAX_MODEL_INSTANCES = 32u;
const uint MAX_MODEL_PARTS = 512u;
const uint MAX_MODELS = 16u;
const int MODEL_MAX_STEPS = 160;

struct ModelInstance {
    vec4 lo;     // bounding box in window voxels
    vec4 hi;
    uvec4 info;  // x: first part; y: part count; z: palette base (model * 256)
};

struct ModelPart {
    vec4 r0;     // rows of the window-voxel to grid-cell transform
    vec4 r1;
    vec4 r2;
    uvec4 info;  // x: size (x | y << 10 | z << 20); y: first voxel word; z: tint seed
};

#ifndef MODELS_BINDING
#define MODELS_BINDING 30
#endif

layout(binding = MODELS_BINDING, std430) readonly buffer Models {
    uvec4 modelCount;  // x: instances
    ModelInstance modelInstances[MAX_MODEL_INSTANCES];
    ModelPart modelParts[MAX_MODEL_PARTS];
    vec4 modelPalette[MAX_MODELS * 256u];  // linear rgb, w: glow (0..1)
    uint modelVoxels[];                    // palette indices, four to a word
};

uint modelVoxel(uint base, ivec3 c, ivec3 size) {
    uint idx = uint((c.z * size.y + c.y) * size.x + c.x);
    return (modelVoxels[base + (idx >> 2u)] >> ((idx & 3u) * 8u)) & 0xffu;
}

struct ModelHit {
    bool found;
    float t;         // distance along rd
    uint index;      // palette entry (with the model's palette base)
    uint part;       // into modelParts
    ivec3 cell;      // the cell hit, in the part's grid
    vec3 grid;       // the hit point in grid space
    vec3 localN;     // grid-space normal (0 when the ray starts inside)
};

// The nearest model voxel along the ray closer than maxT.
ModelHit traceModels(vec3 ro, vec3 rd, float maxT) {
    ModelHit h;
    h.found = false;
    h.t = maxT;
    h.index = 0u;
    h.part = 0u;
    h.cell = ivec3(0);
    h.grid = vec3(0.0);
    h.localN = vec3(0.0);
    uint count = min(modelCount.x, MAX_MODEL_INSTANCES);
    if (count == 0u) return h;
    vec3 invRd = 1.0 / rd;
    float best = maxT;
    for (uint m = 0u; m < count; ++m) {
        ModelInstance inst = modelInstances[m];
        vec2 box = boxIntersect(ro, invRd, inst.lo.xyz, inst.hi.xyz);
        if (box.y < max(box.x, 0.0) || box.x > best) continue;
        uint first = inst.info.x;
        uint end = min(first + inst.info.y, MAX_MODEL_PARTS);
        for (uint pi = first; pi < end; ++pi) {
            ModelPart part = modelParts[pi];
            ivec3 size = ivec3(int(part.info.x & 1023u), int((part.info.x >> 10u) & 1023u), int(part.info.x >> 20u));
            vec3 gro = vec3(dot(part.r0.xyz, ro) + part.r0.w, dot(part.r1.xyz, ro) + part.r1.w,
                            dot(part.r2.xyz, ro) + part.r2.w);
            vec3 grd = vec3(dot(part.r0.xyz, rd), dot(part.r1.xyz, rd), dot(part.r2.xyz, rd));
            grd = mix(grd, vec3(1e-7), lessThan(abs(grd), vec3(1e-7)));
            vec3 inv = 1.0 / grd;
            vec3 t0 = (vec3(0.0) - gro) * inv, t1 = (vec3(size) - gro) * inv;
            vec3 tNear = min(t0, t1), tFar = max(t0, t1);
            float tIn = max(max(tNear.x, tNear.y), tNear.z);
            float tOut = min(min(tFar.x, tFar.y), tFar.z);
            if (tOut < max(tIn, 0.0) || tIn > best) continue;
            // The face the ray came in through: the slab entered last.
            int axis = tNear.x >= tNear.y && tNear.x >= tNear.z ? 0 : (tNear.y >= tNear.z ? 1 : 2);
            if (tIn < 0.0) axis = -1;  // starts inside the grid
            float t = max(tIn, 0.0);
            ivec3 stepDir = ivec3(sign(grd));
            ivec3 c = clamp(ivec3(floor(gro + grd * (t + 1e-4))), ivec3(0), size - 1);
            vec3 tMax = (vec3(c) + max(vec3(stepDir), 0.0) - gro) * inv;
            vec3 tDelta = abs(inv);
            for (int i = 0; i < MODEL_MAX_STEPS; ++i) {
                if (t > best) break;
                if (modelVoxel(part.info.y, c, size) != 0u) {
                    best = t;
                    h.found = true;
                    h.t = t;
                    h.index = modelVoxel(part.info.y, c, size) + inst.info.z;
                    h.part = pi;
                    h.cell = c;
                    h.grid = gro + grd * t;
                    h.localN = vec3(0.0);
                    if (axis >= 0) h.localN[axis] = -float(stepDir[axis]);
                    break;
                }
                if (tMax.x < tMax.y && tMax.x < tMax.z) {
                    axis = 0;
                } else if (tMax.y < tMax.z) {
                    axis = 1;
                } else {
                    axis = 2;
                }
                t = tMax[axis];
                c[axis] += stepDir[axis];
                tMax[axis] += tDelta[axis];
                if (c[axis] < 0 || c[axis] >= size[axis]) break;
            }
        }
    }
    return h;
}

#ifndef MODELS_NO_APPLY
void applyModels(vec3 ro, vec3 rd, inout float distT, inout vec3 colour, inout vec3 surfaceNormal) {
    ModelHit h = traceModels(ro, rd, distT);
    if (!h.found) return;
    float best = h.t;
    uint hitIndex = h.index;
    uint hitPart = h.part;
    ivec3 hitCell = h.cell;
    vec3 hitGrid = h.grid;
    vec3 hitLocalN = h.localN;

    ModelPart part = modelParts[hitPart];
    // Grid normal to world: rows of the inverse transform, transposed.
    vec3 wn = hitLocalN == vec3(0.0)
                  ? -rd
                  : normalize(part.r0.xyz * hitLocalN.x + part.r1.xyz * hitLocalN.y + part.r2.xyz * hitLocalN.z);
    vec3 wp = ro + rd * best;
    vec4 pal = modelPalette[min(hitIndex, MAX_MODELS * 256u - 1u)];
    // The micro-voxel look on models too: a groove along the cell edges and
    // a small per-cell tint.
    float groove = hitLocalN == vec3(0.0) ? 1.0 : 0.72 + 0.28 * smoothstep(0.0, 0.12, faceEdgeDistance(hitGrid, hitLocalN));
    float tint = 0.9 + 0.2 * hash01(hitCell + ivec3(int(part.info.z), 7, 13));
    vec3 albedo = pal.rgb * tint;
    vec3 light = sampleLight(wp, wn) + spotLights(wp + wn * 0.3, wn) + ambientFloor() * 3.0;
    vec3 c = albedo * light * groove;
    // A little sheen so models read against the rock.
    c += vec3(0.04) * pow(max(dot(reflect(rd, wn), normalize(vec3(0.3, 1.0, 0.2))), 0.0), 12.0) * light;
    // Glowing palette entries: eyes, lamps, status lights.
    c += albedo * pal.w * 6.0;
    colour = c;
    distT = best;
    surfaceNormal = wn;
}
#endif
