#include "physics.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kGravity = 20.0f;   // a little more than real, for snappy jumps
constexpr float kSkin = 0.001f;

struct Box {
    float lo[3], hi[3];
};
Box boxOf(const Body& b, const float pos[3]) {
    return {{pos[0] - b.halfWidth, pos[1], pos[2] - b.halfWidth},
            {pos[0] + b.halfWidth, pos[1] + b.height, pos[2] + b.halfWidth}};
}

bool overlapsSolid(const Nearby& w, float vs, const Box& box) {
    int lo[3], hi[3];
    for (int i = 0; i < 3; ++i) {
        lo[i] = int(std::floor(box.lo[i] / vs + kSkin));
        hi[i] = int(std::floor(box.hi[i] / vs - kSkin));
    }
    for (int z = lo[2]; z <= hi[2]; ++z)
        for (int y = lo[1]; y <= hi[1]; ++y)
            for (int x = lo[0]; x <= hi[0]; ++x)
                if (solidMaterial(w.at(x, y, z))) return true;
    return false;
}

} // namespace

bool solidMaterial(uint8_t cell) {
    const uint8_t m = cell & 63u;
    // Air (with or without water), lava, and the plants that stand in air
    // (fungi 12, vines 13, dead vines 14, spore puffballs 27) are not solid.
    // Crystals, sand, mud, cocoons and spore flesh are.
    return m != 0 && m != 3 && (m < 12 || m > 14) && m != 27;
}

float clearDistance(const Nearby& world, float vs, const float from[3], const float dir[3], float maxDistance) {
    const float step = vs * 0.5f;
    for (float d = step; d <= maxDistance; d += step) {
        const int x = int(std::floor((from[0] + dir[0] * d) / vs));
        const int y = int(std::floor((from[1] + dir[1] * d) / vs));
        const int z = int(std::floor((from[2] + dir[2] * d) / vs));
        // Lava stops it too: a camera or a vehicle placed in lava is no good.
        if ((world.at(x, y, z) & 63u) != 0) return std::max(0.0f, d - 0.3f);
    }
    return maxDistance;
}

bool moveBody(Body& b, const Nearby& w, float vs, float dt) {
    if (!w.valid) return false;
    // Stuck in rock (spawned there, or rock appeared): lift out if that is close.
    if (overlapsSolid(w, vs, boxOf(b, b.pos))) {
        float p[3] = {b.pos[0], b.pos[1], b.pos[2]};
        for (int k = 1; k <= 20; ++k) {
            p[1] = b.pos[1] + float(k) * vs;
            if (!overlapsSolid(w, vs, boxOf(b, p))) {
                b.pos[1] = p[1];
                b.vel[1] = 0.0f;
                break;
            }
        }
    }
    const bool wasOnGround = b.onGround;
    b.onGround = false;
    // Small steps so nothing tunnels through a voxel.
    const float maxStep = vs * 0.4f;
    float travel = 0.0f;
    for (int i = 0; i < 3; ++i) travel = std::max(travel, std::abs(b.vel[i] * dt));
    const int steps = std::max(1, int(std::ceil(travel / maxStep)));
    const float h = dt / float(steps);
    for (int s = 0; s < steps; ++s) {
        for (int axis : {1, 0, 2}) {
            const float d = b.vel[axis] * h;
            if (d == 0.0f) continue;
            float p[3] = {b.pos[0], b.pos[1], b.pos[2]};
            p[axis] += d;
            if (!overlapsSolid(w, vs, boxOf(b, p))) {
                b.pos[axis] = p[axis];
                continue;
            }
            if (axis == 1) {
                if (d < 0.0f) {
                    b.onGround = true;
                    // Rest on the voxel's top.
                    b.pos[1] = std::floor(b.pos[1] / vs + 0.5f) * vs;
                }
                b.vel[1] = 0.0f;
                continue;
            }
            // Sideways into a wall: climb it if it is a low step.
            bool climbed = false;
            if (wasOnGround || b.onGround || b.water > 0.3f) {
                for (float lift = vs; lift <= b.stepUp + 1e-4f; lift += vs) {
                    float q[3] = {p[0], p[1] + lift, p[2]};
                    float up[3] = {b.pos[0], b.pos[1] + lift, b.pos[2]};
                    if (!overlapsSolid(w, vs, boxOf(b, up)) && !overlapsSolid(w, vs, boxOf(b, q))) {
                        b.pos[axis] = p[axis];
                        b.pos[1] = q[1];
                        climbed = true;
                        break;
                    }
                }
            }
            if (!climbed) b.vel[axis] = 0.0f;
        }
    }
    // Ground under the feet (standing still on a floor still counts).
    {
        float p[3] = {b.pos[0], b.pos[1] - vs * 0.25f, b.pos[2]};
        if (overlapsSolid(w, vs, boxOf(b, p))) b.onGround = true;
    }
    // Water and lava around the body.
    int wet = 0, total = 0;
    b.inLava = false;
    const int x = int(std::floor(b.pos[0] / vs)), z = int(std::floor(b.pos[2] / vs));
    for (int y = int(std::floor(b.pos[1] / vs)); y <= int(std::floor((b.pos[1] + b.height) / vs)); ++y) {
        const uint8_t c = w.at(x, y, z);
        wet += (c & 64u) ? 1 : 0;
        b.inLava = b.inLava || (c & 63u) == 3;
        ++total;
    }
    b.water = total > 0 ? float(wet) / float(total) : 0.0f;
    return true;
}

