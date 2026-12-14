#include "audio.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace audio {
namespace {

constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 2.0f * kPi;

struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed) : s(seed ? seed : 1u) {}
    uint32_t next() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
    float uniform() { return float(next() >> 8) * (1.0f / 16777216.0f); }  // 0..1
    float bipolar() { return uniform() * 2.0f - 1.0f; }                    // -1..1
    bool chance(float p) { return uniform() < p; }
};

float onePoleCoef(float fc, float rate) { return 1.0f - std::exp(-kTwoPi * std::min(fc, rate * 0.45f) / rate); }

struct OnePole {
    float y = 0.0f;
    float lp(float x, float a) { return y += a * (x - y); }
};

// Two cascaded one-pole low-passes (12 dB/oct): cheap muffling.
struct Muffle {
    OnePole a, b;
    float process(float x, float coef) { return b.lp(a.lp(x, coef), coef); }
};

// Topology-preserving state variable filter (Simper).
struct Svf {
    float ic1 = 0.0f, ic2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, k = 1.0f;
    float low = 0.0f, band = 0.0f, high = 0.0f;
    void set(float fc, float q, float rate) {
        const float g = std::tan(kPi * std::clamp(fc, 10.0f, rate * 0.45f) / rate);
        k = 1.0f / q;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void process(float x) {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        low = v2;
        band = v1;
        high = x - k * v1 - v2;
    }
};

struct Pink {
    float b0 = 0, b1 = 0, b2 = 0;
    float next(float w) {
        b0 = 0.99765f * b0 + w * 0.0990460f;
        b1 = 0.96300f * b1 + w * 0.2965164f;
        b2 = 0.57000f * b2 + w * 1.0526913f;
        return (b0 + b1 + b2 + w * 0.1848f) * 0.2f;
    }
};

struct Brown {
    float b = 0;
    float next(float w) {
        b = (b + 0.02f * w) / 1.02f;
        return b * 3.5f;
    }
};

// Smoothed random wobble: a new target every period, glided to.
struct Wander {
    float value = 0.5f, target = 0.5f, timer = 0.0f;
    float next(Rng& rng, float rate, float hz, float lo, float hi, float glide) {
        timer -= 1.0f / rate;
        if (timer <= 0.0f) {
            target = lo + (hi - lo) * rng.uniform();
            timer = (0.5f + rng.uniform()) / hz;
        }
        value += (target - value) * glide;
        return value;
    }
};

float softClip(float x) {
    x = std::clamp(x, -3.0f, 3.0f);
    return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
}

// A short decaying event inside a bed (a bubble, a lava blorp).
struct Grain {
    bool on = false;
    float t = 0, dur = 0, f0 = 0, phase = 0, amp = 0;
};

// ---------------------------------------------------------------------------
// Beds: continuous sounds whose loudness and density follow the world.

struct BedSynth {
    Rng rng{1};
    Svf f1, f2, f3;
    Pink pink;
    Brown brown;
    Wander wa, wb;
    Grain grains[16];
    float phase = 0, phase2 = 0, spin = 0, t = 0;
    float sputter = 1.0f;
};

float spawnGrain(Grain* grains, int n, Rng& rng, float dur, float f0, float amp) {
    for (int i = 0; i < n; ++i) {
        if (!grains[i].on) {
            grains[i] = {true, 0.0f, dur, f0, rng.uniform() * kTwoPi, amp};
            return 1.0f;
        }
    }
    return 0.0f;
}

}  // namespace

const char* layoutName(Layout l) { return l == Layout::Surround51 ? "5.1" : "stereo"; }

Gains panGains(Layout layout, const float dir[3], float spread) {
    Gains g{};
    float x = dir[0], y = dir[1], z = dir[2];
    const float len = std::sqrt(x * x + y * y + z * z);
    if (len < 1e-6f) {
        spread = 1.0f;
    } else {
        x /= len;
        y /= len;
        z /= len;
    }
    int n = 2;
    if (layout == Layout::Stereo) {
        // Equal power, never fully one-sided.
        const float p = std::clamp(x, -1.0f, 1.0f) * 0.85f;
        g[FL] = std::sqrt(0.5f * (1.0f - p));
        g[FR] = std::sqrt(0.5f * (1.0f + p));
    } else {
        n = kSpeakers;
        // No speakers above or below: sounds there spread out.
        spread = std::max(spread, 0.5f * std::fabs(y));
        // Azimuth clockwise from straight ahead, degrees.
        float az = std::atan2(x, z) * (180.0f / kPi);
        if (az < 0.0f) az += 360.0f;
        static const float kAngle[6] = {0.0f, 30.0f, 110.0f, 250.0f, 330.0f, 360.0f};
        static const int kSpk[6] = {FC, FR, SR, SL, FL, FC};
        int i = 0;
        while (i < 4 && az >= kAngle[i + 1]) ++i;
        const float f = std::clamp((az - kAngle[i]) / (kAngle[i + 1] - kAngle[i]), 0.0f, 1.0f);
        g[kSpk[i]] = std::cos(f * 0.5f * kPi);
        g[kSpk[i + 1]] += std::sin(f * 0.5f * kPi);
    }
    if (spread > 0.0f) {
        spread = std::min(spread, 1.0f);
        for (int c = 0; c < n; ++c) g[c] = std::sqrt((1.0f - spread) * g[c] * g[c] + spread / float(n));
    }
    return g;
}

