#pragma once

#include "audio.h"
#include "engine.h"
#include "tools.h"

#include <random>
#include <vector>

// Turns the world into sound, once a frame: what flows near the listener
// (from the engine's audio probe) becomes the mixer's beds, panned to the
// speakers (stereo or 5.1), quieter with distance and muffled by the matter
// in between (denser and thicker muffles more and darker: the mass law); a
// sound behind rock is also heard the way round through the air, from where
// that way reaches you (a tunnel mouth), duller for each corner it turns.
// The probe's reverb rays bounce round the space: when their energy comes
// back sets the echoes (from their real directions) and the decay time. Tool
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
        float rockHalfM = 0.5f;       // rock thickness that cuts a sound to a quarter (other matter by its mass)
        float cornerGain = 0.8f;      // a way round with one corner, against the same distance in the open
        float cornerLoss = 0.6f;      // and for each corner more
        float cornerDull = 0.45f;     // high frequencies kept per corner (sound bends round corners darker)
        float dripEvery = 1.6f;       // seconds, average
        float creakEvery = 22.0f;
        float deafenWithinM = 12.0f;  // a charge closer than this makes the ears ring
    };

    Soundscape(audio::AudioMixer& mixer, float voxelSize);

    // After Engine::collectStats. Also hands the engine this frame's
    // points to measure (one-shots wait a frame or two for the answer).
    void update(Engine& engine, Tools& tools, const Listener& listener, float dt, bool sonarPing);

    Tuning tuning;

    // A one-shot at a point (metres), heard through the rock and round
    // corners like the blasts (it waits a frame or two to know the way).
    void playAt(audio::Shot kind, const float pos[3], float loudness) { queue(kind, pos, loudness, 1.0f, false); }

    // For tests and the stats overlay.
    const audio::MixParams& params() const { return params_; }
    int emitterCount() const { return emitters_; }
    // Of the sounding cells: how many lie behind rock, how many of those have
    // a way round through the air, and its average number of corners.
    int hiddenCount() const { return hidden_; }
    int pathCount() const { return paths_; }
    float averageTurns() const { return paths_ > 0 ? float(turnSum_) / float(paths_) : 0.0f; }

private:
    struct Pending {
        int id;
        audio::ShotParams shot;
        float position[3];  // metres
        float base;
        int frames;
        bool deafens;
    };

    // How a sound at a point reaches the listener: straight (through what
    // lies in between) and, if rock is in the way, round through the air.
    struct Placement {
        audio::Gains gain{};  // per speaker, for a sound of loudness 1
        float level = 0.0f;   // overall gain (both ways together)
        float cutoff = 20000.0f;
        float visible = 1.0f;  // how open the best way is (0..1): sets the reverb send
        float distance = 0.0f; // metres, straight
        float delay = 0.0f;    // seconds, by the louder way
    };
    Placement placeAt(const float pos[3], const Listener& l, float rockM, const AudioPath* path, bool closeSpread) const;
    void toLocal(const float world[3], const Listener& l, float out[3]) const;

    void updateRoom(const AudioView& view, const Listener& l, float dt);
    void updateBeds(const AudioView& view, const Listener& l, Tools& tools, float dt);
    // Gains, delay and muffling for a one-shot at a point. rockM < 0: unknown (none).
    audio::ShotParams place(audio::Shot kind, const float pos[3], const Listener& l, float base, float rockM,
                            const AudioPath* path = nullptr) const;
    void queue(audio::Shot kind, const float pos[3], float base, float size, bool deafens);
    float rand01() { return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng_); }

    audio::AudioMixer& mixer_;
    float voxelSize_;
    audio::MixParams params_;
    std::vector<Pending> pending_;
    int nextQuery_ = 1;
    int emitters_ = 0;
    int hidden_ = 0, paths_ = 0, turnSum_ = 0;
    float biteLevel_ = 0.0f;
    float beepTimer_ = 0.0f;
    float dripTimer_ = 1.0f;
    float creakTimer_ = 8.0f;
    bool roomInit_ = false;
    std::mt19937 rng_{20261209u};
    std::vector<float> rayDir_;  // unit directions of the probe's rays (x, y, z)
};
