#include "breath.h"

#include <algorithm>
#include <cmath>

void Lungs::update(const AirView& air, bool sealed, float dt) {
    if (chokeT_ >= 0.0f) {
        chokeT_ += dt;
        if (chokeT_ >= tuning.chokeSeconds) done_ = true;
        return;
    }
    const float here = air.valid && !sealed ? air.spores : 0.0f;
    // The air reads a frame or two late and per 80 cm cell: smooth it a little.
    air_ += (here - air_) * std::min(1.0f, dt * 4.0f);
    if (air_ > tuning.thinAir) {
        load_ += air_ * tuning.breatheIn * dt;
    } else {
        load_ -= tuning.clear * dt;
    }
    load_ = std::clamp(load_, 0.0f, 1.0f);
    if (load_ > tuning.harmFrom) {
        health_ -= (load_ - tuning.harmFrom) * tuning.harm * dt;
    } else if (load_ < tuning.healBelow) {
        health_ += tuning.heal * dt;
    }
    health_ = std::clamp(health_, 0.0f, 1.0f);

    // Coughing: more often the heavier the load.
    cough_ = std::max(0.0f, cough_ - dt * 2.5f);
    if (load_ > 0.2f) {
        nextCough_ -= dt;
        if (nextCough_ <= 0.0f) {
            seed_ = seed_ * 1664525u + 1013904223u;
            const float r = float(seed_ >> 8) / float(1u << 24);
            cough_ = 1.0f;
            ++coughs_;
            nextCough_ = (1.5f + 4.0f * r) * (1.3f - load_);
        }
    }
    if (health_ <= 0.0f) chokeT_ = 0.0f;
}

bool Lungs::comeRound() {
    if (!done_) return false;
    reset();
    return true;
}

void Lungs::reset() {
    load_ = 0.0f;
    health_ = 1.0f;
    air_ = 0.0f;
    chokeT_ = -1.0f;
    cough_ = 0.0f;
    nextCough_ = 3.0f;
    done_ = false;
}

BreathView Lungs::view() const {
    BreathView v;
    v.exposure = load_;
    v.health = health_;
    v.down = chokeT_ >= 0.0f ? std::min(1.0f, chokeT_ / (tuning.chokeSeconds * 0.7f)) : 0.0f;
    v.cough = cough_;
    return v;
}

const char* Lungs::warning() const {
    if (chokeT_ >= 0.0f) return "YOU CHOKED ON THE SPORES";
    if (health_ < 0.35f) return "SPORES IN YOUR LUNGS   GET TO CLEAN AIR";
    if (air_ > 0.25f) return "THICK SPORE CLOUD   DON'T BREATHE THIS";
    if (air_ > tuning.thinAir) return "SPORES IN THE AIR";
    return "";
}