Gains centredGains(Layout layout, float level) {
    Gains g{};
    if (layout == Layout::Stereo) {
        g[FL] = g[FR] = level;
    } else {
        // Same power as the stereo pair, anchored on the centre speaker.
        g[FC] = level;
        g[FL] = g[FR] = level * 0.7071f;
    }
    return g;
}

struct AudioMixer::Impl {
    float rate;
    float dt;
    Layout layout;
    int nSpk;  // speakers mixed: 2 (stereo) or 5 (5.1 without the LFE)
    MixParams target;   // latest from the game thread
    MixParams current;  // smoothed
    std::array<BedSynth, kBeds> beds;
    std::array<Muffle, kBeds> bedMuffle;
    std::array<float, kBeds> bedCoef{};
    BedSynth ambience;

    struct Voice {
        ShotParams p;
        bool on = false;
        int wait = 0;  // samples before it starts
        float t = 0;
        float phase = 0, phase2 = 0;
        Rng rng{7};
        Svf f1, f2;
        Brown brown;
        Muffle muffle;
        float coef = 1.0f;
        float clickTimer = 0;
    };
    std::vector<Voice> voices = std::vector<Voice>(48);

    // Reverb: early reflections from a tapped delay line, late tail from an
    // 8-line feedback delay network.
    static constexpr int kLines = 8;
    std::vector<float> erBuf;
    int erPos = 0;
    std::array<float, RoomParams::kTaps> tap{};  // current delays (samples)
    std::array<std::vector<float>, kLines> lines;
    std::array<int, kLines> linePos{};
    std::array<float, kLines> lineLen{};  // current (smoothed) delay, samples
    std::array<OnePole, kLines> lineDamp;
    float preDelay = 240.0f;

    // Ears ringing.
    float deaf = 0.0f;
    float whinePhase = 0.0f;
    std::array<Muffle, kSpeakers> masterMuffle;
    uint32_t seed = 12345u;
    // 5.1: the low-frequency channel, fed from everything below about 90 Hz.
    Svf lfeFilter;

    Impl(float r, Layout l) : rate(r), dt(1.0f / r), layout(l), nSpk(l == Layout::Surround51 ? kSpeakers : 2) {
        for (int i = 0; i < kBeds; ++i) beds[i].rng = Rng(0x9e3779b9u * uint32_t(i + 1));
        ambience.rng = Rng(424242u);
        erBuf.assign(size_t(rate * 0.6f), 0.0f);
        for (int i = 0; i < kLines; ++i) {
            lines[i].assign(size_t(rate * 0.25f), 0.0f);
            lineLen[i] = rate * 0.03f * (1.0f + 0.13f * float(i));
        }
        for (int i = 0; i < RoomParams::kTaps; ++i) tap[i] = rate * 0.01f * float(i + 1);
        lfeFilter.set(90.0f, 0.7f, rate);
    }

    float bedSample(int index, BedSynth& s, float intensity, float spinTarget);
    float shotSample(Voice& v);
    void renderBlock(float* out, int frames);
};

