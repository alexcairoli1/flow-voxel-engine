// Traced shadow rays (march.comp): is there rock between a point and a light?
// The same walk as the main ray march: an empty 32^3 coarse cell or 8^3
// brick is crossed in one step, and only bricks that hold rock are walked
// voxel by voxel. Water, gas and thin plants (fungi, vines) let light through.
// Needs coarseOcc, brickOcc and materialImg bound, and boxExit().

// How far (voxels) the ray from ro along unit rd gets before it meets rock,
// up to tEnd. Solid voxels closer than tSkip are ignored (the surface the ray
// starts from, which may be a micro-voxel pit inside a voxel that is solid at
// 20 cm). Returns tEnd or more when nothing is in the way; leaving the window
// counts as nothing in the way, and exitT says where that happened (1e30 if
// it did not; -1 if the walk ran out of maxSteps steps (a step is a coarse
// cell, a brick or a brick's voxels), which also returns tEnd).
float shadowRayDistance(vec3 ro, vec3 rd, float tSkip, float tEnd, int maxSteps, out float exitT) {
    vec3 s = mix(vec3(-1.0), vec3(1.0), greaterThanEqual(rd, vec3(0.0)));
    rd = s * max(abs(rd), vec3(1e-6));
    vec3 invDir = 1.0 / rd;
    vec3 t0 = -ro * invDir, t1 = (vec3(pc.dims.xyz) - ro) * invDir;
    vec3 tf = max(t0, t1);
    float tOut = min(min(tf.x, tf.y), tf.z);
    exitT = tOut < tEnd ? tOut : 1e30;
    float tStop = min(tOut, tEnd);
    float t = 1e-3;
    ivec3 stepDir = ivec3(sign(rd));
    for (int i = 0; i < maxSteps && t < tStop; ++i) {
        vec3 pos = ro + rd * t;
        ivec3 v = clamp(ivec3(floor(pos)), ivec3(0), pc.dims.xyz - 1);
        ivec3 c = v >> 5;
        if ((imageLoad(coarseOcc, pC(c)).r & OCC_SOLID) == 0u) {
            t = max(boxExit(ro, invDir, vec3(c * 32), vec3(c * 32 + 32)), t + 0.01) + 1e-3;
            continue;
        }
        ivec3 b = v >> 3;
        if ((imageLoad(brickOcc, pB(b)).r & OCC_SOLID) == 0u) {
            t = max(boxExit(ro, invDir, vec3(b * 8), vec3(b * 8 + 8)), t + 0.01) + 1e-3;
            continue;
        }
        ivec3 bMin = b * 8;
        ivec3 stored = pB(b) * 8 - bMin;
        ivec3 bMax = bMin + 7;
        vec3 tMax = (vec3(v) + max(vec3(stepDir), 0.0) - ro) * invDir;
        vec3 tDelta = abs(invDir);
        float tEnter = t;
        for (int k = 0; k < 24; ++k) {
            if (tEnter >= tStop) return tEnd;
            if (tEnter >= tSkip && occFor(imageLoad(materialImg, v + stored).r) == OCC_SOLID) return tEnter;
            int axis = tMax.x < tMax.y ? (tMax.x < tMax.z ? 0 : 2) : (tMax.y < tMax.z ? 1 : 2);
            tEnter = tMax[axis];
            v[axis] += stepDir[axis];
            tMax[axis] += tDelta[axis];
            if (any(lessThan(v, bMin)) || any(greaterThan(v, bMax))) break;
        }
        t = max(tEnter, t + 0.01) + 1e-3;
    }
    if (t < tStop) exitT = -1.0;
    return tEnd;
}
