// Shared by every compute shader. All passes use one descriptor set layout
// (bindings listed in src/engine.cpp) and one push-constant block.

layout(push_constant) uniform PushConstants {
    vec4 camPos;    // xyz: camera position in voxel units
    vec4 camFwd;    // xyz: forward; w: tan(fov / 2)
    vec4 camRight;  // xyz: right;   w: aspect ratio
    vec4 camUp;     // xyz: up;      w: exposure
    ivec4 dims;     // xyz: voxel grid size; w: spring budget (water), micro-voxel radius in voxels (march)
    vec4 params;    // x: time (s); y: voxel size (m); z: light decay; w: lamp on (0/1)
    uvec4 misc;     // x: pass (water), sonar range in voxels (march); y: parity; z: frame index; w: sim tick
    vec4 sonar;     // xyz: sonar pulse origin in voxel units; w: shell radius in voxels (<= 0: no pulse)
} pc;  // 128 bytes, the guaranteed push-constant minimum: keep it there.

const uint MAT_AIR = 0u;
const uint MAT_ROCK = 1u;
const uint MAT_BASALT = 2u;
const uint MAT_LAVA = 3u;
const uint MAT_SPRING = 4u;

const uint OCC_SOLID = 1u;
const uint OCC_WATER = 2u;
const uint OCC_SPRING = 4u;

const uint WATER_CAP = 255u;

// Per-brick water activity, written by water_sim and read by water_list:
// CHANGED_BIT if water moved, plus one bit per face that has water on it.
const uint FACE_POS_X = 1u;
const uint FACE_NEG_X = 2u;
const uint FACE_POS_Y = 4u;
const uint FACE_NEG_Y = 8u;
const uint FACE_POS_Z = 16u;
const uint FACE_NEG_Z = 32u;
const uint CHANGED_BIT = 64u;

ivec3 brickDims() { return pc.dims.xyz / 8; }
ivec3 coarseDims() { return pc.dims.xyz / 32; }
ivec3 lightDims() { return pc.dims.xyz / 4; }

bool inVolume(ivec3 p) { return all(greaterThanEqual(p, ivec3(0))) && all(lessThan(p, pc.dims.xyz)); }

uint brickIndex(ivec3 b) {
    ivec3 bd = brickDims();
    return uint(b.x + bd.x * (b.y + bd.y * b.z));
}

ivec3 brickCoord(uint index) {
    ivec3 bd = brickDims();
    int i = int(index);
    return ivec3(i % bd.x, (i / bd.x) % bd.y, i / (bd.x * bd.y));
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
