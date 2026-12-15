#pragma once

#include "engine.h"
#include "physics.h"
#include "tools.h"
#include "voxel_model.h"

#include <random>
#include <unordered_map>
#include <string>
#include <vector>

// A living cave: small grazers come out of the dark to eat the moss that
// grows in beacon light, breed while it lasts and drift away when it is
// gone; a pale stalker comes for the grazers once a herd has gathered, and
// then for the player, creeping up out of the lamp's reach and pulling back
// when the beam finds it. Beacon light keeps it from striking.
//
// The moss comes from the plants pass (Engine::ecologyFeed: floor moss it
// looked at, and the beacons near the camera); each creature walks in its
// own small box of voxels read back from the GPU (Engine::creatureBoxes).
// Grazers bite moss off with EDIT_SCRUB edits. Works in metres and seconds.
// See docs/ecology.md.
class Ecology {
public:
    struct Tuning {
        int maxGrazers = 12;
        float mossPerGrazer = 30.0f;    // floor moss voxels near the player that feed one grazer
        float firstAfter = 20.0f;       // seconds of moss before the first grazer comes
        float spawnEvery = 7.0f;        // seconds between grazers coming out while there is room
        float biteEvery = 1.8f;         // seconds per bite of moss while grazing
        int bitesToBreed = 9;
        float starveAfter = 40.0f;      // seconds without finding moss before a grazer leaves
        float herdForStalker = 60.0f;   // seconds with 3 or more grazers about before the stalker comes
        float stalkerWarning = 7.0f;    // seconds of its clicks before it shows
        float stalkerCooldown = 150.0f; // seconds after it leaves before another can come
        float stalkLimit = 75.0f;       // seconds it stalks the player before giving up
        float killPause = 25.0f;        // seconds after a kill before it hunts a grazer again
        float beaconSafeM = 5.0f;       // it never strikes the player this close to a beacon
        float plantSpeed = 1.0f;        // growth steps per flow tick (EngineConfig::plantSpeed)
        float timeScale = 1.0f;         // tests: every timer runs this much faster
    };

    // What the creatures know of the player (metres).
    struct Player {
        float eye[3] = {};
        float forward[3] = {0, 0, 1};
        float feet[3] = {};
        bool lamp = true;
        float lampCos = 0.9f;     // cosine of the lamp's outer cone angle
        float lampRangeM = 32.0f;
        bool onFoot = true;       // the stalker leaves a player in the vehicle alone
    };

    struct SoundEvent {
        enum Kind { Chitter, Bite, Scurry, Click, Screech, Kill } kind;
        float position[3];
    };

    explicit Ecology(float voxelSize) : vs_(voxelSize) {}

    // Builds the grazer and stalker models and gives them to the engine.
    bool init(Engine& engine, std::string& error);

    // Once a frame after Engine::collectStats (and after the tools, whose
    // noises scare grazers). others: the rest of the models to draw (the
    // test creatures); hands the engine them and the creatures' poses, and
    // the boxes to read back next.
    void update(Engine& engine, const std::vector<ModelInstanceView>& others, const Player& player,
                const std::vector<Tools::SoundEvent>& noises, float dt, float time);

    // How bright the helmet lamp burns (0..1): it stutters while the stalker is near.
    float lampLevel() const { return lamp_; }
    // A push for the player (metres per second) when the stalker strikes; once.
    bool takeShove(float out[3]);
    std::vector<SoundEvent> takeSoundEvents() { return std::move(sounds_); }

    // Tests: put a grazer or the stalker (hunting at once) at a point, feet in metres.
    void spawnGrazer(const float feet[3]);
    void spawnStalker(const float feet[3]);

    bool enabled = true;
    Tuning tuning;