// One sample of a bed at the given intensity (0..1).
float AudioMixer::Impl::bedSample(int index, BedSynth& s, float I, float spinTarget) {
    Rng& rng = s.rng;
    const float w = rng.bipolar();
    s.t += dt;
    switch (Bed(index)) {
    case Bed::WaterFlow: {
        // Burbling: small bubbles that chirp upward (as real ones do), over a
        // soft band of noise.
        if (rng.chance((8.0f + 70.0f * I) * dt)) {
            spawnGrain(s.grains, 16, rng, 0.02f + 0.05f * rng.uniform(), 500.0f + 1900.0f * rng.uniform() * rng.uniform(),
                       0.3f + 0.7f * rng.uniform());
        }
        float bubbles = 0.0f;
        for (Grain& g : s.grains) {
            if (!g.on) continue;
            g.t += dt;
            const float f = g.f0 * (1.0f + 0.9f * g.t / g.dur);
            g.phase += kTwoPi * f * dt;
            bubbles += std::sin(g.phase) * g.amp * std::exp(-g.t / (g.dur * 0.3f));
            if (g.t > g.dur) g.on = false;
        }
        s.f1.process(w);
        const float wobble = s.wa.next(rng, rate, 3.0f, 0.4f, 1.0f, 0.0005f);
        return bubbles * 0.22f + s.f1.band * 0.25f * wobble;
    }
    case Bed::WaterFall: {
        const float body = s.pink.next(w) * 1.4f + s.brown.next(w) * 0.35f;
        s.f1.process(body);
        const float surge = s.wa.next(rng, rate, 1.2f, 0.65f, 1.0f, 0.0002f);
        return s.f1.low * surge;
    }
    case Bed::Lava: {
        // Deep rumble, slow viscous blorps, the odd crackle of cooling crust.
        s.f1.process(s.brown.next(w));
        const float rumble = s.f1.low * (0.75f + 0.25f * std::sin(kTwoPi * 0.31f * s.t));
        if (rng.chance((0.6f + 4.0f * I) * dt)) {
            spawnGrain(s.grains, 6, rng, 0.25f + 0.25f * rng.uniform(), 90.0f + 90.0f * rng.uniform(),
                       0.5f + 0.5f * rng.uniform());
        }
        float blorps = 0.0f;
        for (int i = 0; i < 6; ++i) {
            Grain& g = s.grains[i];
            if (!g.on) continue;
            g.t += dt;
            const float f = 38.0f + g.f0 * std::exp(-g.t / 0.08f);
            g.phase += kTwoPi * f * dt;
            const float env = (1.0f - std::exp(-g.t / 0.01f)) * std::exp(-g.t / (g.dur * 0.35f));
            blorps += std::sin(g.phase) * env * g.amp;
            if (g.t > g.dur) g.on = false;
        }
        const float click = rng.chance((3.0f + 25.0f * I) * dt) ? rng.bipolar() * 3.0f : 0.0f;
        s.f2.process(click);
        return rumble * 0.9f + blorps * 0.55f + s.f2.band * 0.25f;
    }
    case Bed::Boil: {
        // Sizzle: bright hiss that sputters, with little pops.
        s.f1.process(w);
        s.sputter += ((rng.chance(40.0f * dt) ? 0.25f + 0.75f * rng.uniform() : s.sputter) - s.sputter) * 0.01f;
        const float pop = rng.chance((10.0f + 60.0f * I) * dt) ? rng.bipolar() * 2.0f : 0.0f;
        s.f2.process(pop);
        return s.f1.high * 0.35f * s.sputter + s.f2.band * 0.3f;
    }
    case Bed::Vent: {
        s.f1.process(w);
        return s.f1.band * 0.45f * (0.85f + 0.15f * std::sin(kTwoPi * 0.23f * s.t));
    }
    case Bed::Fire: {
        // Roar: low turbulent noise with a fast flutter, and crackle.
        const float body = s.brown.next(w) * 0.7f + s.pink.next(w) * 0.6f;
        s.f1.process(body);
        const float flutter = s.wa.next(rng, rate, 14.0f, 0.35f, 1.0f, 0.004f);
        const float click = rng.chance((10.0f + 50.0f * I) * dt) ? rng.bipolar() * 2.5f : 0.0f;
        s.f2.process(click);
        return s.f1.low * flutter * 1.2f + s.f2.band * 0.2f;
    }
    case Bed::Drill: {
        // Motor spins up and down; grinding noise while it bites rock.
        const float up = spinTarget > s.spin ? 2.5f : 1.2f;  // per second
        s.spin += std::clamp(spinTarget - s.spin, -up * dt, up * dt);
        if (s.spin <= 0.001f && I <= 0.001f) return 0.0f;
        const float f = 55.0f + 75.0f * s.spin;
        s.phase += f * dt;
        s.phase -= std::floor(s.phase);
        s.phase2 += 2.02f * f * dt;
        s.phase2 -= std::floor(s.phase2);
        const float motor = (2.0f * s.phase - 1.0f) * 0.6f + (s.phase2 < 0.5f ? 0.25f : -0.25f);
        s.f1.process(motor);
        s.f2.process(w);
        const float chatter = 0.55f + 0.45f * std::sin(kTwoPi * 37.0f * s.t);
        return s.f1.low * s.spin * 0.55f + s.f2.band * I * chatter * 0.9f;
    }
    default: return 0.0f;
    }
}

