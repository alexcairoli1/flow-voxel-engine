#include "tools.h"

#include <algorithm>
#include <cmath>

const char* Tools::toolName() const {
    switch (tool_) {
    case Tool::Pickaxe: return "PICKAXE";
    case Tool::Drill: return "DRILL";
    case Tool::Charge: return "CHARGES";
    }
    return "";
}

void Tools::queueDig(Engine& engine, const float centre[3], float radius, uint32_t chance) {
    EditRequest e;
    e.kind = EditRequest::Dig;
    for (int i = 0; i < 3; ++i) e.centre[i] = centre[i] / voxelSize_;
    e.radius = radius / voxelSize_;
    e.chance = chance;
    engine.queueEdit(e);
}

void Tools::digAt(Engine& engine, const float position[3], float radius) { queueDig(engine, position, radius, 255); }

bool Tools::placeCharge(const float position[3]) {
    if (charges_.size() >= 16) return false;
    charges_.push_back({nextId_++, {position[0], position[1], position[2]}, -1.0});
    soundEvents_.push_back({SoundEvent::ChargePlaced, {position[0], position[1], position[2]}});
    return true;
}

std::vector<std::array<float, 3>> Tools::litCharges() const {
    std::vector<std::array<float, 3>> out;
    for (const Charge& c : charges_) {
        if (c.fuseAt >= 0.0) out.push_back({c.position[0], c.position[1], c.position[2]});
    }
    return out;
}

void Tools::detonateAll(double now) {
    soundEvents_.push_back({SoundEvent::Detonator, {0.0f, 0.0f, 0.0f}});
    double at = now;
    for (Charge& c : charges_) {
        if (c.fuseAt < 0.0 || c.fuseAt > at) c.fuseAt = at;
        at += tuning_.detonateStagger;
    }
}

void Tools::update(Engine& engine, double now, float dt, bool held, bool pressed) {
    // Fire in a charge's gas cell (burning gas, another blast) sets it off.
    for (const auto& [id, fire] : engine.chargeFire()) {
        if (fire < tuning_.fireToIgnite) continue;
        for (Charge& c : charges_) {
            if (c.id == id && (c.fuseAt < 0.0 || c.fuseAt > now + 0.05)) c.fuseAt = now + 0.05;
        }
    }

    // The tool in hand, aimed at whatever the crosshair is on.
    const PickResult& pick = engine.pick();
    const float vs = voxelSize_;
    const float distance = pick.distance * vs;
    auto surface = [&](float depthVoxels, float out[3]) {
        for (int i = 0; i < 3; ++i) out[i] = (pick.position[i] - pick.normal[i] * depthVoxels) * vs;
    };
    drillHeld_ = held;
    if (tool_ == Tool::Drill && held) {
        drillTimer_ += dt;
    } else {
        drillTimer_ = 0.0f;
    }
    if (pick.valid) {
        if (tool_ == Tool::Pickaxe && (pressed || (held && now >= nextSwing_)) && distance <= tuning_.pickReach) {
            float centre[3];
            surface(tuning_.pickRadius / vs * 0.4f, centre);
            queueDig(engine, centre, tuning_.pickRadius, 255);
            soundEvents_.push_back({SoundEvent::Pick, {centre[0], centre[1], centre[2]}});
            nextSwing_ = now + tuning_.pickInterval;
        } else if (tool_ == Tool::Drill && drillTimer_ >= tuning_.drillInterval && distance <= tuning_.drillReach) {
            // One bite per flow tick; the pick result lags a frame, which only
            // spreads the bites over a slightly wider face.
            drillTimer_ = std::fmod(drillTimer_, tuning_.drillInterval);
            float centre[3];
            surface(tuning_.drillRadius / vs * 0.5f, centre);
            queueDig(engine, centre, tuning_.drillRadius, tuning_.drillChance);
            soundEvents_.push_back({SoundEvent::DrillBite, {centre[0], centre[1], centre[2]}});
        } else if (tool_ == Tool::Charge && pressed && distance <= tuning_.chargeReach) {
            float centre[3];
            surface(-1.2f, centre);  // resting on the surface
            placeCharge(centre);
        }
    }

    // Charges whose time has come go off; nearby charges follow.
    for (bool fired = true; fired;) {
        fired = false;
        for (size_t i = 0; i < charges_.size(); ++i) {
            Charge c = charges_[i];
            if (c.fuseAt < 0.0 || now < c.fuseAt) continue;
            EditRequest e;
            e.kind = EditRequest::Blast;
            for (int k = 0; k < 3; ++k) e.centre[k] = c.position[k] / vs;
            e.radius = tuning_.blastRadius / vs;
            engine.queueEdit(e);
            soundEvents_.push_back({SoundEvent::Blast, {c.position[0], c.position[1], c.position[2]}});
            ++detonations_;
            charges_.erase(charges_.begin() + ptrdiff_t(i));
            const float chain = tuning_.blastRadius * tuning_.chainReach;
            for (Charge& o : charges_) {
                const float dx = o.position[0] - c.position[0], dy = o.position[1] - c.position[1],
                            dz = o.position[2] - c.position[2];
                if (dx * dx + dy * dy + dz * dz <= chain * chain &&
                    (o.fuseAt < 0.0 || o.fuseAt > now + tuning_.chainDelay)) {
                    o.fuseAt = now + tuning_.chainDelay;
                }
            }
            fired = true;
            break;
        }
    }

    std::vector<ChargeView> views;
    for (const Charge& c : charges_) {
        ChargeView v;
        v.id = c.id;
        for (int k = 0; k < 3; ++k) v.centre[k] = c.position[k] / vs;
        // Slow blink while waiting, fast once lit.
        const double period = c.fuseAt >= 0.0 ? 0.12 : 1.0;
        v.blink = std::fmod(now + c.id * 0.37, period) < period * 0.35 ? 1.0f : 0.15f;
        views.push_back(v);
    }
    engine.setCharges(views, showCrosshair);
}
