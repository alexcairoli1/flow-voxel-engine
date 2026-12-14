#pragma once

#include "engine.h"

#include <array>
#include <vector>

// The player's digging and blasting tools: pickaxe, drill, charges and big
// plastic charges with a remote detonator, and light beacons to mark the way. Works in metres and seconds; hands the engine edits in
// voxels. The terrain changes on the GPU (shaders/edit.comp); fire reaching a
// charge, or another charge going off nearby, sets it off too.
class Tools {
public:
    enum class Tool { Pickaxe, Drill, Charge, Beacon, BigCharge, Scraper };

    // Reach, size and pace of each tool (metres, seconds).
    struct Tuning {
        float pickReach = 4.0f;
        float pickRadius = 0.5f;
        float pickInterval = 0.3f;   // one swing per this, while held
        float drillReach = 3.0f;
        float drillRadius = 0.4f;
        uint32_t drillChance = 70;   // of 255 voxels per bite: about 1.5 m/s into rock
        float drillInterval = 1.0f / 30.0f;
        float chargeReach = 6.0f;
        float blastRadius = 2.4f;
        float bigBlastRadius = 4.6f;  // the big plastic charge: about 7 times the rock
        float chainReach = 1.6f;     // times blastRadius: other charges this close go off
        float chainDelay = 0.1f;
        float detonateStagger = 0.12f;  // remote detonation fires charges this far apart
        float fireToIgnite = 0.15f;  // flame (0..1) in a charge's gas cell that sets it off
        float beaconReach = 5.0f;
        // The scraper: a wire brush on a pole that scrubs moss, fungi and
        // vines off the rock (and nothing else), raising a puff of spores.
        float scrapeReach = 3.2f;
        float scrapeRadius = 0.45f;
        float scrapeInterval = 0.12f;
    };

    explicit Tools(float voxelSize) : voxelSize_(voxelSize) {}

    void select(Tool t) { tool_ = t; }
    Tool tool() const { return tool_; }
    const char* toolName() const;

    // Once a frame, after Engine::collectStats. held: the use button is down;
    // pressed: it went down this frame. Uses the engine's pick result (what
    // the crosshair is on), queues edits, and hands the engine the charges.
    void update(Engine& engine, double now, float dt, bool held, bool pressed);
    // Sets off every placed charge, a short stagger apart.
    void detonateAll(double now);

    // Scripted actions for headless tests, in metres.
    void digAt(Engine& engine, const float position[3], float radius);
    bool placeCharge(const float position[3], bool big = false);
    // A beacon post standing up from the air voxel at position.
    void placeBeacon(Engine& engine, const float position[3], uint32_t direction = 2);

    bool showCrosshair = true;

    // What the tools did, for the sound system (positions in metres).
    struct SoundEvent {
        enum Kind { Pick, DrillBite, ChargePlaced, Blast, Detonator, BigBlast, Scrape } kind;
        float position[3];
    };
    std::vector<SoundEvent> takeSoundEvents() { return std::move(soundEvents_); }
    // The same, without taking them (the cave creatures hear them too).
    const std::vector<SoundEvent>& soundEvents() const { return soundEvents_; }
    // Scripted: scrape plants off round a point (metres).
    void scrapeAt(Engine& engine, const float position[3]);
    // Charges whose fuse is lit (they beep), in metres.
    std::vector<std::array<float, 3>> litCharges() const;
    bool drilling() const { return (tool_ == Tool::Drill && drillHeld_) || vehicleDrilling_; }
    // The drill vehicle's drill, for the sound: running, and a bite at a point (metres).
    void setVehicleDrilling(bool on) { vehicleDrilling_ = on; }
    void vehicleBite(const float at[3]) { soundEvents_.push_back({SoundEvent::DrillBite, {at[0], at[1], at[2]}}); }

    size_t chargeCount() const { return charges_.size(); }
    int beaconsPlaced() const { return beaconsPlaced_; }
    void clearCharges() { charges_.clear(); }
    int detonations() const { return detonations_; }
    const Tuning& tuning() const { return tuning_; }

private:
    struct Charge {
        int id;
        float position[3];  // metres
        double fuseAt;      // when it goes off; < 0 while waiting for the detonator
        bool big;           // the big plastic charge
    };

    void queueDig(Engine& engine, const float centre[3], float radius, uint32_t chance);

    Tuning tuning_;
    float voxelSize_;
    float radiusOf(const Charge& c) const { return c.big ? tuning_.bigBlastRadius : tuning_.blastRadius; }

    Tool tool_ = Tool::Pickaxe;
    double nextSwing_ = 0.0;
    float drillTimer_ = 0.0f;
    int nextId_ = 1;
    int detonations_ = 0;
    int beaconsPlaced_ = 0;
    std::vector<Charge> charges_;
    std::vector<SoundEvent> soundEvents_;
    bool drillHeld_ = false;
    bool vehicleDrilling_ = false;
};