float AudioMixer::Impl::shotSample(Voice& v) {
    const ShotParams& p = v.p;
    Rng& rng = v.rng;
    const float t = v.t;
    const float w = rng.bipolar();
    float out = 0.0f;
    switch (p.kind) {
    case Shot::Blast: {
        // Crack, then a falling boom, a long rumble and debris trickling down.
        const float size = p.size;
        const float crack = t < 0.008f ? w * (1.0f - t / 0.008f) * 1.6f : 0.0f;
        const float f = 28.0f + 75.0f * std::exp(-t / 0.11f);
        v.phase += kTwoPi * f * dt;
        const float boom = std::sin(v.phase) * (1.0f - std::exp(-t / 0.002f)) * std::exp(-t / (0.75f * size));
        v.f1.process(v.brown.next(w));
        const float rumble = v.f1.low * std::exp(-t / (1.7f * size)) * 1.4f;
        // Debris: clicks get sparser as it settles.
        const float density = 120.0f * std::exp(-t / 0.9f) * (t > 0.15f ? 1.0f : 0.0f);
        const float click = rng.chance(density * dt) ? rng.bipolar() * (0.3f + 0.7f * rng.uniform()) : 0.0f;
        v.f2.process(click);
        out = crack + boom * 1.1f + rumble + v.f2.band * 0.7f;
        break;
    }
    case Shot::GasBlast: {
        const float f = 24.0f + 48.0f * std::exp(-t / 0.09f);
        v.phase += kTwoPi * f * dt;
        const float whump = std::sin(v.phase) * (1.0f - std::exp(-t / 0.01f)) * std::exp(-t / 0.4f);
        v.f1.process(v.brown.next(w));
        out = (whump * 0.9f + v.f1.low * std::exp(-t / 0.45f) * 1.2f) * p.size;
        break;
    }
    case Shot::Pick: {
        // Metal on rock: a click, a few inharmonic partials, then crumble.
        const float base = 1900.0f * (0.85f + 0.3f * p.variant);
        const float ratios[4] = {1.0f, 1.47f, 2.09f, 2.76f};
        const float decays[4] = {0.09f, 0.06f, 0.04f, 0.025f};
        float ring = 0.0f;
        for (int i = 0; i < 4; ++i) {
            ring += std::sin(kTwoPi * base * ratios[i] * t + float(i)) * std::exp(-t / decays[i]) / float(i + 1);
        }
        const float click = t < 0.003f ? w * 1.2f : 0.0f;
        v.f1.process(w);
        const float crumble = t > 0.008f ? v.f1.band * std::exp(-(t - 0.008f) / 0.07f) * 1.2f : 0.0f;
        const float grit = rng.chance(300.0f * std::exp(-t / 0.08f) * dt) ? rng.bipolar() : 0.0f;
        out = ring * 0.45f + click + crumble + grit * 0.3f;
        break;
    }
    case Shot::ChargePlace: {
        const float f = 90.0f + 110.0f * std::exp(-t / 0.02f);
        v.phase += kTwoPi * f * dt;
        out = std::sin(v.phase) * std::exp(-t / 0.05f) * 0.8f;
        if (t > 0.09f && t < 0.095f) out += w * 0.6f;  // the clip snapping on
        break;
    }
    case Shot::Detonator: {
        if (t < 0.004f) out += w * 0.7f;
        const auto beep = [&](float start, float f) {
            const float u = t - start;
            if (u < 0.0f || u > 0.07f) return 0.0f;
            return std::sin(kTwoPi * f * u) * std::min(1.0f, u / 0.003f) * std::min(1.0f, (0.07f - u) / 0.01f) * 0.35f;
        };
        out += beep(0.08f, 1600.0f) + beep(0.2f, 2150.0f);
        break;
    }
    case Shot::Beep: {
        const float env = std::min(1.0f, t / 0.002f) * std::max(0.0f, 1.0f - t / 0.06f);
        out = (std::sin(kTwoPi * 2400.0f * t) + 0.3f * std::sin(kTwoPi * 7200.0f * t)) * env * 0.3f;
        break;
    }
    case Shot::Drip: {
        // A drop: a quick upward chirp (the bubble it traps), then a tiny plop.
        const float f0 = 1200.0f + 1400.0f * p.variant;
        const float f = f0 * (1.0f + 0.45f * std::min(1.0f, t / 0.03f));
        v.phase += kTwoPi * f * dt;
        out = std::sin(v.phase) * std::exp(-t / 0.022f) * 0.6f;
        if (t < 0.002f) out += w * 0.15f;
        break;
    }
    case Shot::Creak: {
        // The rock settling: a resonant groan sliding down, slow to swell.
        const float sweep = 300.0f * std::exp(-t / 1.2f) + 90.0f + 40.0f * p.variant;
        if (int(t * rate) % 32 == 0) v.f1.set(sweep, 9.0f, rate);
        const float grain = rng.chance(500.0f * dt) ? rng.bipolar() * 3.0f : w * 0.3f;
        v.f1.process(grain);
        const float env = std::min(1.0f, t / 0.5f) * std::exp(-std::max(0.0f, t - 0.5f) / 0.8f);
        v.phase += kTwoPi * (48.0f + 8.0f * p.variant) * dt;
        out = (v.f1.band * 0.5f + std::sin(v.phase) * 0.15f) * env;
        break;
    }
    case Shot::Sonar: {
        const float f = 1500.0f * (1.0f - 0.04f * std::min(1.0f, t / 0.6f));
        v.phase += kTwoPi * f * dt;
        out = std::sin(v.phase) * std::min(1.0f, t / 0.004f) * std::exp(-t / 0.22f) * 0.35f;
        break;
    }
    case Shot::Scrape: {
        // Bristles dragged over rock: a bright hiss that swells and fades
        // over the stroke, with grit catching.
        const float env = std::min(1.0f, t / 0.03f) * std::max(0.0f, 1.0f - t / 0.24f);
        v.f1.process(w);
        const float grit = rng.chance(500.0f * dt) ? rng.bipolar() : 0.0f;
        v.f2.process(grit);
        out = (v.f1.band * 1.1f + v.f2.band * 0.6f) * env * (0.8f + 0.2f * std::sin(kTwoPi * 31.0f * t));
        break;
    }
    case Shot::Chitter: {
        // A run of tiny resonant clicks, quickening.
        const float spacing = 0.028f + 0.02f * p.variant;
        const int n = 5 + int(p.variant * 4.0f);
        const float k = t / spacing;
        const int i = int(k);
        if (i < n) {
            const float u = (k - float(i)) * spacing;
            const float f = 3600.0f + 900.0f * p.variant + 300.0f * float(i & 1);
            out = std::sin(kTwoPi * f * u) * std::exp(-u / 0.0035f) * 0.45f;
        }
        break;
    }
    case Shot::Nibble: {
        // Three soft crunchy ticks.
        const float starts[3] = {0.0f, 0.07f + 0.02f * p.variant, 0.15f + 0.03f * p.variant};
        float e = 0.0f;
        for (float s0 : starts) {
            const float u = t - s0;
            if (u >= 0.0f && u < 0.05f) e += std::exp(-u / 0.009f);
        }
        v.f1.process(w);
        out = v.f1.band * e * 0.8f;
        break;
    }
    case Shot::Scurry: {
        // Legs on rock: light taps, dense at first, thinning out.
        const float density = 70.0f * std::exp(-t / 0.35f);
        const float tap = rng.chance(density * dt) ? rng.bipolar() * (0.4f + 0.6f * rng.uniform()) : 0.0f;
        v.f1.process(tap);
        out = v.f1.band * 0.9f;
        break;
    }
    case Shot::Click: {
        // A train of sharp clicks, a little uneven, ringing off the rock.
        const int n = 3 + int(p.variant * 4.0f);
        const float spacing = 0.085f + 0.05f * p.variant;
        const float k = t / spacing;
        const int i = int(k);
        if (i < n) {
            const float u = (k - float(i)) * spacing - 0.006f * float(i % 2);
            if (u >= 0.0f) {
                const float imp = u < 0.0006f ? w * 2.0f : 0.0f;
                out = imp + std::sin(kTwoPi * (1250.0f + 120.0f * float(i % 3)) * u) * std::exp(-u / 0.005f) * 0.9f;
            }
        }
        break;
    }
    case Shot::Screech: {
        // A harsh rising shriek, roughened, falling away hoarse.
        const float rise = std::min(1.0f, t / 0.25f);
        const float f = 700.0f + 1900.0f * rise - 900.0f * std::max(0.0f, t - 0.5f);
        v.phase += kTwoPi * f * dt;
        v.phase2 += kTwoPi * f * 1.51f * dt;
        const float rough = 0.6f + 0.4f * std::sin(kTwoPi * 73.0f * t + 3.0f * std::sin(kTwoPi * 11.0f * t));
        v.f1.process(w);
        const float env = std::min(1.0f, t / 0.02f) * std::exp(-std::max(0.0f, t - 0.35f) / 0.3f);
        out = (std::sin(v.phase) * 0.5f + std::sin(v.phase2) * 0.3f + v.f1.band * 0.6f) * rough * env * 1.1f;
        break;
    }
    case Shot::Crunch: {
        // Shell cracking: dense crackle over a dull thump, and a thin squeal.
        const float crackle = rng.chance(900.0f * std::exp(-t / 0.08f) * dt) ? rng.bipolar() * 1.4f : 0.0f;
        v.f1.process(crackle + w * 0.15f * std::exp(-t / 0.1f));
        v.phase += kTwoPi * (70.0f + 60.0f * std::exp(-t / 0.03f)) * dt;
        const float thump = std::sin(v.phase) * std::exp(-t / 0.07f);
        const float sq = t > 0.05f ? std::sin(kTwoPi * (3300.0f - 1500.0f * std::min(1.0f, t / 0.3f)) * t) *
                                         std::exp(-(t - 0.05f) / 0.12f) * 0.25f
                                   : 0.0f;
        out = v.f1.band * 1.1f + thump * 0.9f + sq;
        break;
    }
    }
    return out;
}