void updatePlayer(Body& b, const PlayerInput& in, const Nearby& world, float vs, float dt) {
    if (!world.valid) return;  // hold still until the collision box arrives
    const float sy = std::sin(in.yaw), cy = std::cos(in.yaw);
    float wish[2] = {sy * in.forward + cy * in.strafe, cy * in.forward - sy * in.strafe};
    const float len = std::sqrt(wish[0] * wish[0] + wish[1] * wish[1]);
    if (len > 1.0f) {
        wish[0] /= len;
        wish[1] /= len;
    }
    const bool swimming = b.water > 0.4f;
    float speed = in.sprint ? 7.5f : 4.2f;
    if (swimming) speed = 2.6f;
    if (b.inLava) speed *= 0.4f;
    const float accel = b.onGround ? 40.0f : (swimming ? 10.0f : 6.0f);
    for (int i = 0; i < 2; ++i) {
        const int axis = i == 0 ? 0 : 2;
        const float target = wish[i] * speed;
        const float diff = target - b.vel[axis];
        const float stepV = accel * dt;
        b.vel[axis] += std::clamp(diff, -stepV, stepV);
    }
    if (swimming) {
        // Buoyant: sink slowly, Space swims up, C dives.
        b.vel[1] += (-3.0f + (in.jump ? 9.0f : 0.0f) - (in.down ? 5.0f : 0.0f)) * dt;
        b.vel[1] *= std::pow(0.15f, dt);
        b.vel[1] = std::clamp(b.vel[1], -3.0f, 3.0f);
    } else {
        b.vel[1] -= kGravity * dt;
        if (in.jump && b.onGround) b.vel[1] = 6.2f;
        b.vel[1] = std::max(b.vel[1], -40.0f);
    }
    moveBody(b, world, vs, dt);
}

void drillPoint(const Vehicle& v, float out[3]) {
    const float cp = std::cos(v.drillPitch), sp = std::sin(v.drillPitch);
    const float fwd[3] = {std::sin(v.yaw) * cp, sp, std::cos(v.yaw) * cp};
    const float reach = 1.75f;
    out[0] = v.body.pos[0] + fwd[0] * reach;
    out[1] = v.body.pos[1] + 1.2f + fwd[1] * reach;
    out[2] = v.body.pos[2] + fwd[2] * reach;
}

bool updateVehicle(Vehicle& v, const VehicleInput& in, Engine& engine, float vs, float dt) {
    Body& b = v.body;
    if (!engine.nearby().valid) return false;
    const float maxSpeed = v.drilling ? 1.4f : 5.0f;
    const float target = in.throttle >= 0.0f ? in.throttle * maxSpeed : in.throttle * 2.0f;
    const float accel = b.onGround ? 4.0f : 0.5f;
    v.speed += std::clamp(target - v.speed, -accel * dt, accel * dt);
    if (b.onGround || b.water > 0.3f) v.yaw += in.steer * 1.1f * dt * (std::abs(v.speed) > 0.2f || in.steer != 0.0f ? 1.0f : 0.0f);
    v.drillPitch = std::clamp(v.drillPitch + in.pitchRate * dt, -0.6f, 0.45f);
    const float sy = std::sin(v.yaw), cy = std::cos(v.yaw);
    b.vel[0] = sy * v.speed;
    b.vel[2] = cy * v.speed;
    b.vel[1] -= kGravity * dt;
    if (b.water > 0.4f) b.vel[1] = std::max(b.vel[1], -2.0f);
    b.vel[1] = std::max(b.vel[1], -40.0f);
    const float before[2] = {b.pos[0], b.pos[2]};
    moveBody(b, engine.nearby(), vs, dt);
    // Blocked by rock: the tracks slip, the speed drops.
    const float moved = std::hypot(b.pos[0] - before[0], b.pos[2] - before[1]);
    if (dt > 0.0f && moved < std::abs(v.speed) * dt * 0.3f) v.speed *= std::pow(0.05f, dt);
    v.drilling = in.drill;
    v.drillSpin += (v.drilling ? 14.0f : 0.0f) * dt;
    bool bit = false;
    if (v.drilling) {
        v.drillTimer += dt;
        while (v.drillTimer >= 1.0f / 30.0f) {
            v.drillTimer -= 1.0f / 30.0f;
            float at[3];
            drillPoint(v, at);
            EditRequest e;
            e.kind = EditRequest::Bore;  // breaches magma: lava pours in
            for (int i = 0; i < 3; ++i) e.centre[i] = at[i] / vs;
            e.radius = 1.5f / vs;
            e.chance = 90;
            engine.queueEdit(e);
            bit = true;
        }
    } else {
        v.drillTimer = 0.0f;
    }
    return bit;
}
