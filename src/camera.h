#pragma once

#include <cmath>

// Free-flying camera. Position is in metres; the engine converts to voxels.
struct FlyCamera {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float yaw = 0.0f;    // radians, 0 looks along +z
    float pitch = 0.0f;  // radians, positive looks up
    float fovY = 1.15f;  // about 66 degrees

    void basis(float fwd[3], float right[3], float up[3]) const {
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        const float cy = std::cos(yaw), sy = std::sin(yaw);
        fwd[0] = sy * cp;
        fwd[1] = sp;
        fwd[2] = cy * cp;
        right[0] = cy;
        right[1] = 0.0f;
        right[2] = -sy;
        // up = fwd x right, so looking level gives up = +y (world up).
        up[0] = fwd[1] * right[2] - fwd[2] * right[1];
        up[1] = fwd[2] * right[0] - fwd[0] * right[2];
        up[2] = fwd[0] * right[1] - fwd[1] * right[0];
    }

    void look(float dx, float dy, float sensitivity) {
        yaw += dx * sensitivity;
        pitch -= dy * sensitivity;
        const float limit = 1.55f;
        pitch = pitch > limit ? limit : (pitch < -limit ? -limit : pitch);
    }

    // Moves in camera space: forward/right relative to view, up in world space.
    void move(float forward, float strafe, float rise) {
        float f[3], r[3], u[3];
        basis(f, r, u);
        x += f[0] * forward + r[0] * strafe;
        y += f[1] * forward + r[1] * strafe + rise;
        z += f[2] * forward + r[2] * strafe;
    }
};
