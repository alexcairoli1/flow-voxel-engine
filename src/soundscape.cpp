#include "soundscape.h"

#include <algorithm>
#include <cmath>

using audio::Bed;
using audio::Shot;

namespace {

constexpr float kSpeedOfSound = 343.0f;

float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// How much a surface reflects (1 - absorption), and how much it absorbs.
float absorption(uint32_t material, bool water) {
    if (water) return 0.03f;
    switch (material) {
    case 255: return 0.6f;  // nothing within reach: the sound goes off into more cave
    case 2: return 0.10f;   // basalt
    case 3: return 0.25f;   // lava
    case 5: return 0.15f;   // magma
    default: return 0.15f;  // rough rock, vents
    }
}

// Left/right gains for a direction: equal power, never fully one-sided.
void pan(float p, float& l, float& r) {
    p = std::clamp(p, -1.0f, 1.0f) * 0.85f;
    l = std::sqrt(0.5f * (1.0f - p));
    r = std::sqrt(0.5f * (1.0f + p));
}

}  // namespace

Soundscape::Soundscape(audio::AudioMixer& mixer, float voxelSize) : mixer_(mixer), voxelSize_(voxelSize) {
    // Same directions as shaders/audio_probe.comp (a Fibonacci sphere).
    const int n = 128;
    for (int i = 0; i < n; ++i) {
        const float k = float(i) + 0.5f;
        const float y = 1.0f - 2.0f * k / float(n);
        const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const float phi = k * 2.39996323f;
        rayDir_.push_back(std::cos(phi) * r);
        rayDir_.push_back(y);
        rayDir_.push_back(std::sin(phi) * r);
    }
}

audio::ShotParams Soundscape::place(Shot kind, const float pos[3], const Listener& l, float base, float rockM) const {
    audio::ShotParams s;
    s.kind = kind;
    float rel[3] = {pos[0] - l.position[0], pos[1] - l.position[1], pos[2] - l.position[2]};
    const float d = std::sqrt(dot3(rel, rel));
    float p = 0.0f;
    bool behind = false;
    if (d > 0.3f) {
        for (float& v : rel) v /= d;
        p = dot3(rel, l.right);
        behind = dot3(rel, l.forward) < -0.3f;
    }
    float gl, gr;
    pan(p, gl, gr);
    const float rock = std::max(0.0f, rockM);
    const float occl = 1.0f / ((1.0f + rock / tuning.rockHalfM) * (1.0f + rock / tuning.rockHalfM));
    const float g = base / (1.0f + d / tuning.referenceM);
    s.gainL = g * occl * gl;
    s.gainR = g * occl * gr;
    s.cutoff = (300.0f + 17000.0f * std::pow(occl, 0.6f) / (1.0f + d / 40.0f)) * (behind ? 0.75f : 1.0f);
    // The reverb hears it even round a corner, if more faintly.
    s.send = base * (0.2f + 0.8f * occl) / (1.0f + d / 12.0f) * 0.5f;
    s.delay = d / kSpeedOfSound;
    s.variant = const_cast<Soundscape*>(this)->rand01();
    return s;
}

void Soundscape::queue(Shot kind, const float pos[3], float base, float size, bool deafens) {
    Pending p{};
    p.id = nextQuery_++;
    p.shot.kind = kind;
    p.shot.size = size;
    for (int i = 0; i < 3; ++i) p.position[i] = pos[i];
    p.base = base;
    p.deafens = deafens;
    pending_.push_back(p);
}

