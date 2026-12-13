// The sun over the sinkhole (march.comp, sun_shadow.comp). Needs common.glsl
// and, for the shadow map, binding 30.
//
// High in the north-east sky (+x east, +z north), so its light reaches down
// the hole's south-west wall and part of the garden.
const vec3 SUN_DIR = vec3(0.2500, 0.9398, 0.2330);  // unit, toward the sun (70 degrees up)
const vec3 SUN_LIGHT = vec3(1.0, 0.93, 0.80) * 1.6;
// Share of the light volume's skylight kept where the sun is traced: the
// sunlit side gets brighter, the shade darker, so shadows read.
const float SKY_KEEP = 0.6;
// World height (metres) above which nothing casts a shadow: the tallest
// trees on the rim reach map z = 24 m (map_sinkhole.glsl).
const float SUN_CLEAR_Y = SK_SURF_Y + 26.0;

// Whether sunlight going down from the sky reaches a point w (world metres)
// that is on the window's edge: the hole's shape and the jungle above it, as
// skyLight knows them, followed up toward the sun.
bool sunOpenAbove(vec3 w) {
    for (int i = 0; i < 24; ++i) {
        if (skMap(w).z > 1.0) return true;
        if (skyLight(w).g <= 0.0) return false;
        w += SUN_DIR * 4.0;
    }
    return true;
}

// Sun shadow map for the shafts of sun in the haze: an orthographic map
// looking down the sun's direction over the hole, SUN_MAP_RES^2 texels
// SUN_MAP_HALF_M * 2 metres across, rebuilt each frame by sun_shadow.comp.
// Each texel holds where along the sun's direction (metres, s) light coming
// down first meets rock: a point with a larger s is lit.
const int SUN_MAP_RES = 768;
const float SUN_MAP_HALF_M = 62.0;
const vec3 SUN_RIGHT = vec3(0.6818, 0.0, -0.7315);  // unit, across the map
const vec3 SUN_UP = vec3(-0.6875, 0.3418, -0.6407);  // unit, cross(SUN_DIR, SUN_RIGHT)
// The map's middle: the hole's axis halfway down (world metres).
vec3 sunMapCentre() { return vec3(SK_CENTRE.x, SK_SURF_Y + SK_FLOOR * 0.5, SK_CENTRE.y); }