void AudioMixer::Impl::renderBlock(float* out, int frames) {
    // Glide parameters toward the targets once per block (about 30 ms).
    const float k = 1.0f - std::exp(-float(frames) * dt / 0.03f);
    const float kRoom = 1.0f - std::exp(-float(frames) * dt / 0.25f);
    auto glide = [](float& a, float b, float kk) { a += (b - a) * kk; };
    for (int i = 0; i < kBeds; ++i) {
        BedParams& c = current.beds[i];
        const BedParams& tg = target.beds[i];
        for (int ch = 0; ch < kSpeakers; ++ch) glide(c.gain[ch], tg.gain[ch], k);
        glide(c.cutoff, tg.cutoff, k);
        glide(c.send, tg.send, k);
        glide(c.intensity, tg.intensity, k);
        bedCoef[i] = onePoleCoef(c.cutoff, rate);
    }
    RoomParams& room = current.room;
    glide(room.rt60, target.room.rt60, kRoom);
    glide(room.size, target.room.size, kRoom);
    glide(room.damping, target.room.damping, kRoom);
    glide(room.wet, target.room.wet, kRoom);
    for (int i = 0; i < RoomParams::kTaps; ++i) {
        for (int ch = 0; ch < kSpeakers; ++ch) glide(room.tapGain[i][ch], target.room.tapGain[i][ch], kRoom);
        room.tapDelay[i] = target.room.tapDelay[i];
    }
    for (int ch = 0; ch < kSpeakers; ++ch) glide(room.lateShare[ch], target.room.lateShare[ch], kRoom);
    glide(current.ambience, target.ambience, k);
    glide(current.master, target.master, k);
    current.drillSpin = target.drillSpin;

    // Filters whose cutoff depends on intensity.
    for (int i = 0; i < kBeds; ++i) {
        BedSynth& s = beds[i];
        const float I = current.beds[i].intensity;
        switch (Bed(i)) {
        case Bed::WaterFlow: s.f1.set(900.0f + 600.0f * I, 0.8f, rate); break;
        case Bed::WaterFall: s.f1.set(1800.0f + 4500.0f * I, 0.6f, rate); break;
        case Bed::Lava: s.f1.set(140.0f + 60.0f * I, 0.7f, rate); s.f2.set(2800.0f, 3.0f, rate); break;
        case Bed::Boil: s.f1.set(2800.0f, 0.7f, rate); s.f2.set(1500.0f, 2.0f, rate); break;
        case Bed::Vent: s.f1.set(1400.0f, 0.6f, rate); break;
        case Bed::Fire: s.f1.set(450.0f + 700.0f * I, 0.6f, rate); s.f2.set(3200.0f, 2.0f, rate); break;
        case Bed::Drill: s.f1.set(700.0f + 1800.0f * s.spin, 0.8f, rate); s.f2.set(2300.0f, 1.3f, rate); break;
        default: break;
        }
    }
    ambience.f1.set(85.0f, 0.7f, rate);

    // Reverb: delay lengths from the room's mean free path, decay per line
    // from the RT60, damping from the surfaces.
    static const float kRatios[kLines] = {1.0f, 1.13f, 1.27f, 1.41f, 1.53f, 1.69f, 1.83f, 1.97f};
    std::array<float, kLines> lineTarget{}, lineGain{};
    const float base = std::clamp(room.size / 343.0f, 0.009f, 0.06f) * rate;
    for (int i = 0; i < kLines; ++i) {
        lineTarget[i] = std::min(base * kRatios[i], float(lines[i].size() - 4));
        lineGain[i] = std::pow(10.0f, -3.0f * (lineTarget[i] * dt) / std::max(0.1f, room.rt60));
    }
    const float dampCoef = onePoleCoef(room.damping, rate);
    float firstTap = 0.08f;
    for (int i = 0; i < RoomParams::kTaps; ++i) firstTap = std::min(firstTap, room.tapDelay[i]);
    const float preTarget = std::clamp(firstTap * rate, 0.004f * rate, 0.08f * rate);
    // Late tail per speaker: decorrelated mixes of the delay lines (stereo:
    // the even and the odd lines; 5.1: rows of an 8 x 8 Hadamard matrix),
    // weighted by where the tail comes from.
    std::array<float, kSpeakers> lateScale{};
    for (int c = 0; c < nSpk; ++c) {
        lateScale[c] = std::sqrt(std::max(0.0f, room.lateShare[c]) * (nSpk == 2 ? 2.0f : 1.0f));
    }
    const float ambienceShare = std::sqrt(2.0f / float(nSpk));

    const int erLen = int(erBuf.size());
    auto erRead = [&](float delay) {
        float pos = float(erPos) - delay;
        while (pos < 0.0f) pos += float(erLen);
        const int i0 = int(pos);
        const float f = pos - float(i0);
        return erBuf[i0 % erLen] * (1.0f - f) + erBuf[(i0 + 1) % erLen] * f;
    };

    for (int n = 0; n < frames; ++n) {
        float dry[kSpeakers] = {};
        float bus = 0.0f, lfe = 0.0f;
        for (int i = 0; i < kBeds; ++i) {
            const BedParams& c = current.beds[i];
            const bool drill = Bed(i) == Bed::Drill && (beds[i].spin > 0.001f || current.drillSpin > 0.0f);
            float level = c.send;
            for (int ch = 0; ch < nSpk; ++ch) level += c.gain[ch];
            const bool audible = drill || level > 1e-4f;
            if (!audible) continue;
            const float x = bedMuffle[i].process(bedSample(i, beds[i], c.intensity, current.drillSpin), bedCoef[i]);
            float power = 0.0f;
            for (int ch = 0; ch < nSpk; ++ch) {
                dry[ch] += x * c.gain[ch];
                power += c.gain[ch] * c.gain[ch];
            }
            bus += x * c.send;
            lfe += x * std::sqrt(power);
        }
        // The cave's own low drone: two beating sines and dark noise.
        {
            BedSynth& a = ambience;
            a.t += dt;
            a.f1.process(a.brown.next(a.rng.bipolar()));
            const float drone = std::sin(kTwoPi * 41.0f * a.t) + 0.7f * std::sin(kTwoPi * 41.55f * a.t + 1.0f) +
                                2.5f * a.f1.low;
            const float swell = 0.6f + 0.4f * std::sin(kTwoPi * 0.043f * a.t);
            const float x = drone * swell * 0.035f * current.ambience * (1.0f - 0.7f * deaf);
            for (int ch = 0; ch < nSpk; ++ch) dry[ch] += x * ambienceShare;
            bus += x * 0.6f;
            lfe += x * 1.41f;
        }
        for (Voice& v : voices) {
            if (!v.on) continue;
            if (v.wait > 0) {
                --v.wait;
                continue;
            }
            const float x = v.muffle.process(shotSample(v), v.coef);
            float power = 0.0f;
            for (int ch = 0; ch < nSpk; ++ch) {
                dry[ch] += x * v.p.gain[ch];
                power += v.p.gain[ch] * v.p.gain[ch];
            }
            bus += x * v.p.send;
            lfe += x * std::sqrt(power);
            v.t += dt;
            static const float kLength[] = {7.0f, 2.5f, 0.5f, 0.3f, 0.45f, 0.08f, 0.3f, 3.0f, 1.4f,
                                           0.26f, 0.32f, 0.26f, 0.8f, 0.9f, 1.3f, 0.7f};
            if (v.t > kLength[int(v.p.kind)] * (v.p.kind == Shot::Blast ? std::max(1.0f, v.p.size) : 1.0f)) {
                v.on = false;
            }
        }

        // Early reflections: the echoes the reverb rays found, each from its direction.
        erBuf[erPos] = bus;
        float er[kSpeakers] = {};
        for (int i = 0; i < RoomParams::kTaps; ++i) {
            tap[i] += std::clamp(room.tapDelay[i] * rate - tap[i], -0.05f, 0.05f);
            const Gains& g = room.tapGain[i];
            float any = 0.0f;
            for (int ch = 0; ch < nSpk; ++ch) any += g[ch];
            if (any < 1e-5f) continue;
            const float e = erRead(tap[i]);
            for (int ch = 0; ch < nSpk; ++ch) er[ch] += e * g[ch];
        }
        preDelay += std::clamp(preTarget - preDelay, -0.05f, 0.05f);
        const float late_in = erRead(preDelay);
        erPos = (erPos + 1) % erLen;

        // Late tail: feedback delay network with a Householder mix.
        float x[kLines];
        float sum = 0.0f;
        for (int i = 0; i < kLines; ++i) {
            lineLen[i] += std::clamp(lineTarget[i] - lineLen[i], -0.05f, 0.05f);
            const int len = int(lines[i].size());
            float pos = float(linePos[i]) - lineLen[i];
            while (pos < 0.0f) pos += float(len);
            const int i0 = int(pos);
            const float f = pos - float(i0);
            const float d = lines[i][i0 % len] * (1.0f - f) + lines[i][(i0 + 1) % len] * f;
            x[i] = lineDamp[i].lp(d, dampCoef) * lineGain[i];
            sum += x[i];
        }
        for (int i = 0; i < kLines; ++i) {
            const float y = x[i] - 0.25f * sum;
            lines[i][linePos[i]] = y + late_in * ((i & 1) ? 0.3f : -0.3f);
            linePos[i] = (linePos[i] + 1) % int(lines[i].size());
        }
        float spk[kSpeakers] = {};
        for (int ch = 0; ch < nSpk; ++ch) {
            float late = 0.0f;
            if (nSpk == 2) {
                for (int i = ch; i < kLines; i += 2) late += x[i];
            } else {
                const int row = ch + 1;
                for (int i = 0; i < kLines; ++i) {
                    const int b = row & i;
                    const bool odd = ((b ^ (b >> 1) ^ (b >> 2)) & 1) != 0;  // parity of three bits
                    late += odd ? -x[i] : x[i];
                }
            }
            spk[ch] = dry[ch] + er[ch] + late * lateScale[ch] * room.wet;
        }

        // Ears ringing: everything muffled and ducked, a high whine on top.
        deaf *= 1.0f - dt / 2.5f;
        if (deaf > 0.002f) {
            const float c = onePoleCoef(20000.0f * (1.0f - deaf) * (1.0f - deaf) + 350.0f, rate);
            for (int ch = 0; ch < nSpk; ++ch) spk[ch] = masterMuffle[ch].process(spk[ch], c) * (1.0f - 0.5f * deaf);
            lfe *= 1.0f - 0.5f * deaf;
            whinePhase += kTwoPi * 3900.0f * dt;
            if (whinePhase > kTwoPi) whinePhase -= kTwoPi;
            const float whine = std::sin(whinePhase) * 0.05f * deaf * std::sqrt(deaf);
            spk[FL] += whine;
            spk[FR] += whine;
        } else {
            for (int ch = 0; ch < nSpk; ++ch) masterMuffle[ch].a.y = masterMuffle[ch].b.y = spk[ch];
        }
        const float m = current.master;
        if (nSpk == 2) {
            out[2 * n] = softClip(spk[FL] * m);
            out[2 * n + 1] = softClip(spk[FR] * m);
        } else {
            lfeFilter.process(lfe);
            float* o = out + 6 * n;
            o[0] = softClip(spk[FL] * m);
            o[1] = softClip(spk[FR] * m);
            o[2] = softClip(spk[FC] * m);
            o[3] = softClip(lfeFilter.low * 0.5f * m);
            o[4] = softClip(spk[SL] * m);
            o[5] = softClip(spk[SR] * m);
        }
    }
}