void Soundscape::updateRoom(const AudioView& view, const Listener& l, float dt) {
    if (view.rays.empty()) return;
    const float vs = voxelSize_;
    double d2 = 0.0, d3 = 0.0, absorbArea = 0.0;
    int escaped = 0;
    struct Hit {
        float d;
        float gain;
    };
    std::vector<Hit> left, right;
    for (size_t i = 0; i < view.rays.size(); ++i) {
        const AudioRay& r = view.rays[i];
        const float d = std::max(0.3f, r.distance * vs);
        d2 += double(d) * d;
        d3 += double(d) * d * d;
        absorbArea += double(d) * d * absorption(r.material, r.water);
        if (r.material == 255) {
            ++escaped;
            continue;
        }
        const float* dir = &rayDir_[i * 3];
        const float side = dot3(dir, l.right);
        const float g = (1.0f - absorption(r.material, r.water)) * 0.55f / (1.0f + d / 3.0f);
        if (side > 0.2f) {
            right.push_back({d, g});
        } else if (side < -0.2f) {
            left.push_back({d, g});
        } else {
            left.push_back({d, g * 0.6f});
            right.push_back({d, g * 0.6f});
        }
    }
    const float n = float(view.rays.size());
    // Star-shaped room seen from the listener: volume and surface from the
    // ray lengths; mean free path 4V/S; Sabine decay time.
    const float mfp = float((4.0 / 3.0) * d3 / std::max(1e-6, d2));
    const float alpha = float(absorbArea / std::max(1e-6, d2));
    const float open = float(escaped) / n;
    // (Sabine's 0.161 V / S a, with V / S = mfp / 4, gives 0.04; caves
    // scatter more than smooth rooms, so a little shorter.)
    const float rt60 = std::clamp(0.03f * mfp / std::max(0.05f, alpha), 0.3f, 4.0f);
    audio::RoomParams target;
    target.rt60 = rt60;
    target.size = std::clamp(mfp, 1.5f, 25.0f);
    target.damping = 9000.0f / (1.0f + mfp / 12.0f) + 1200.0f;
    target.wet = std::clamp(0.12f + 0.1f * rt60, 0.1f, 0.6f) * (1.0f - 0.5f * open);
    target.openness = open;
    auto taps = [&](std::vector<Hit>& hits, std::array<float, audio::RoomParams::kTaps>& delay,
                    std::array<float, audio::RoomParams::kTaps>& gain) {
        std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.d < b.d; });
        // Skip near-duplicates (neighbouring rays on the same wall).
        int k = 0;
        float last = -1.0f;
        for (const Hit& h : hits) {
            if (k >= audio::RoomParams::kTaps) break;
            if (h.d - last < 0.25f) continue;
            delay[k] = 2.0f * h.d / kSpeedOfSound;
            gain[k] = h.gain;
            last = h.d;
            ++k;
        }
        for (; k < audio::RoomParams::kTaps; ++k) {
            delay[k] = 0.05f + 0.02f * float(k);
            gain[k] = 0.0f;
        }
    };
    taps(left, target.tapDelayL, target.tapGainL);
    taps(right, target.tapDelayR, target.tapGainR);

    audio::RoomParams& room = params_.room;
    const float k = roomInit_ ? 1.0f - std::exp(-dt / 0.3f) : 1.0f;
    roomInit_ = true;
    room.rt60 += (target.rt60 - room.rt60) * k;
    room.size += (target.size - room.size) * k;
    room.damping += (target.damping - room.damping) * k;
    room.wet += (target.wet - room.wet) * k;
    room.openness += (target.openness - room.openness) * k;
    room.tapDelayL = target.tapDelayL;
    room.tapDelayR = target.tapDelayR;
    room.tapGainL = target.tapGainL;
    room.tapGainR = target.tapGainR;
}

