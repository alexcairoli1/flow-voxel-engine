#include "creatures.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kPi = 3.14159265f;

float wrapAngle(float a) {
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

bool hasLegs(const VoxelModel& m) {
    for (const ModelPart& p : m.parts) {
        switch (roleFromName(p.name)) {
        case PartRole::LegL: case PartRole::LegR: case PartRole::LegFrontL: case PartRole::LegFrontR:
        case PartRole::LegBackL: case PartRole::LegBackR:
            return true;
        default: break;
        }
    }
    return false;
}

}  // namespace

int Creatures::load(Engine& engine, const std::string& path, std::string& error) {
    VoxelModel m;
    if (!loadModel(path, m, error)) return -1;
    const int id = engine.addModel(m, error);
    if (id < 0) return -1;
    models_.push_back(std::move(m));
    engineIds_.push_back(id);
    return int(models_.size()) - 1;
}

void Creatures::spawn(int model, const float position[3], float yaw) {
    if (model < 0 || model >= int(models_.size())) return;
    const VoxelModel& m = models_[size_t(model)];
    Creature c;
    c.model = model;
    c.walker = hasLegs(m);
    float lo[3], hi[3];
    m.bounds(lo, hi);
    // An upright box a little narrower than the model, so legs and tails may
    // brush the walls.
    const float across = std::min(hi[0] - lo[0], hi[2] - lo[2]) * m.voxelMetres;
    c.body.halfWidth = std::clamp(across * 0.4f, 0.15f, 0.7f);
    c.body.height = std::max(0.3f, (hi[1] - lo[1]) * m.voxelMetres * 0.95f);
    c.body.stepUp = std::clamp(c.body.height * 0.3f, 0.2f, 0.5f);
    for (int k = 0; k < 3; ++k) {
        c.body.pos[k] = position[k];
        c.home[k] = position[k];
    }
    c.yaw = c.targetYaw = yaw;
    c.phase = uniform(0.0f, 2.0f * kPi);
    c.timer = uniform(0.5f, 2.0f);
    list_.push_back(c);
}

void Creatures::update(Engine& engine, float dt, float time, const float player[3]) {
    const float vs = engine.voxelSize();
    const Nearby& world = engine.nearby();
    std::vector<ModelInstanceView> views;
    views.reserve(list_.size());
    for (Creature& c : list_) {
        const VoxelModel& m = models_[size_t(c.model)];
        // Only move inside the collision box (with a margin), where the
        // voxels are known; elsewhere wait.
        bool known = world.valid;
        for (int k = 0; k < 3 && known; ++k) {
            const float v = c.body.pos[k] / vs - float(world.origin[k]);
            known = v > 6.0f && v < float(Nearby::kSize[k]) - 6.0f - (k == 1 ? c.body.height / vs : 0.0f);
        }
        if (c.walker && known) {
            c.timer -= dt;
            const float dx = c.home[0] - c.body.pos[0], dz = c.home[2] - c.body.pos[2];
            const bool far = dx * dx + dz * dz > 25.0f;
            if (c.timer <= 0.0f) {
                // Walk or stand; turn a little, or back towards home when far.
                const bool walk = far || uniform(0.0f, 1.0f) < 0.65f;
                c.targetSpeed = walk ? (m.fourLegged() ? 1.6f : 1.1f) * uniform(0.8f, 1.2f) : 0.0f;
                c.targetYaw = far ? std::atan2(dx, dz) : c.yaw + uniform(-1.0f, 1.0f);
                c.timer = walk ? uniform(2.0f, 5.0f) : uniform(1.0f, 3.0f);
            }
            c.speed += (c.targetSpeed - c.speed) * std::min(1.0f, dt * 3.0f);
            c.yaw += wrapAngle(c.targetYaw - c.yaw) * std::min(1.0f, dt * 2.5f);
            const float wantX = std::sin(c.yaw) * c.speed, wantZ = std::cos(c.yaw) * c.speed;
            c.body.vel[0] = wantX;
            c.body.vel[2] = wantZ;
            c.body.vel[1] = std::max(c.body.vel[1] - 20.0f * dt, -20.0f);
            const float before[3] = {c.body.pos[0], c.body.pos[1], c.body.pos[2]};
            if (moveBody(c.body, world, vs, dt)) {
                const float moved = std::hypot(c.body.pos[0] - before[0], c.body.pos[2] - before[2]);
                // Walked into a wall: turn away.
                if (c.speed > 0.4f && moved < c.speed * dt * 0.3f) {
                    c.targetYaw = c.yaw + (uniform(0.0f, 1.0f) < 0.5f ? 1.0f : -1.0f) * uniform(1.6f, 3.0f);
                    c.timer = uniform(1.0f, 2.5f);
                }
                // Legs follow the ground actually covered.
                const float stride = std::max(0.3f, c.body.height * (m.fourLegged() ? 0.9f : 0.75f));
                c.phase += moved / stride * kPi;
            }
            // The head turns towards the player when near.
            const float px = player[0] - c.body.pos[0], pz = player[2] - c.body.pos[2];
            float look = 0.0f;
            if (px * px + pz * pz < 64.0f) look = std::clamp(wrapAngle(std::atan2(px, pz) - c.yaw), -0.8f, 0.8f);
            c.look += (look - c.look) * std::min(1.0f, dt * 4.0f);
        }
        const ModelPose pose = c.walker ? animate(m, c.speed, c.phase, c.look, time) : ModelPose{};
        const float at[3] = {c.body.pos[0] / vs, c.body.pos[1] / vs, c.body.pos[2] / vs};
        ModelInstanceView view;
        view.model = engineIds_[size_t(c.model)];
        view.parts = partTransforms(m, pose, at, c.yaw, vs);
        views.push_back(std::move(view));
    }
    engine.setModelInstances(views);
    views_ = std::move(views);
}