AudioMixer::AudioMixer(float sampleRate, Layout layout)
    : impl_(new Impl(sampleRate, layout)), rate_(sampleRate), layout_(layout) {}
AudioMixer::~AudioMixer() { delete impl_; }

void AudioMixer::setParams(const MixParams& p) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_ = p;
    pendingSet_ = true;
}

void AudioMixer::trigger(const ShotParams& s) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (pendingShots_.size() < 64) pendingShots_.push_back(s);
}

void AudioMixer::deafen(float amount) {
    std::lock_guard<std::mutex> lock(mutex_);
    pendingDeafen_ = std::max(pendingDeafen_, amount);
}

float AudioMixer::takePeak() { return peak_.exchange(0.0f); }

void AudioMixer::render(float* out, int frames) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pendingSet_) {
            impl_->target = pending_;
            pendingSet_ = false;
        }
        for (const ShotParams& s : pendingShots_) {
            // Reuse a free voice, else the oldest.
            Impl::Voice* best = nullptr;
            for (Impl::Voice& v : impl_->voices) {
                if (!v.on) {
                    best = &v;
                    break;
                }
                if (!best || v.t > best->t) best = &v;
            }
            Impl::Voice& v = *best;
            v = Impl::Voice{};
            v.p = s;
            v.on = true;
            v.wait = int(s.delay * rate_);
            impl_->seed = impl_->seed * 1664525u + 1013904223u;
            v.rng = Rng(impl_->seed);
            v.coef = onePoleCoef(s.cutoff, rate_);
            if (s.kind == Shot::Blast) {
                v.f1.set(260.0f, 0.7f, rate_);
                v.f2.set(1800.0f + 1500.0f * s.variant, 1.5f, rate_);
            } else if (s.kind == Shot::GasBlast) {
                v.f1.set(380.0f, 0.7f, rate_);
            } else if (s.kind == Shot::Pick) {
                v.f1.set(1100.0f + 800.0f * s.variant, 1.0f, rate_);
            } else if (s.kind == Shot::Creak) {
                v.f1.set(300.0f, 9.0f, rate_);
            } else if (s.kind == Shot::Scrape) {
                v.f1.set(2600.0f + 1400.0f * s.variant, 0.9f, rate_);
                v.f2.set(5200.0f, 2.0f, rate_);
            } else if (s.kind == Shot::Nibble) {
                v.f1.set(1500.0f + 600.0f * s.variant, 1.4f, rate_);
            } else if (s.kind == Shot::Scurry) {
                v.f1.set(3800.0f + 1200.0f * s.variant, 1.8f, rate_);
            } else if (s.kind == Shot::Screech) {
                v.f1.set(2400.0f, 1.2f, rate_);
            } else if (s.kind == Shot::Crunch) {
                v.f1.set(2200.0f, 0.8f, rate_);
            }
        }
        pendingShots_.clear();
        impl_->deaf = std::max(impl_->deaf, pendingDeafen_);
        pendingDeafen_ = 0.0f;
    }
    float peak = 0.0f;
    const int ch = channels();
    for (int done = 0; done < frames;) {
        const int n = std::min(64, frames - done);
        impl_->renderBlock(out + ch * done, n);
        done += n;
    }
    for (int i = 0; i < ch * frames; ++i) peak = std::max(peak, std::fabs(out[i]));
    float prev = peak_.load();
    while (peak > prev && !peak_.compare_exchange_weak(prev, peak)) {
    }
}