void Soundscape::updateBeds(const AudioView& view, const Listener& l, Tools& tools, float dt) {
    const float vs = voxelSize_;
    // Bed index for each emitter channel (same order).
    static const Bed kChannelBed[AudioEmitter::kChannels] = {Bed::WaterFlow, Bed::WaterFall, Bed::Lava,
                                                             Bed::Boil,      Bed::Vent,      Bed::Fire};
    float eL[audio::kBeds] = {}, eR[audio::kBeds] = {}, eS[audio::kBeds] = {}, cut[audio::kBeds] = {},
          wsum[audio::kBeds] = {}, inten[audio::kBeds] = {};
    emitters_ = int(view.emitters.size());
    for (const AudioEmitter& e : view.emitters) {
        float pos[3] = {e.position[0] * vs, e.position[1] * vs, e.position[2] * vs};
        float rel[3] = {pos[0] - l.position[0], pos[1] - l.position[1], pos[2] - l.position[2]};
        const float d = std::sqrt(dot3(rel, rel));
        float p = 0.0f;
        bool behind = false;
        if (d > 0.3f) {
            for (float& v : rel) v /= d;
            // Close sources spread over both ears.
            p = dot3(rel, l.right) * std::min(1.0f, d / 3.0f);
            behind = dot3(rel, l.forward) < -0.3f;
        }
        float gl, gr;
        pan(p, gl, gr);
        const float rock = e.rock * vs;
        const float occl = 1.0f / ((1.0f + rock / tuning.rockHalfM) * (1.0f + rock / tuning.rockHalfM));
        const float g = 1.0f / (1.0f + d / tuning.referenceM);
        const float cutoff = (300.0f + 17000.0f * std::pow(occl, 0.6f) / (1.0f + d / 40.0f)) * (behind ? 0.75f : 1.0f);
        const float sendG = (0.15f + 0.85f * occl) / (1.0f + d / 10.0f);
        for (int c = 0; c < AudioEmitter::kChannels; ++c) {
            if (e.amount[c] <= 0.0f) continue;
            const float loud = (1.0f - std::exp(-e.amount[c] / tuning.scale[c])) * tuning.level[c];
            const float a = loud * g * occl;
            const int b = int(kChannelBed[c]);
            eL[b] += a * a * gl * gl;
            eR[b] += a * a * gr * gr;
            eS[b] += loud * loud * sendG * sendG;
            cut[b] += cutoff * a * a;
            wsum[b] += a * a;
            inten[b] += loud * g;
        }
    }
    for (int b = 0; b < audio::kBeds; ++b) {
        if (Bed(b) == Bed::Drill) continue;
        audio::BedParams& bp = params_.beds[b];
        // Many sources add up, but a cave full of water should not deafen:
        // squash the total loudness of each bed toward 1.
        const float total = std::sqrt(eL[b] + eR[b]);
        const float squash = total > 1e-6f ? (total / std::sqrt(1.0f + total * total)) / total : 1.0f;
        bp.gainL = std::sqrt(eL[b]) * squash;
        bp.gainR = std::sqrt(eR[b]) * squash;
        const float send = std::sqrt(eS[b]);
        bp.send = send / std::sqrt(1.0f + send * send) * 0.3f;
        bp.cutoff = wsum[b] > 1e-9f ? cut[b] / wsum[b] : 2000.0f;
        bp.intensity = std::clamp(inten[b], 0.0f, 1.0f);
    }
    // The drill is in the player's hands.
    biteLevel_ *= std::exp(-dt / 0.12f);
    audio::BedParams& drill = params_.beds[int(Bed::Drill)];
    drill.gainL = drill.gainR = 0.45f;
    drill.cutoff = 16000.0f;
    drill.send = 0.15f;
    drill.intensity = std::min(1.0f, biteLevel_);
    params_.drillSpin = tools.drilling() ? 1.0f : 0.0f;
}

