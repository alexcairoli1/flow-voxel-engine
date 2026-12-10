// Gas zones: regions of the rock where gas gathers. Shared by cave_gen.comp
// (which puts denser gas vents inside them) and gas_seed.comp (which fills
// their pockets with gas when the world is made), so vents and pockets agree.
// Needs common.glsl and noise.glsl first.
//
//   toxic zones      low and middle levels, above the lava: heavy gas lies on
//                    the floors of hollows and tunnels.
//   firedamp zones   upper levels, above the magma veins and lava vents:
//                    explosive gas collects in ceiling domes.
//
// Both are blobs of low-frequency noise, so a zone spans several chambers and
// the tunnels between them: an area to cross, seal off, vent or blow up
// rather than a single puff. The spawn chamber is kept clear.

const float GAS_ZONE_THRESHOLD = 0.35;   // higher: fewer, smaller zones
const vec3 GAS_ZONE_SCALE_M = vec3(34.0, 18.0, 34.0);
const float GAS_ZONE_SPAWN_CLEAR_M = 20.0;
// Height bands, as shares of the world's height. Lava pools sit below 0.2,
// magma veins below 0.45, lava vents between 0.25 and 0.5.
const float TOXIC_ZONE_FROM = 0.24;
const float TOXIC_ZONE_TO = 0.58;
const float FIRE_ZONE_FROM = 0.53;

bool gasZoneSpawnClear(vec3 w, vec3 ext) {
    return length((w - ext * 0.5) * vec3(1.0, 1.5, 1.0)) > GAS_ZONE_SPAWN_CLEAR_M;
}

bool inToxicZone(vec3 w, vec3 ext) {
    if (w.y < ext.y * TOXIC_ZONE_FROM || w.y > ext.y * TOXIC_ZONE_TO) return false;
    return snoise(w / GAS_ZONE_SCALE_M + vec3(41.7, 3.3, 12.9)) > GAS_ZONE_THRESHOLD && gasZoneSpawnClear(w, ext);
}

bool inFireZone(vec3 w, vec3 ext) {
    if (w.y < ext.y * FIRE_ZONE_FROM) return false;
    return snoise(w / GAS_ZONE_SCALE_M + vec3(-17.2, 9.6, 27.4)) > GAS_ZONE_THRESHOLD && gasZoneSpawnClear(w, ext);
}

// Zone vents: one candidate 3x3-voxel outlet column per ZONE_VENT_CELL square
// of voxels, jittered inside it (the sparse world-wide vents sit on a fixed
// 128-voxel grid). salt picks a different column set for each gas.
const int ZONE_VENT_CELL = 48;
bool zoneVentColumn(ivec3 p, uint salt) {
    ivec2 cell = ivec2(floor(vec2(p.xz) / float(ZONE_VENT_CELL)));  // p is a world voxel: may be negative
    uint h = hash3(uvec3(uvec2(cell + 1048576), salt));
    ivec2 centre = cell * ZONE_VENT_CELL + 6 + ivec2(int(h & 0xffu), int((h >> 8) & 0xffu)) % (ZONE_VENT_CELL - 12);
    return abs(p.x - centre.x) <= 1 && abs(p.z - centre.y) <= 1;
}
