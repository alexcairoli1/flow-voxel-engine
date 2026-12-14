// Sound: what the flows tell the audio system (src/audio.*, src/soundscape.*).
//
// The audio grid (binding 20) has one entry per 32^3-voxel coarse cell (the
// gas tile grid), cleared at the start of each flow tick. The liquid and gas
// passes add how much of each sound-making thing happened in the cell this
// tick, plus a weighted position, so the listener hears flows where they are.
// audio_probe.comp reads the cells around the listener into the probe buffer
// (binding 21), with how much rock lies between, and casts rays for reverb.

const uint AUD_WATER_FLOW = 0u;  // water cells that moved sideways
const uint AUD_WATER_FALL = 1u;  // water cells falling or being poured into
const uint AUD_LAVA = 2u;        // lava cells that moved, poured or crusted
const uint AUD_BOIL = 3u;        // water boiled to steam (amount)
const uint AUD_VENT = 4u;        // gas vent voxels emitting
const uint AUD_FIRE = 5u;        // explosive gas burnt (amount)
const uint AUD_SUM_X = 6u;       // weighted position in the cell (voxels), x y z
const uint AUD_WEIGHT = 9u;
const uint AUD_STRIDE = 12u;     // uints per cell

const uint AUDIO_RAYS = 128u;
const uint AUDIO_BOUNCES = 4u;   // surfaces each reverb ray visits
const uint AUDIO_QUERIES = 16u;
const uint AUDIO_MAX_EMITTERS = 512u;
const int AUDIO_WINDOW = 13;     // coarse cells across around the listener (83 m at 20 cm voxels)

layout(binding = 20, std430) buffer AudioGrid { uint audioGrid[]; };

uint audioCell(ivec3 c) { return coarseIndex(c) * AUD_STRIDE; }

// Adds one workgroup's activity: values per channel 0..5 and where in the
// cell it happened (voxel position).
void audioAdd(ivec3 voxel, uint flow, uint fall, uint lava, uint boil, uint vent, uint fire) {
    uint total = flow + fall + lava + boil + vent + fire;
    if (total == 0u) return;
    uint base = audioCell(voxel >> 5);
    if (flow != 0u) atomicAdd(audioGrid[base + AUD_WATER_FLOW], flow);
    if (fall != 0u) atomicAdd(audioGrid[base + AUD_WATER_FALL], fall);
    if (lava != 0u) atomicAdd(audioGrid[base + AUD_LAVA], lava);
    if (boil != 0u) atomicAdd(audioGrid[base + AUD_BOIL], boil);
    if (vent != 0u) atomicAdd(audioGrid[base + AUD_VENT], vent);
    if (fire != 0u) atomicAdd(audioGrid[base + AUD_FIRE], fire);
    uint w = 1u + min(total, 1024u) / 32u;
    uvec3 local = uvec3(voxel & 31);
    atomicAdd(audioGrid[base + AUD_SUM_X], local.x * w);
    atomicAdd(audioGrid[base + AUD_SUM_X + 1u], local.y * w);
    atomicAdd(audioGrid[base + AUD_SUM_X + 2u], local.z * w);
    atomicAdd(audioGrid[base + AUD_WEIGHT], w);
}