void Soundscape::update(Engine& engine, Tools& tools, const Listener& l, float dt, bool sonarPing) {
    const AudioView& view = engine.audio();
    if (view.valid) {
        updateRoom(view, l, dt);
        updateBeds(view, l, tools, dt);
    }

    // Tool use and charges.
    for (const Tools::SoundEvent& ev : tools.takeSoundEvents()) {
        switch (ev.kind) {
        case Tools::SoundEvent::Pick: mixer_.trigger(place(Shot::Pick, ev.position, l, 0.9f, -1.0f)); break;
        case Tools::SoundEvent::DrillBite: biteLevel_ = 1.0f; break;
        case Tools::SoundEvent::ChargePlaced:
            mixer_.trigger(place(Shot::ChargePlace, ev.position, l, 0.7f, -1.0f));
            break;
        case Tools::SoundEvent::Detonator: {
            audio::ShotParams s;
            s.kind = Shot::Detonator;
            s.gainL = s.gainR = 0.5f;
            s.send = 0.05f;
            mixer_.trigger(s);
            break;
        }
        case Tools::SoundEvent::Blast: queue(Shot::Blast, ev.position, 2.2f, 1.0f, true); break;
        }
    }
    // Burning gas that blew out rock (the first of them this tick).
    const FrameStats& stats = engine.stats();
    if (stats.gasBlasts > 0) {
        float pos[3] = {stats.firstGasBlast[0] * voxelSize_, stats.firstGasBlast[1] * voxelSize_,
                        stats.firstGasBlast[2] * voxelSize_};
        queue(Shot::GasBlast, pos, 1.4f, std::min(2.0f, 1.0f + 0.3f * float(stats.gasBlasts - 1)), false);
    }
    // Lit charges beep, faster than once a second.
    beepTimer_ -= dt;
    if (beepTimer_ <= 0.0f) {
        beepTimer_ = 0.24f;
        for (const auto& c : tools.litCharges()) mixer_.trigger(place(Shot::Beep, c.data(), l, 0.5f, -1.0f));
    }
    if (sonarPing) {
        audio::ShotParams s;
        s.kind = Shot::Sonar;
        s.gainL = s.gainR = 0.35f;
        s.send = 0.9f;
        mixer_.trigger(s);
    }

    // The cave itself: drops from the ceiling and, now and then, the rock
    // settling somewhere. Placed on surfaces the probe's rays found.
    if (view.valid && !view.rays.empty()) {
        auto surface = [&](bool upward, float maxM, float out[3]) {
            for (int tries = 0; tries < 8; ++tries) {
                const size_t i = size_t(rand01() * float(view.rays.size())) % view.rays.size();
                const AudioRay& r = view.rays[i];
                const float* dir = &rayDir_[i * 3];
                const float d = r.distance * voxelSize_;
                if (r.material == 255 || d > maxM || (upward && dir[1] < 0.35f)) continue;
                for (int k = 0; k < 3; ++k) out[k] = l.position[k] + dir[k] * d;
                return true;
            }
            return false;
        };
        dripTimer_ -= dt;
        if (dripTimer_ <= 0.0f) {
            dripTimer_ = tuning.dripEvery * (0.2f + 1.6f * rand01());
            float at[3];
            if (surface(true, 25.0f, at)) {
                audio::ShotParams s = place(Shot::Drip, at, l, 0.35f, 0.0f);
                s.send *= 0.6f;
                mixer_.trigger(s);
            }
        }
        creakTimer_ -= dt;
        if (creakTimer_ <= 0.0f) {
            creakTimer_ = tuning.creakEvery * (0.5f + rand01());
            float at[3];
            if (surface(false, 60.0f, at)) {
                audio::ShotParams s = place(Shot::Creak, at, l, 0.6f, 0.0f);
                s.cutoff = std::min(s.cutoff, 2500.0f);
                mixer_.trigger(s);
            }
        }
    }

    // One-shots waiting to know how much rock is in the way.
    for (size_t i = 0; i < pending_.size();) {
        Pending& p = pending_[i];
        float rock = -1.0f;
        for (const auto& [id, r] : view.queries) {
            if (id == p.id) rock = r * voxelSize_;
        }
        if (rock < 0.0f && ++p.frames < 6) {
            ++i;
            continue;
        }
        audio::ShotParams s = place(p.shot.kind, p.position, l, p.base * p.shot.size, rock);
        s.size = p.shot.size;
        mixer_.trigger(s);
        if (p.deafens) {
            float rel[3] = {p.position[0] - l.position[0], p.position[1] - l.position[1], p.position[2] - l.position[2]};
            const float d = std::sqrt(dot3(rel, rel));
            const float r = std::max(0.0f, rock);
            const float occl = 1.0f / ((1.0f + r / tuning.rockHalfM) * (1.0f + r / tuning.rockHalfM));
            const float amount = std::clamp((1.0f - d / tuning.deafenWithinM) * occl, 0.0f, 1.0f);
            if (amount > 0.05f) mixer_.deafen(amount);
        }
        pending_.erase(pending_.begin() + ptrdiff_t(i));
    }
    std::vector<AudioQuery> queries;
    for (const Pending& p : pending_) {
        if (queries.size() >= 16) break;
        AudioQuery q;
        q.id = p.id;
        for (int k = 0; k < 3; ++k) q.position[k] = p.position[k] / voxelSize_;
        queries.push_back(q);
    }
    engine.setAudioQueries(queries);

    mixer_.setParams(params_);
}
