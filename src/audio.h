#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

// Procedural sound: every sound is synthesised, no sample files.
//
// AudioMixer renders stereo or 5.1 at a fixed rate from a small set of
// parameters the game thread sets once a frame (src/soundscape.cpp works them
// out from the world): continuous "beds" for each kind of flow, each with a
// gain per speaker, a low-pass cutoff (rock in the way muffles) and a reverb
// send; one-shot sounds (blasts, tools, drips); and the room the listener is
// in, which shapes the reverb (echoes from the walls the reverb rays found,
// from their directions; a decay time from how the rays' energy dies away).
//
// Thread safety: setParams and trigger may be called from the game thread
// while render runs on the audio thread.

struct SDL_AudioStream;

namespace audio {

// Speakers the mixer works with internally. Stereo uses the first two.
enum Speaker : int { FL = 0, FR, FC, SL, SR, kSpeakers };
using Gains = std::array<float, kSpeakers>;

enum class Layout : int { Stereo, Surround51 };
inline int channelsOf(Layout l) { return l == Layout::Surround51 ? 6 : 2; }
const char* layoutName(Layout l);

// Gains for a direction given in the listener's frame (x right, y up, z
// forward; any length): equal power. Stereo pans left/right as before; 5.1
// pans between the pair of speakers either side of the direction (front
// 30 degrees, centre, surround 110 degrees). spread 0..1 blends toward every
// speaker at once (close sources, sounds overhead).
Gains panGains(Layout layout, const float dir[3], float spread);
// A sound in the player's head or hands (drill, detonator, sonar).
Gains centredGains(Layout layout, float level);

enum class Bed : int {
    WaterFlow = 0,  // water moving over floors: burbling, small bubbles
    WaterFall,      // falling water: broadband rush
    Lava,           // moving lava: deep rumble, slow bubbles, crackle
    Boil,           // water boiling on lava: sizzle and hiss
    Vent,           // gas vents: steady hiss
    Fire,           // burning gas: roar and flutter
    Drill,          // the player's drill: motor, grinding when it bites
    Count
};
constexpr int kBeds = int(Bed::Count);

struct BedParams {
    Gains gain{};
    float cutoff = 20000.0f;  // Hz
    float send = 0.0f;        // to the reverb
    float intensity = 0.0f;   // 0..1, drives density (bubbles, crackles) and brightness
};

struct RoomParams {
    float rt60 = 1.0f;          // late reverb decay time, seconds
    float size = 6.0f;          // mean free path, metres: sets the reverb's delay lengths
    float damping = 6000.0f;    // Hz: high frequencies die faster above this
    float wet = 0.3f;           // late reverb level
    // Early reflections: the strongest echoes the reverb rays found, each
    // from its own direction.
    static constexpr int kTaps = 12;
    std::array<float, kTaps> tapDelay{};  // seconds
    std::array<Gains, kTaps> tapGain{};   // per speaker, linear
    // Where the late tail comes from: share of its energy per speaker (sums to 1).
    Gains lateShare{0.2f, 0.2f, 0.2f, 0.2f, 0.2f};
    float openness = 0.0f;      // 0 enclosed .. 1 open (little comes back)
};

struct MixParams {
    std::array<BedParams, kBeds> beds{};
    RoomParams room;
    float drillSpin = 0.0f;   // 0..1 motor speed target
    float ambience = 1.0f;    // level of the cave's own low drone
    float master = 0.7f;
};

enum class Shot : int {
    Blast,        // a charge: crack, boom, rumble, falling debris
    GasBlast,     // burning gas blowing out rock: a dull whump
    Pick,         // pickaxe on rock: metallic tink and crumble
    ChargePlace,  // a charge set down: thunk and click
    Detonator,    // the remote: click and two beeps
    Beep,         // a lit charge's fuse beep
    Drip,         // a water drop from the ceiling
    Creak,        // the rock settling: a low groan
    Sonar,        // sonar pulse ping
    Scrape,       // the scraper's wire brush across mossy rock
    Chitter,      // a grazer: a quick run of tiny clicks
    Nibble,       // a grazer biting moss: soft crunchy ticks
    Scurry,       // many small legs on rock
    Click,        // the stalker finding its way: a train of sharp clicks
    Screech,      // the stalker striking
    Crunch,       // the stalker taking a grazer: shell cracking, a squeal
};

struct ShotParams {
    Shot kind = Shot::Pick;
    Gains gain{0.5f, 0.5f, 0.0f, 0.0f, 0.0f};
    float cutoff = 20000.0f;
    float send = 0.3f;
    float delay = 0.0f;    // seconds before it starts (sound travels 343 m/s)
    float size = 1.0f;     // scales blasts
    float variant = 0.5f;  // 0..1, random per shot (pitch, timing)
};

class AudioMixer {
public:
    AudioMixer(float sampleRate, Layout layout);
    ~AudioMixer();
    AudioMixer(const AudioMixer&) = delete;
    AudioMixer& operator=(const AudioMixer&) = delete;

    float sampleRate() const { return rate_; }
    Layout layout() const { return layout_; }
    int channels() const { return channelsOf(layout_); }

    void setParams(const MixParams& p);
    void trigger(const ShotParams& s);
    // Ears ringing after a loud blast close by: 0..1, decays by itself.
    void deafen(float amount);

    // Renders frames of interleaved float samples: stereo (L, R) or 5.1
    // (FL, FR, FC, LFE, SL, SR, SDL's and WAV's order).
    void render(float* out, int frames);

    // Peak output of the last render calls (for tests), and resets it.
    float takePeak();

private:
    struct Impl;
    Impl* impl_;
    float rate_;
    Layout layout_;
    std::mutex mutex_;
    MixParams pending_;
    bool pendingSet_ = false;
    std::vector<ShotParams> pendingShots_;
    float pendingDeafen_ = 0.0f;
    std::atomic<float> peak_{0.0f};
};

// Channels the default playback device runs at (0 if there is no device).
// 6 or more: the speakers are set up for 5.1 (or 7.1).
int defaultDeviceChannels();

// Plays a mixer through the default SDL audio device. Does nothing (and
// stays silent) if no device can be opened.
class AudioOutput {
public:
    AudioOutput() = default;
    ~AudioOutput();
    bool open(AudioMixer& mixer);
    void close();
    void setMuted(bool muted) { muted_ = muted; }
    bool muted() const { return muted_; }
    bool isOpen() const { return stream_ != nullptr; }

private:
    static void callback(void* user, SDL_AudioStream* stream, int additional, int total);
    SDL_AudioStream* stream_ = nullptr;
    AudioMixer* mixer_ = nullptr;
    std::vector<float> buffer_;
    std::atomic<bool> muted_{false};
};

// Writes 16-bit PCM, stereo or 5.1 (for headless runs).
bool writeWav(const char* path, const std::vector<float>& interleaved, int sampleRate, int channels = 2);

}  // namespace audio