// ---------------------------------------------------------------------------

int defaultDeviceChannels() {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return 0;
    SDL_AudioSpec spec{};
    int frames = 0;
    if (!SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &frames)) return 0;
    return spec.channels;
}

AudioOutput::~AudioOutput() { close(); }

bool AudioOutput::open(AudioMixer& mixer) {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        std::fprintf(stderr, "No sound: SDL audio failed to start: %s\n", SDL_GetError());
        return false;
    }
    mixer_ = &mixer;
    SDL_AudioSpec spec{SDL_AUDIO_F32, mixer.channels(), int(mixer.sampleRate())};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &AudioOutput::callback, this);
    if (!stream_) {
        std::fprintf(stderr, "No sound: could not open an audio device: %s\n", SDL_GetError());
        return false;
    }
    SDL_ResumeAudioStreamDevice(stream_);
    return true;
}

void AudioOutput::close() {
    if (stream_) {
        SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
    }
}

void AudioOutput::callback(void* user, SDL_AudioStream* stream, int additional, int /*total*/) {
    auto* self = static_cast<AudioOutput*>(user);
    const int ch = self->mixer_->channels();
    const int frames = additional / int(ch * sizeof(float));
    if (frames <= 0) return;
    self->buffer_.resize(size_t(frames) * size_t(ch));
    self->mixer_->render(self->buffer_.data(), frames);
    if (self->muted_) std::fill(self->buffer_.begin(), self->buffer_.end(), 0.0f);
    SDL_PutAudioStreamData(stream, self->buffer_.data(), frames * int(ch * sizeof(float)));
}

