#pragma once

#include "engine.h"
#include "physics.h"
#include "voxel_model.h"

#include <random>
#include <string>
#include <vector>

// Voxel models placed in the world. Models with legs wander near where they
// were put (walking, stopping, turning at walls, looking at the player) with
// the procedural walk from voxel_model.h; the rest stand still as props.
// A stand-in for real creature behaviour, to see models move in the caves.
class Creatures {
public:
    // Loads a .vox or .fvm and gives it to the engine; the model's index, or
    // -1 with a message.
    int load(Engine& engine, const std::string& path, std::string& error);
    int modelCount() const { return int(models_.size()); }
    const VoxelModel& model(int i) const { return models_[size_t(i)]; }

    // Puts a model at position (metres, the middle of its underside), facing yaw.
    void spawn(int model, const float position[3], float yaw);
    size_t count() const { return list_.size(); }

    // Moves the walkers (only those inside the collision box around the
    // player; the rest wait) and sends every model's pose to the engine.
    void update(Engine& engine, float dt, float time, const float player[3]);
    // The poses last sent, for drawing together with the cave creatures.
    const std::vector<ModelInstanceView>& views() const { return views_; }

private:
    struct Creature {
        int model = 0;
        bool walker = false;
        Body body;
        float yaw = 0.0f, targetYaw = 0.0f;
        float speed = 0.0f, targetSpeed = 0.0f;
        float phase = 0.0f, look = 0.0f;
        float timer = 0.0f;  // until the next change of mind
        float home[3] = {};
    };
    std::vector<VoxelModel> models_;
    std::vector<int> engineIds_;
    std::vector<Creature> list_;
    std::vector<ModelInstanceView> views_;
    std::mt19937 rng_{1234};
    float uniform(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng_); }
};