    struct Stats {
        int grazers = 0, stalkers = 0;
        int bites = 0, births = 0, kills = 0, strikes = 0, spooks = 0, left = 0;
        float floorMoss = 0.0f;  // estimate near the player
    };
    const Stats& stats() const { return stats_; }
    // One line for the overlay and logs.
    std::string describe() const;
    // Every creature: kind, state and where (for tests).
    void printCreatures() const;

private:
    enum class Kind { Grazer, Stalker };
    enum class State { Wander, Seek, Graze, Flee, Leave, Warn, Hunt, Feed, Stalk, Spooked, Strike, Retreat };
    struct Creature {
        Kind kind = Kind::Grazer;
        State state = State::Wander;
        Body body;
        float yaw = 0.0f, targetYaw = 0.0f;
        float speed = 0.0f, targetSpeed = 0.0f;
        float phase = 0.0f, look = 0.0f, headDown = 0.0f, crouch = 0.0f;
        float timer = 0.0f;    // in the current state
        float think = 0.0f;    // until the next look round
        float sound = 0.0f;    // until the next call
        float hungry = 0.0f;   // seconds since moss was found (grazers); since the kill (stalker)
        int food = 0;
        bool hasTarget = false;
        int target[3] = {};    // moss voxel (grazer), world voxels
        int prey = -1;         // id of the grazer hunted
        int id = 0;
        float stuck = 0.0f;
        bool visible = false;  // in the player's view last frame
        bool dead = false;
        float flee[3] = {};    // what it runs from (metres)
        bool hasHome = false;  // grazers: the moss they last ate, to wander back to
        float home[3] = {};
    };
    struct MossCell {
        float weight = 0.0f;     // samples, fading over kMossMemory seconds
        int last[3] = {};        // the latest sample (world voxels)
        float firstSeen = -1.0f; // when moss was first sampled here
    };

    void readMoss(const EcologyFeed& feed, float time, float dt);
    void spawnFromMoss(const Player& p, float time);
    void thinkGrazer(Creature& c, const Player& p, float dt, Engine& engine);
    void thinkStalker(Creature& c, const Player& p, float dt);
    void stalkerArrival(const Player& p, float dt);
    void steer(Creature& c, const Nearby& box, float wantYaw, float wantSpeed, float dt);
    bool walk(Creature& c, const Nearby& box, float dt);
    const Nearby* boxFor(const Creature& c, const Engine& engine) const;
    bool findMoss(Creature& c, const Nearby& box) const;
    bool nearBeacon(const float pos[3], float metres) const;
    bool inView(const Player& p, const float pos[3], float maxM, float cosMin) const;
    bool litByLamp(const Player& p, const float pos[3]) const;
    Creature* byId(int id);
    void sound(SoundEvent::Kind k, const float pos[3]) { sounds_.push_back({k, {pos[0], pos[1], pos[2]}}); }
    void newCreature(Kind kind, const float feet[3], float yaw);
    float uniform(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng_); }

    float vs_;
    VoxelModel grazerModel_, stalkerModel_;
    int grazerId_ = -1, stalkerId_ = -1;
    std::vector<Creature> list_;
    int nextId_ = 1;
    std::unordered_map<long long, MossCell> moss_;      // 4 m cell -> moss seen there
    std::vector<std::array<float, 3>> beacons_;         // metres
    float clock_ = 0.0f;          // ecology seconds (times timeScale)
    int capacity_ = 0;            // grazers the moss near the player feeds
    int stalkSpooks_ = 0;
    float lampHold_ = 0.0f, lampDip_ = 1.0f, strikeDark_ = 0.0f;
    int headPart_[2] = {-1, -1};  // head part of the grazer and stalker models
    float spawnTimer_ = 0.0f;
    float herdTime_ = 0.0f;
    float cooldown_ = 0.0f;
    float warnTimer_ = -1.0f;     // > 0: the stalker is on its way (clicks before it shows)
    float warnAt_[3] = {};
    float clickTimer_ = 0.0f;
    float lamp_ = 1.0f;
    float flickerTimer_ = 0.0f;
    float shove_[3] = {};
    bool hasShove_ = false;
    std::vector<SoundEvent> sounds_;
    Stats stats_;
    std::mt19937 rng_{20261214u};
};