bool writeWav(const char* path, const std::vector<float>& interleaved, int sampleRate, int channels) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const uint32_t dataBytes = uint32_t(interleaved.size() * 2);
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    // More than two channels: WAVE_FORMAT_EXTENSIBLE with the 5.1 speaker
    // mask (FL FR FC LFE SL SR), so players route them right.
    const bool ext = channels > 2;
    const uint32_t fmtBytes = ext ? 40u : 16u;
    std::fwrite("RIFF", 1, 4, f);
    u32(20 + fmtBytes + dataBytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(fmtBytes);
    u16(ext ? 0xFFFEu : 1u);
    u16(uint16_t(channels));
    u32(uint32_t(sampleRate));
    u32(uint32_t(sampleRate) * uint32_t(channels) * 2u);
    u16(uint16_t(channels * 2));
    u16(16);
    if (ext) {
        u16(22);
        u16(16);
        u32(0x60Fu);
        // KSDATAFORMAT_SUBTYPE_PCM
        const uint8_t guid[16] = {0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                                  0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
        std::fwrite(guid, 1, 16, f);
    }
    std::fwrite("data", 1, 4, f);
    u32(dataBytes);
    std::vector<int16_t> pcm(interleaved.size());
    for (size_t i = 0; i < interleaved.size(); ++i) {
        pcm[i] = int16_t(std::lround(std::clamp(interleaved[i], -1.0f, 1.0f) * 32767.0f));
    }
    std::fwrite(pcm.data(), 2, pcm.size(), f);
    std::fclose(f);
    return true;
}

}  // namespace audio
