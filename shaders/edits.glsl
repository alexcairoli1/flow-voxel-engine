// The edit buffer (binding 19); see the edit section of common.glsl.
layout(binding = 19, std430) buffer Edits {
    uint blastCount;  // gas blasts this tick; doubles as the indirect dispatch's x
    uint blastGroupsY;
    uint blastGroupsZ;
    uint blastPad;
    Edit blasts[MAX_GAS_BLASTS];
    Edit cpuEdits[MAX_CPU_EDITS];
    vec4 pickPos;     // xyz: hit point in voxels; w: material, or -1 for nothing
    vec4 pickNormal;  // xyz: surface normal; w: distance in voxels
    uvec4 chargeInfo; // x: charge count; y: 1 to draw the crosshair
    vec4 charges[MAX_CHARGES];  // xyz: centre in voxels; w: blink 0..1
    vec4 vehiclePose;  // xyz: underside middle in voxels; w: yaw
    vec4 vehicleInfo;  // x: drill pitch; y: drill spin; z: visible (1); w: lights (1)
    uvec4 spotInfo;    // x: spot light count
    // Per spot, three vec4: position (voxels), range (voxels); direction,
    // cos of the outer cone angle; colour, cos of the inner cone angle.
    vec4 spots[MAX_SPOTS * 3u];
    uvec4 beaconInfo;  // x: beacon count (beacon_list.comp adds to it; the CPU clears it each frame)
    vec4 beacons[MAX_BEACONS];  // xyz: the beacon voxels' middle in a light cell (window voxels)
    // How the player breathes (main.cpp, BreathView), drawn by march.comp:
    // x spores in the lungs, y health, z choked (fade out), w a cough now (0..1).
    vec4 playerBreath;
};
