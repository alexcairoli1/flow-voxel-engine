#pragma once

#include "engine.h"

// The player's lungs: spores breathed in build up, and once there are enough
// of them they eat away at health. Clean air clears them slowly, and health
// comes back once they are mostly gone. Health at zero: the player chokes
// (the view fades out) and comes round again where they started.
//
// Thin haze is a slow threat (a minute or more before it hurts); a thick
// cloud (a broken cocoon after a few minutes) hurts within seconds.
// The vehicle's cab is sealed and filtered: no spores in there.
class Lungs {
public:
    struct Tuning {
        float breatheIn = 0.08f;    // spore load gained per second per unit of cloud (0..1)
        float clear = 0.012f;       // load lost per second in clean air
        float thinAir = 0.01f;      // cloud thinner than this counts as clean air
        float harmFrom = 0.35f;     // load at which health starts to go
        float harm = 0.09f;         // health lost per second per unit of load above harmFrom
        float heal = 0.015f;        // health regained per second while the load is under healBelow
        float healBelow = 0.15f;
        float chokeSeconds = 2.5f;  // fade out, then come round
    };

    // dt in seconds; sealed: in the vehicle.
    void update(const AirView& air, bool sealed, float dt);
    // True once, when the fade after choking is over: put the player back.
    bool comeRound();
    void reset();
    // For tests: start from this load and health.
    void setState(float load, float health) {
        load_ = load;
        health_ = health;
    }

    BreathView view() const;
    float load() const { return load_; }
    float health() const { return health_; }
    bool choking() const { return chokeT_ >= 0.0f; }
    float sporesHere() const { return air_; }
    int coughs() const { return coughs_; }
    // A short line for the overlay while it matters (empty otherwise).
    const char* warning() const;

    Tuning tuning;

private:
    float load_ = 0.0f;
    float health_ = 1.0f;
    float air_ = 0.0f;       // spores in the air breathed, smoothed
    float chokeT_ = -1.0f;   // seconds since choking, -1: breathing
    float cough_ = 0.0f;     // a cough's strength, fading
    float nextCough_ = 3.0f; // seconds to the next cough while the load is high
    int coughs_ = 0;
    unsigned seed_ = 12345u;
    bool done_ = false;
};
