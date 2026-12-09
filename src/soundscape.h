#pragma once

#include "audio.h"
#include "engine.h"
#include "tools.h"

#include <random>
#include <vector>

// Turns the world into sound, once a frame: what flows near the listener
// (from the engine's audio probe) becomes the mixer's beds, placed left or
// right, quieter with distance and muffled by the rock in between; the shape
// of the space around the listener (the probe's rays) sets the reverb; tool
// use, blasts, lit charges, drips and the rock settling become one-shots.
class Soundscape {
public:
    struct Listener {
        float position[3];  // metres
        float forward[3];
        float right[3];
        float up[3];
    };

    // Loudness and reach of each part, in one place for tuning.
    struct Tuning {
        // Amount (cells or units per tick in one 6.4 m cell) at which a flow
        // reaches about 63% of its loudness: water flow, water fall, lava,
        // boil, vents, fire.
        float scale[AudioEmitter::kChannels] = {120.0f, 50.0f, 60.0f, 150.0f, 20.0f, 300.0f};
        float level[AudioEmitter::kChannels] = {0.45f, 0.8f, 0.9f, 0.45f, 0.22f, 1.0f};
        float referenceM = 2.5f;      // full loudness this close
        float rockHalfM = 0.5f;       // rock thickness that cuts a sound to a quarter
        float dripEvery = 1.6f;       // seconds, average
        float creakEvery = 22.0f;
        float deafenWithinM = 12.0f;  // a charge closer than this makes the ears ring
    };

    Soundscape(audio::AudioMixer& mixer, float voxelSize);

    // After Engine::collectStats. Also hands the engine this frame's
    // points to measure (one-shots wait a frame or two for the answer).
    void update(Engine& engine, Tools& tools, const Listener& listener, float dt, bool sonarPing);

    Tuning tuning;

    // For tests and the stats overlay.
    const audio::MixParams& params() const { return params_; }
    int emitterCount() const { return emitters_; }

private:
    struct Pending {
        int id;
        audio::ShotParams shot;
        float position[3];  // metres
        float base;
        int frames;
        bool deafens;
    };

    void updateRoom(const AudioView& view, const Listener& l, float dt);
    void updateBeds(const AudioView& view, const Listener& l, Tools& tools, float dt);
    // Gains, delay and muffling for a sound at a point. rockM < 0: unknown (none).
    audio::ShotParams place(audio::Shot kind, const float pos[3], const Listener& l, float base, float rockM) const;
    void queue(audio::Shot kind, const float pos[3], float base, float size, bool deafens);
    float rand01() { return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng_); }

    audio::AudioMixer& mixer_;
    float voxelSize_;
    audio::MixParams params_;
    std::vector<Pending> pending_;
    int nextQuery_ = 1;
    int emitters_ = 0;
    float biteLevel_ = 0.0f;
    float beepTimer_ = 0.0f;
    float dripTimer_ = 1.0f;
    float creakTimer_ = 8.0f;
    bool roomInit_ = false;
    std::mt19937 rng_{20261209u};
    std::vector<float> rayDir_;  // unit directions of the probe's rays (x, y, z)
};
