#include "tools.h"

#include <algorithm>
#include <cmath>

const char* Tools::toolName() const {
    switch (tool_) {
    case Tool::Pickaxe: return "PICKAXE";
    case Tool::Drill: return "DRILL";
    case Tool::Charge: return "CHARGES";
    case Tool::Beacon: return "BEACON";
    case Tool::BigCharge: return "BIG CHARGE";
    case Tool::Scraper: return "SCRAPER";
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

bool Tools::placeCharge(const float position[3], bool big) {
    if (charges_.size() >= 16) return false;
    charges_.push_back({nextId_++, {position[0], position[1], position[2]}, -1.0, big});
    soundEvents_.push_back({SoundEvent::ChargePlaced, {position[0], position[1], position[2]}});
    return true;
}

void Tools::placeBeacon(Engine& engine, const float position[3], uint32_t direction) {
    EditRequest e;
    e.kind = EditRequest::Beacon;
    for (int i = 0; i < 3; ++i) e.centre[i] = position[i] / voxelSize_;
    e.radius = 3.0f;  // voxels: the post's reach, for the light and wake boxes
    e.direction = direction;
    engine.queueEdit(e);
    soundEvents_.push_back({SoundEvent::ChargePlaced, {position[0], position[1], position[2]}});
    ++beaconsPlaced_;
}

void Tools::scrapeAt(Engine& engine, const float position[3]) {
    EditRequest e;
    e.kind = EditRequest::Scrub;
    for (int i = 0; i < 3; ++i) e.centre[i] = position[i] / voxelSize_;
    e.radius = tuning_.scrapeRadius / voxelSize_;
    e.direction = 1;  // spores
    engine.queueEdit(e);
    soundEvents_.push_back({SoundEvent::Scrape, {position[0], position[1], position[2]}});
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
        } else if ((tool_ == Tool::Charge || tool_ == Tool::BigCharge) && pressed && distance <= tuning_.chargeReach) {
            const bool big = tool_ == Tool::BigCharge;
            float centre[3];
            surface(big ? -1.6f : -1.2f, centre);  // resting on the surface
            placeCharge(centre, big);
        } else if (tool_ == Tool::Scraper && (pressed || (held && now >= nextSwing_)) &&
                   distance <= tuning_.scrapeReach) {
            // Brush strokes across the face: each a little off the last.
            float centre[3];
            surface(0.2f, centre);
            const float jitter = tuning_.scrapeRadius * 0.5f;
            const double phase = now * 9.0;
            for (int i = 0; i < 3; ++i) {
                const float tangent = 1.0f - std::abs(pick.normal[i]);
                centre[i] += tangent * jitter * float(std::sin(phase + i * 2.1));
            }
            scrapeAt(engine, centre);
            nextSwing_ = now + tuning_.scrapeInterval;
        } else if (tool_ == Tool::Beacon && pressed && distance <= tuning_.beaconReach) {
            // The post stands on the face the crosshair is on, growing out of
            // it: up from a floor, down from a ceiling, sideways from a wall.
            float n[3] = {pick.normal[0], pick.normal[1], pick.normal[2]};
            int axis = 0;
            for (int i = 1; i < 3; ++i) {
                if (std::abs(n[i]) > std::abs(n[axis])) axis = i;
            }
            const uint32_t direction = uint32_t(axis * 2 + (n[axis] < 0.0f ? 1 : 0));
            float centre[3];
            surface(-0.5f, centre);  // the air voxel in front of the face
            placeBeacon(engine, centre, direction);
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
            e.radius = radiusOf(c) / vs;
            e.direction = 0;  // the whole crater in one edit
            if (c.big) {
                // Eight edits, one octant of the crater each, so the work
                // spreads over eight GPU workgroups (edit.comp).
                for (uint32_t part = 1; part <= 8; ++part) {
                    e.direction = part;
                    engine.queueEdit(e);
                }
            } else {
                engine.queueEdit(e);
            }
            soundEvents_.push_back({c.big ? SoundEvent::BigBlast : SoundEvent::Blast,
                                    {c.position[0], c.position[1], c.position[2]}});
            ++detonations_;
            const float chain = radiusOf(c) * tuning_.chainReach;
            charges_.erase(charges_.begin() + ptrdiff_t(i));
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
        v.big = c.big;
        views.push_back(v);
    }
    engine.setCharges(views, showCrosshair);
}
