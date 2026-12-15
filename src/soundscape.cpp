#include "soundscape.h"

#include <algorithm>
#include <cmath>

using audio::Bed;
using audio::Shot;

namespace {

constexpr float kSpeedOfSound = 343.0f;
constexpr uint32_t kEscaped = 255;
constexpr uint32_t kWater = 254;
constexpr float kAirAbsorbPerM = 0.0012f;  // about 0.005 dB a metre (mid frequencies)

float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// Share of the energy a surface sends back (1 - absorption): the same numbers
// as reflectanceOf() in shaders/audio_probe.comp.
float reflectance(uint32_t material) {
    switch (material) {
    case kWater: return 0.97f;
    case kEscaped: return 0.4f;  // nothing within reach: the sound goes off into more cave
    case 2: return 0.90f;        // basalt
    case 15: return 0.95f;       // granite
    case 3: return 0.75f;        // lava
    case 11: return 0.55f;       // moss
    case 10: return 0.90f;       // beacon
    case 16: case 17: case 18: case 19: case 20: case 21: case 22: return 0.95f;  // crystal
    case 23: return 0.55f;       // sand
    case 24: return 0.50f;       // mud
    case 25: return 0.70f;       // cocoon shell
    case 26: return 0.45f;       // spore fungus
    default: return 0.85f;       // rough rock, magma, vents
    }
}

float occlusion(float matterM, float halfM) {
    const float k = 1.0f + std::max(0.0f, matterM) / halfM;
    return 1.0f / (k * k);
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

void Soundscape::toLocal(const float w[3], const Listener& l, float out[3]) const {
    out[0] = dot3(w, l.right);
    out[1] = dot3(w, l.up);
    out[2] = dot3(w, l.forward);
}

Soundscape::Placement Soundscape::placeAt(const float pos[3], const Listener& l, float rockM, const AudioPath* path,
                                          bool closeSpread) const {
    const audio::Layout layout = mixer_.layout();
    Placement out;
    float rel[3] = {pos[0] - l.position[0], pos[1] - l.position[1], pos[2] - l.position[2]};
    const float d = std::sqrt(dot3(rel, rel));
    out.distance = d;
    float dir[3];
    toLocal(rel, l, dir);
    // Close sources spread over the speakers around you.
    const float spread = d < 0.3f ? 1.0f : (closeSpread ? std::clamp(1.0f - d / 3.0f, 0.0f, 1.0f) : 0.0f);
    const audio::Gains panD = audio::panGains(layout, dir, spread);
    // Straight through: the matter in between (in metres of rock) quietens it
    // and, by the mass law, takes the highs off first (cutoff falls as 1/mass).
    const float rock = std::max(0.0f, rockM);
    const float occl = occlusion(rock, tuning.rockHalfM);
    const float gD = occl / (1.0f + d / tuning.referenceM);
    float cutD = (300.0f + 17000.0f / (1.0f + rock / 0.05f)) / (1.0f + d / 40.0f);
    // Stereo has nothing behind you: a darker tone stands in for it.
    if (layout == audio::Layout::Stereo && d > 0.3f && dir[2] < -0.3f * d) cutD *= 0.75f;
    float energy[audio::kSpeakers];
    for (int c = 0; c < audio::kSpeakers; ++c) energy[c] = gD * gD * panD[c] * panD[c];
    float wsum = gD * gD, cut = cutD * gD * gD;
    out.visible = occl;
    out.delay = d / kSpeedOfSound;
    // Round through the air, from where that way reaches you.
    if (path && path->length > 0.0f && rock >= 0.2f) {
        const float len = path->length * voxelSize_;
        const int turns = std::max(1, path->turns);
        const float corner = tuning.cornerGain * std::pow(tuning.cornerLoss, float(turns - 1));
        const float legOccl = occlusion(path->legRock * voxelSize_, tuning.rockHalfM);
        const float gP = legOccl * corner / (1.0f + len / tuning.referenceM);
        const float cutP = (300.0f + 17000.0f * std::pow(tuning.cornerDull, float(turns))) / (1.0f + len / 40.0f);
        float arrive[3];
        toLocal(path->dir, l, arrive);
        const audio::Gains panP = audio::panGains(layout, arrive, 0.25f);
        for (int c = 0; c < audio::kSpeakers; ++c) energy[c] += gP * gP * panP[c] * panP[c];
        wsum += gP * gP;
        cut += cutP * gP * gP;
        out.visible = std::max(out.visible, legOccl * corner);
        if (gP > gD) out.delay = len / kSpeedOfSound;
    }
    for (int c = 0; c < audio::kSpeakers; ++c) out.gain[c] = std::sqrt(energy[c]);
    out.level = std::sqrt(wsum);
    out.cutoff = wsum > 1e-12f ? cut / wsum : cutD;
    return out;
}

audio::ShotParams Soundscape::place(Shot kind, const float pos[3], const Listener& l, float base, float rockM,
                                    const AudioPath* path) const {
    audio::ShotParams s;
    s.kind = kind;
    const Placement p = placeAt(pos, l, rockM, path, false);
    for (int c = 0; c < audio::kSpeakers; ++c) s.gain[c] = base * p.gain[c];
    s.cutoff = p.cutoff;
    // The reverb hears it even round a corner, if more faintly.
    s.send = base * (0.2f + 0.8f * p.visible) / (1.0f + p.distance / 12.0f) * 0.5f;
    s.delay = p.delay;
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
    const int kb = AudioView::kBounces;
    const int nr = int(view.rays.size());
    if (nr == 0 || int(view.bounces.size()) < nr * kb) return;
    const audio::Layout layout = mixer_.layout();
    const float vs = voxelSize_;

    // Each ray's energy, as a function of how far its sound has travelled:
    // after each surface it carries what that surface sent back; after the
    // last one it goes on losing the same share per average leg (or, if it
    // escaped, it fades into more cave).
    struct Decay {
        float L[AudioView::kBounces + 1];  // path length (m) at each surface
        float E[AudioView::kBounces + 1];  // energy arriving there
        int n = 0;
        float tailE = 0.0f, tailFrom = 0.0f, tailRefl = 0.4f, tailLeg = 60.0f;
    };
    std::vector<Decay> rays(static_cast<size_t>(nr));
    double legSum = 0.0, mossHits = 0.0, hits = 0.0;
    int legCount = 0, escapedFirst = 0;
    for (int r = 0; r < nr; ++r) {
        Decay& dc = rays[size_t(r)];
        float reflSum = 0.0f;
        int reflN = 0;
        float last = 0.0f;
        for (int k = 0; k < kb; ++k) {
            const AudioBounce& b = view.bounces[size_t(r * kb + k)];
            if (!b.used) break;
            dc.L[dc.n] = b.path * vs;
            dc.E[dc.n] = b.energy;
            ++dc.n;
            if (b.material == kEscaped) {
                if (k == 0) ++escapedFirst;
                dc.tailE = b.energy;
                dc.tailFrom = b.path * vs;
                dc.tailRefl = reflectance(kEscaped);
                dc.tailLeg = 60.0f;
                break;
            }
            const float leg = b.path * vs - last;
            last = b.path * vs;
            legSum += leg;
            ++legCount;
            reflSum += reflectance(b.material);
            ++reflN;
            hits += 1.0;
            if (b.material == 11) mossHits += 1.0;
            dc.tailE = b.energy * reflectance(b.material);
            dc.tailFrom = b.path * vs;
            dc.tailRefl = reflSum / float(reflN);
            dc.tailLeg = std::max(0.5f, last / float(reflN));
        }
        if (dc.n == 0) {
            dc.tailE = 1.0f;
            dc.tailFrom = 0.0f;
        }
    }
    // Energy still travelling after x metres, as a share of what left.
    auto energyAt = [&](float x) {
        double sum = 0.0;
        for (const Decay& dc : rays) {
            int k = 0;
            while (k < dc.n && dc.L[k] < x) ++k;
            float e;
            if (k < dc.n) {
                e = dc.E[k];
            } else {
                e = dc.tailE * std::pow(dc.tailRefl, std::max(0.0f, x - dc.tailFrom) / dc.tailLeg);
            }
            sum += double(e);
        }
        return float(sum / double(rays.size())) * std::exp(-kAirAbsorbPerM * x);
    };
    // The decay time from the slope between -5 and -25 dB (as T20 does).
    const float xMax = 7.0f * kSpeedOfSound;
    auto findLevel = [&](float level) {
        if (energyAt(xMax) > level) return xMax;
        float lo = 0.0f, hi = xMax;
        for (int i = 0; i < 22; ++i) {
            const float mid = 0.5f * (lo + hi);
            if (energyAt(mid) > level) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        return 0.5f * (lo + hi);
    };
    const float x5 = findLevel(std::pow(10.0f, -0.5f));
    const float x25 = findLevel(std::pow(10.0f, -2.5f));
    const float rt60 = std::clamp(3.0f * (x25 - x5) / kSpeedOfSound, 0.25f, 7.0f);
    const float mfp = legCount > 0 ? float(legSum / double(legCount)) : 25.0f;
    const float open = float(escapedFirst) / float(nr);
    const float moss = hits > 0.0 ? float(mossHits / hits) : 0.0f;

    audio::RoomParams target;
    target.rt60 = rt60;
    target.size = std::clamp(mfp, 1.5f, 25.0f);
    // Bigger spaces get a darker tail; moss soaks up the highs.
    target.damping = (9000.0f / (1.0f + mfp / 12.0f) + 1200.0f) * (1.0f - 0.5f * moss);
    target.wet = std::clamp(0.12f + 0.08f * rt60, 0.1f, 0.6f) * (1.0f - 0.5f * open);
    target.openness = open;

    // Echoes: every surface the listener can see that a ray reached,
    // arriving after the path there and straight back, from its direction.
    struct Echo {
        float delay;
        float amp;
        float dir[3];
    };
    std::vector<Echo> echoes;
    float late[audio::kSpeakers] = {};
    for (int i = 0; i < nr * kb; ++i) {
        const AudioBounce& b = view.bounces[size_t(i)];
        if (!b.used || b.material == kEscaped || b.back < 0.0f) continue;
        const float total = (b.path + b.back) * vs;
        const float e = b.energy * reflectance(b.material);
        Echo ec;
        ec.delay = total / kSpeedOfSound;
        ec.amp = e * 0.55f / (1.0f + total / 6.0f);
        toLocal(b.at, l, ec.dir);
        echoes.push_back(ec);
        // Where the late tail comes from: what comes back after a bounce or
        // more counts fully, first reflections half.
        const audio::Gains g = audio::panGains(layout, ec.dir, 0.0f);
        const float w = (i % kb == 0 ? 0.5f : 1.0f) * e;
        for (int c = 0; c < audio::kSpeakers; ++c) late[c] += w * g[c] * g[c];
    }
    std::sort(echoes.begin(), echoes.end(), [](const Echo& a, const Echo& b) { return a.amp > b.amp; });
    std::vector<Echo> chosen;
    for (const Echo& ec : echoes) {
        if (int(chosen.size()) >= audio::RoomParams::kTaps) break;
        bool near = false;
        for (Echo& c : chosen) {
            if (std::fabs(c.delay - ec.delay) < 0.0007f) {
                near = true;  // neighbouring rays on the same wall
                break;
            }
        }
        if (!near) chosen.push_back(ec);
    }
    std::sort(chosen.begin(), chosen.end(), [](const Echo& a, const Echo& b) { return a.delay < b.delay; });
    for (int k = 0; k < audio::RoomParams::kTaps; ++k) {
        if (k < int(chosen.size())) {
            target.tapDelay[k] = chosen[size_t(k)].delay;
            const audio::Gains g = audio::panGains(layout, chosen[size_t(k)].dir, 0.15f);
            for (int c = 0; c < audio::kSpeakers; ++c) target.tapGain[k][c] = chosen[size_t(k)].amp * g[c];
        } else {
            target.tapDelay[k] = 0.05f + 0.02f * float(k);
            target.tapGain[k] = audio::Gains{};
        }
    }
    const int nSpk = layout == audio::Layout::Surround51 ? audio::kSpeakers : 2;
    float lateSum = 0.0f;
    for (int c = 0; c < nSpk; ++c) lateSum += late[c];
    for (int c = 0; c < audio::kSpeakers; ++c) {
        const float dirShare = lateSum > 1e-9f ? late[c] / lateSum : 1.0f / float(nSpk);
        target.lateShare[c] = c < nSpk ? 0.6f * dirShare + 0.4f / float(nSpk) : 0.0f;
    }

    audio::RoomParams& room = params_.room;
    const float k = roomInit_ ? 1.0f - std::exp(-dt / 0.3f) : 1.0f;
    roomInit_ = true;
    room.rt60 += (target.rt60 - room.rt60) * k;
    room.size += (target.size - room.size) * k;
    room.damping += (target.damping - room.damping) * k;
    room.wet += (target.wet - room.wet) * k;
    room.openness += (target.openness - room.openness) * k;
    for (int c = 0; c < audio::kSpeakers; ++c) room.lateShare[c] += (target.lateShare[c] - room.lateShare[c]) * k;
    room.tapDelay = target.tapDelay;
    room.tapGain = target.tapGain;
}

void Soundscape::updateBeds(const AudioView& view, const Listener& l, Tools& tools, float dt) {
    const float vs = voxelSize_;
    // Bed index for each emitter channel (same order).
    static const Bed kChannelBed[AudioEmitter::kChannels] = {Bed::WaterFlow, Bed::WaterFall, Bed::Lava,
                                                             Bed::Boil,      Bed::Vent,      Bed::Fire};
    float eG[audio::kBeds][audio::kSpeakers] = {};
    float eS[audio::kBeds] = {}, cut[audio::kBeds] = {}, wsum[audio::kBeds] = {}, inten[audio::kBeds] = {};
    emitters_ = int(view.emitters.size());
    hidden_ = paths_ = turnSum_ = 0;
    for (const AudioEmitter& e : view.emitters) {
        if (e.rock >= 1.0f) {
            ++hidden_;
            if (e.path.length > 0.0f) {
                ++paths_;
                turnSum_ += e.path.turns;
            }
        }
        const float pos[3] = {e.position[0] * vs, e.position[1] * vs, e.position[2] * vs};
        const Placement p = placeAt(pos, l, e.rock * vs, &e.path, true);
        const float g = 1.0f / (1.0f + p.distance / tuning.referenceM);
        const float sendG = (0.15f + 0.85f * p.visible) / (1.0f + p.distance / 10.0f);
        for (int c = 0; c < AudioEmitter::kChannels; ++c) {
            if (e.amount[c] <= 0.0f) continue;
            const float loud = (1.0f - std::exp(-e.amount[c] / tuning.scale[c])) * tuning.level[c];
            const float a = loud * p.level;
            const int b = int(kChannelBed[c]);
            for (int s = 0; s < audio::kSpeakers; ++s) eG[b][s] += loud * loud * p.gain[s] * p.gain[s];
            eS[b] += loud * loud * sendG * sendG;
            cut[b] += p.cutoff * a * a;
            wsum[b] += a * a;
            inten[b] += loud * g;
        }
    }
    for (int b = 0; b < audio::kBeds; ++b) {
        if (Bed(b) == Bed::Drill) continue;
        audio::BedParams& bp = params_.beds[b];
        // Many sources add up, but a cave full of water should not deafen:
        // squash the total loudness of each bed toward 1.
        float sum = 0.0f;
        for (int s = 0; s < audio::kSpeakers; ++s) sum += eG[b][s];
        const float total = std::sqrt(sum);
        const float squash = total > 1e-6f ? (total / std::sqrt(1.0f + total * total)) / total : 1.0f;
        for (int s = 0; s < audio::kSpeakers; ++s) bp.gain[s] = std::sqrt(eG[b][s]) * squash;
        const float send = std::sqrt(eS[b]);
        bp.send = send / std::sqrt(1.0f + send * send) * 0.3f;
        bp.cutoff = wsum[b] > 1e-9f ? cut[b] / wsum[b] : 2000.0f;
        bp.intensity = std::clamp(inten[b], 0.0f, 1.0f);
    }
    // The drill is in the player's hands.
    biteLevel_ *= std::exp(-dt / 0.12f);
    audio::BedParams& drill = params_.beds[int(Bed::Drill)];
    drill.gain = audio::centredGains(mixer_.layout(), 0.45f);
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
            s.gain = audio::centredGains(mixer_.layout(), 0.5f);
            s.send = 0.05f;
            mixer_.trigger(s);
            break;
        }
        case Tools::SoundEvent::Blast: queue(Shot::Blast, ev.position, 2.2f, 1.0f, true); break;
        case Tools::SoundEvent::BigBlast: queue(Shot::Blast, ev.position, 3.2f, 2.2f, true); break;
        case Tools::SoundEvent::Scrape: mixer_.trigger(place(Shot::Scrape, ev.position, l, 0.55f, -1.0f)); break;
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
        s.gain = audio::centredGains(mixer_.layout(), 0.35f);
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
        const AudioPath* path = nullptr;
        for (const AudioQueryResult& q : view.queries) {
            if (q.id == p.id) {
                rock = q.rock * voxelSize_;
                path = &q.path;
            }
        }
        if (rock < 0.0f && ++p.frames < 6) {
            ++i;
            continue;
        }
        audio::ShotParams s = place(p.shot.kind, p.position, l, p.base * p.shot.size, rock, path);
        mixer_.trigger(s);
        if (p.deafens) {
            const Placement pl = placeAt(p.position, l, rock, path, false);
            const float amount = std::clamp((1.0f - pl.distance / tuning.deafenWithinM) * pl.visible, 0.0f, 1.0f);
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
