#pragma once

#include "gpu.h"
#include "model_gpu.h"
#include "voxel_model.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

// Steps of starting up, reported to EngineConfig::onLoadProgress for the
// loading screen.
enum class LoadStep { Memory, Shaders, World };

struct EngineConfig {
    float voxelSize = 0.2f;   // metres per voxel
    // The GPU volume is a window onto an endless world (in x and z) that
    // follows the camera: extent is its size across, height the world's.
    float extent = 128.0f;    // window size in metres across (x and z)
    float height = 64.0f;     // window height in metres (y)
    // Which world the generator makes: 0 the endless caves (the window is
    // the world's full height), 1 the first map, the jungle sinkhole
    // (shaders/map_sinkhole.glsl), worldHeight metres tall: the window then
    // also moves up and down with the camera.
    int world = 0;
    float worldHeight = 0.0f;  // metres; 0: the window's height
    // The window's middle sits this far above the camera (in a taller world),
    // so a camera at the bottom of the hole still has the rim in the window.
    float windowLift = 0.0f;   // metres
    // A bounded map (the sinkhole) keeps the window still across, centred
    // here (metres), so the whole hole stays in it wherever the camera is.
    bool fixedAcross = false;
    float centreAcross[2] = {0.0f, 0.0f};  // world x, z
    // Chunks (32^3 voxels) generated per frame as the window moves; the
    // rest of a newly uncovered slab follows on the next frames.
    int streamChunksPerFrame = 10;
    uint32_t renderWidth = 1920;
    uint32_t renderHeight = 1080;
    std::string shaderDir;
    int lightIterations = 8;  // light propagation steps per frame while converging (kept even)
    // Total steps after a light change before propagation stops. Lava is
    // static, so once the light volume has converged it costs nothing.
    int lightConvergeSteps = 768;
    // Sources (springs, lava and gas vents) pause while more liquid bricks
    // than this are awake, so the flow cost stays bounded however long the
    // world runs. 0 disables sources.
    uint32_t springBrickBudget = 12000;
    // While flows change the light (lava moving, gas burning or drifting),
    // light propagation runs in a cube of this many light cells (4 voxels
    // each) around the camera, this many steps a frame (kept even).
    int lightWindowCells = 96;
    int lightWindowSteps = 4;
    // Plants grow, wither and burn in a box of this many light cells across
    // (x and z, full height) around the camera, once per flow tick times
    // plantSpeed (more for tests; 0 stops them).
    int plantWindowCells = 96;
    int plantSpeed = 1;
    float lightDecay = 0.996f;
    float exposure = 1.2f;
    // Called while the engine starts up and while generateWorld runs, on the
    // thread that called them: step, done, total. The loading screen draws a
    // frame from here, so the window never sits black. May be empty.
    std::function<void(LoadStep, int, int)> onLoadProgress;
};

// Every position the engine takes or gives is in world voxels (metres divided
// by the voxel size); the engine turns them into window positions itself.
struct CameraState {
    float position[3];  // voxel units
    float forward[3];
    float right[3];
    float up[3];
    float tanHalfFov;
    float aspect;
    bool lamp;
    // Radius in voxels inside which ~20 cm blocks are built from 3x3x3
    // eroded sub-voxels; beyond it the sub-cells are only shaded. 0 disables.
    float microRadius;
    // Sonar pulse: origin in voxel units, shell radius and maximum range in
    // voxels. radius <= 0 means no pulse. Past the range the reveal fades out.
    float sonarOrigin[3];
    float sonarRadius;
    float sonarRange;
    bool gasFog;  // draw gas as volumetric fog
    // The sonar wave shows caves, water, lava and gas behind the rock it
    // passes through (see march.comp, applySonarXray).
    bool sonarXray;
    // Horror lighting: lava glow kept local, darker shadows, dust in the
    // air that shows the lamp beams, drifting motes (see march.comp).
    bool horror;
    bool noDust = false, noMotes = false;  // leave parts of it out, for measuring
    // A/B testing: draw with march.comp's variant B (built with AB_B defined;
    // for now the march without traced shadows), to compare frame times.
    bool abVariantB = false;
    // Start camera rays where a low-res walk says nothing is nearer
    // (march_pre.comp). The image is the same either way; F6 toggles it.
    // Off by default: on the RTX 3070 it cost more than it saved.
    bool prepass = false;
    // Bounce light (shaders/bounce.glsl): a hierarchical irradiance cache
    // that carries lava, beacon and sky light across big caverns, bouncing
    // off the rock. F8 toggles it.
    bool bounce = true;
};

// A spot light with a shadow map: the helmet lamp, a vehicle headlight.
// World voxels; angles in radians from the axis.
struct SpotLight {
    float position[3];
    float direction[3];  // unit
    float colour[3];     // linear, brightness included
    float range;         // voxels
    float outerAngle;
    float innerAngle;
};

// GPU-side times for the last completed frame, in milliseconds.
struct FrameStats {
    double simMs = 0.0;   // liquids (water and lava), per tick
    double gasMs = 0.0;   // gases, per tick
    double lightMs = 0.0;
    double audioMs = 0.0;  // the sound probe (rays, bounces, paths round corners)
    double marchMs = 0.0;
    double bounceMs = 0.0;  // bounce light rays and pooling (part of lightMs)
    double gpuTotalMs = 0.0;
    double streamCpuMs = 0.0;
    // GPU ms of the steps of the last timed flow tick: edits (with the list
    // resets), liquid list, reset of the changed flags, liquid sim, gas list,
    // gas pass 0, gas pass 1.
    static constexpr int kFlowParts = 7;
    double flowParts[kFlowParts] = {};
    std::string streamParts;  // GPU ms of each streaming step this frame, e.g. "pack 0.20 fill 1.10"
  // CPU time recording the streaming (packing, compressing, queueing)
    double streamMs = 0.0;  // moving the window and generating new ground, this frame
    uint32_t activeBricks = 0;     // liquid bricks awake last tick
    uint32_t activeGasTiles = 0;   // gas tiles awake last tick
    uint32_t materialChanges = 0;  // bricks where lava moved, cooled or crusted last tick
    uint32_t fireTiles = 0;        // gas tiles with flame last tick
    uint32_t gasBlasts = 0;        // rock blasts asked for by burning gas last tick
    float firstGasBlast[4] = {};   // the first of them: centre and radius in voxels
    bool lightWindow = false;      // light updating around the camera
    int simTicks = 0;
    int lightStepsLeft = 0;  // 0 once the light volume has converged
    // Streaming: how often the window moved, chunks still to generate, and
    // what the world keeps of the places the player changed.
    uint32_t windowMoves = 0;
    uint32_t pendingChunks = 0;
    size_t storedChunks = 0;
    size_t storedBytes = 0;
    size_t mappedChunks = 0;  // chunks the sonar map holds outside the window
    uint32_t chunksSavedLastMove = 0;
};

// The sonar map view: an orbit camera around the player over what the
// sonar pulses found. Drawn instead of the normal view while open.
struct MapViewState {
    bool open = false;
    float yaw = 0.6f;        // radians, around the player
    float pitch = -0.7f;     // radians, negative looks down
    float distance = 300.0f; // voxels from the player
    float cutAbove = 30.0f;  // voxels above the player: higher cells are left out
};

// The voxels around the player or the vehicle, read back every frame (a frame
// or two late) for collision and movement on the CPU.
// The same kind of box, smaller, is read back round the cave creatures
// (Engine::setCreatureBoxes), so they can walk where the player is not.
struct Nearby {
    static constexpr int kSize[3] = {48, 40, 48};  // voxels (the player's box)
    bool valid = false;
    int origin[3] = {};  // world voxel of the box's first voxel
    int size[3] = {kSize[0], kSize[1], kSize[2]};
    std::vector<uint8_t> cells;  // x fastest: bits 0-5 material, 64 some water, 128 deep water
    // Out of the box reads as rock.
    uint8_t at(int x, int y, int z) const {
        x -= origin[0];
        y -= origin[1];
        z -= origin[2];
        if (!valid || x < 0 || y < 0 || z < 0 || x >= size[0] || y >= size[1] || z >= size[2]) return 1;
        return cells[(size_t(z) * size_t(size[1]) + size_t(y)) * size_t(size[0]) + size_t(x)];
    }
    // True if world voxel p lies inside the box, margin voxels clear of its sides.
    bool holds(const float p[3], float margin) const {
        if (!valid) return false;
        for (int k = 0; k < 3; ++k) {
            const float v = p[k] - float(origin[k]);
            if (v < margin || v > float(size[k]) - margin) return false;
        }
        return true;
    }
};

// What the plants pass tells the cave creatures (shaders/plants.comp):
// floor moss it looked at lately, and how much moss there is.
struct MossSample {
    int voxel[3];  // world voxel of a moss voxel with open air above it
};
struct EcologyFeed {
    bool valid = false;
    uint32_t written = 0;     // floor moss samples written so far (ever)
    uint32_t mossVisits = 0;  // moss voxels the growth ticks looked at (ever)
    std::vector<MossSample> fresh;  // samples written since the last read
    // Beacons near the camera this frame, world voxels (from the beacon list).
    std::vector<std::array<float, 3>> beacons;
};

// The drill vehicle, for drawing: where it stands and how its drill turns.
struct VehicleView {
    bool visible = false;
    float position[3] = {};  // world voxels, middle of the underside
    float yaw = 0.0f;        // radians, 0 faces +z
    float drillPitch = 0.0f; // radians, positive aims up
    float drillSpin = 0.0f;  // radians, the drill head's turn
    bool lights = true;
};


// A change to the terrain, carried out on the GPU at the start of the next
// flow tick. Positions and sizes are in voxels.
struct EditRequest {
    enum Kind : uint32_t { Dig = 0, Blast = 1, Bore = 3, Beacon = 4, Scrub = 5 };  // matches EDIT_* in common.glsl
    Kind kind = Dig;
    float centre[3] = {};
    float radius = 1.0f;
    // Share of the voxels inside the radius removed this time, 1..255 (255:
    // all). The drill takes small bites so it advances steadily.
    uint32_t chance = 255;
    // Beacon: the way the post grows from the centre voxel, 0..5 = +x -x +y
    // -y +z -z. Blast: which octant of a big blast this is (1..8; 0 whole).
    uint32_t direction = 2;
};

// A placed charge, for drawing and for watching whether fire reaches it.
struct ChargeView {
    int id = 0;
    float centre[3] = {};  // voxels
    float blink = 0.0f;    // brightness of its light, 0..1
    bool big = false;      // the big plastic charge (drawn as a block)
};

// The air in one gas cell (0..1 each), as read back a frame or two ago.
struct AirView {
    bool valid = false;  // false: the probe was outside the window
    float steam = 0.0f, toxic = 0.0f, explosive = 0.0f, flame = 0.0f;
    float spores = 0.0f;  // spore cloud (gas_sim.comp)
};

// How the player is breathing, for the screen (march.comp draws it): 0..1 each.
struct BreathView {
    float exposure = 0.0f;  // spores in the lungs: a yellow-green haze creeps in from the edges
    float health = 1.0f;    // below 1: the meter shows; low: the view darkens and pulses
    float down = 0.0f;      // choked: the view fades out
    float cough = 0.0f;     // a cough this moment: the view shakes and blurs a little
};

// What the centre of the screen looked at, a frame or two ago.
struct PickResult {
    bool valid = false;  // false: nothing solid along the ray
    uint32_t material = 0;
    float position[3] = {};  // voxels
    float normal[3] = {};
    float distance = 0.0f;  // voxels
};

// What the sound system needs from the world, read back every frame (a frame
// or two late). Positions and distances are in voxels.
// A way for sound round corners: from the listener along a reverb ray's
// path, then straight to the sound.
struct AudioPath {
    float length = 0.0f;   // voxels; 0: none found
    float dir[3] = {};     // the direction it arrives from
    int turns = 0;         // corners on the way
    float legRock = 0.0f;  // matter on the last straight leg, voxels of rock
};
struct AudioEmitter {
    // Channels, in order: water flowing sideways, water falling, lava
    // moving, water boiling, gas vents, explosive gas burning.
    static constexpr int kChannels = 6;
    float position[3] = {};
    float rock = 0.0f;  // matter on the straight line to the listener, in voxels of rock (mass law)
    float amount[kChannels] = {};
    AudioPath path;     // the way round through air, when rock is in the way
};
struct AudioRay {
    float distance = 0.0f;  // to the first surface; 300 (60 m at 20 cm) if none
    uint32_t material = 0;  // what it hit (255: nothing in reach)
    bool water = false;     // hit a water surface
};
// One surface a reverb ray bounced off (shaders/audio_probe.comp).
struct AudioBounce {
    bool used = false;
    float at[3] = {};       // relative to the listener, voxels
    float path = 0.0f;      // length of the ray's path to here, voxels
    float energy = 0.0f;    // arriving here (1 at the listener)
    uint32_t material = 0;  // 255: escaped (no surface; path ends), 254: water
    float back = -1.0f;     // straight distance back to the listener if open, else -1 (voxels)
};
struct AudioQuery {
    int id = 0;
    float position[3] = {};  // voxels
};
struct AudioQueryResult {
    int id = 0;
    float rock = 0.0f;  // matter on the straight line, voxels of rock
    AudioPath path;
};
struct AudioView {
    bool valid = false;
    float listener[3] = {};
    std::vector<AudioRay> rays;                   // fixed directions, see audio_probe.comp
    std::vector<AudioBounce> bounces;             // kBounces per ray, ray after ray
    std::vector<AudioEmitter> emitters;           // flows near the listener
    std::vector<AudioQueryResult> queries;
    static constexpr int kBounces = 4;
};

// Owns the voxel world on the GPU and records every compute pass:
// generation, occupancy, flow simulation (liquids and gases), light
// propagation and ray marching.
class Engine {
public:
    // Frames the CPU may record while the GPU still works on earlier ones.
    // Each slot has its own timestamps and readback; recordFrame and
    // collectStats take the slot, and the caller waits on that slot's fence.
    static constexpr uint32_t kFramesInFlight = 2;

    Engine(Gpu& gpu, const EngineConfig& config);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Centres the window on a world position (voxels). Call before
    // generateWorld; afterwards the window follows the camera by itself.
    void placeWindow(const float worldVoxel[3]);
    // Fills the whole window: generated, with the chunks the world keeps
    // (changed by the player or the flows) put back.
    void generateWorld();
    // Replaces EngineConfig::onLoadProgress (empty: no more reports).
    void setLoadProgress(std::function<void(LoadStep, int, int)> fn) { config_.onLoadProgress = std::move(fn); }
    // World voxel at the window's corner.
    const int* windowOrigin() const { return origin_; }
    const int* dims() const { return dims_; }

    // Saves the world (every changed chunk, the window's place, and extra
    // bytes for the game, such as the player) and loads it back; loading
    // regenerates the window. False with a message on failure.
    bool saveWorld(const std::string& path, const std::vector<uint8_t>& extra, std::string& error);
    bool loadWorld(const std::string& path, std::vector<uint8_t>& extra, std::string& error);
    void resizeOutput(uint32_t width, uint32_t height);

    // Records one frame. Leaves the output image in TRANSFER_SRC layout.
    void recordFrame(VkCommandBuffer cmd, uint32_t slot, const CameraState& camera, float timeSeconds, int simTicks);
    // Call after the fence of the frame last recorded in this slot has signalled.
    void collectStats(uint32_t slot);

    const FrameStats& stats() const { return stats_; }
    const GpuImage& output() const { return output_; }
    int dimX() const { return dims_[0]; }
    int dimY() const { return dims_[1]; }
    int worldHeight() const { return worldH_; }  // voxels
    int dimZ() const { return dims_[2]; }
    uint64_t voxelCount() const { return uint64_t(dims_[0]) * dims_[1] * dims_[2]; }
    uint64_t gpuBytes() const;
    float voxelSize() const { return config_.voxelSize; }
    void setLightIterations(int n) { config_.lightIterations = n & ~1; }
    // Re-runs light propagation, e.g. after terrain edits.
    void invalidateLight() { lightStepsLeft_ = config_.lightConvergeSteps; }

    void saveScreenshot(const std::string& path);

    // Sources (springs and vents) in the generated world, one entry per
    // outlet: material id (see common.glsl) and centre in voxels. Slow: reads
    // the whole material volume back. For finding test views.
    struct Source {
        uint32_t material;
        int voxel[3];
    };
    std::vector<Source> findSources();

    // How much water the world holds and how much of it stands in pools.
    // Slow: reads the material and water volumes back. For tests.
    struct WaterStats {
        double units = 0;          // sum of water amounts (255 = one full cell)
        uint64_t wetCells = 0;     // cells holding any water
        uint64_t poolCells = 0;    // nearly full cells resting on rock or on pooled water
        double poolUnits = 0;      // water in those cells
        // Biggest pools by 8 m column, largest first: how much pooled water
        // the column holds and where its centre is, in voxels.
        struct Pool {
            double sum[3] = {0, 0, 0};  // centre (weighted sum while counting)
            double units = 0;
            int surface[3] = {0, -1, 0};  // highest pooled cell with open air above, in voxels (y -1: none)
        };
        std::vector<Pool> pools;
    };
    WaterStats waterStats();
    // Voxels of each material id in the window. Slow (reads the volume back). For tests.
    // Voxels of each material in the window (slow: reads it all back). With
    // where, also the world voxels (as metres) of material find, every Nth;
    // with volume, every voxel in window order (x fastest).
    std::array<uint64_t, 64> materialCounts(int find = -1, std::vector<std::array<float, 3>>* where = nullptr,
                                            std::vector<uint8_t>* volume = nullptr);

    // Terrain edits for the next flow tick (at most 64 a tick; more wait).
    void queueEdit(const EditRequest& edit);
    // Charges to draw from the next frame on (at most 16), and whether to
    // draw the crosshair. Each frame also reads back how much fire is in the
    // gas cell of each charge; see chargeFire().
    void setCharges(const std::vector<ChargeView>& charges, bool crosshair);
    const PickResult& pick() const { return pick_; }
    // Flame (0..1) in each charge's gas cell, by charge id, as of the frame
    // last collected.
    const std::vector<std::pair<int, float>>& chargeFire() const { return chargeFire_; }

    // Points to measure the rock between them and the listener (at most 16),
    // for one-shot sounds. Results come back in audio().queries.
    void setAudioQueries(const std::vector<AudioQuery>& queries);
    const AudioView& audio() const { return audio_; }

    // The sonar map: pulses (CameraState sonar*) fill it as they sweep out,
    // through rock; it travels with the world like kept chunks and is saved.
    void setMapView(const MapViewState& view) { mapView_ = view; }

    // Where to read the voxels for collision from (world voxels, the box's
    // middle), and what was read.
    void setNearbyCentre(const float worldVoxel[3]) {
        for (int i = 0; i < 3; ++i) nearbyCentre_[i] = worldVoxel[i];
    }
    const Nearby& nearby() const { return nearby_; }
    // Boxes of voxels round the cave creatures (at most kCreatureBoxes, each
    // kCreatureBox voxels, centred on world voxels), read back like nearby().
    static constexpr int kCreatureBoxes = 16;
    static constexpr int kCreatureBox[3] = {32, 24, 32};
    void setCreatureBoxes(const std::vector<std::array<float, 3>>& centres) { creatureCentres_ = centres; }
    const std::vector<Nearby>& creatureBoxes() const { return creatureBoxes_; }
    // Moss the plants pass found and the beacons near the camera, as of the
    // frame last collected.
    const EcologyFeed& ecologyFeed() const { return ecoFeed_; }
    void setVehicle(const VehicleView& v) { vehicle_ = v; }
    // Voxel models: addModel uploads one (palette and voxels) and returns its
    // id, or -1 with a message when there is no room (16 models, 4 MB of
    // voxels, 512 parts on screen). Instances are drawn from the next frame
    // on (at most 32; more are left out).
    int addModel(const VoxelModel& model, std::string& error);
    void setModelInstances(const std::vector<ModelInstanceView>& instances) { modelInstances_ = instances; }
    int modelCount() const { return modelGpu_.modelCount(); }
    // Drops every model (ids start again from 0).
    void clearModels() { modelGpu_.clear(); }

    // Where to read the air from (world voxels: the player's head), and what
    // was read, and how the player breathes (drawn on the screen).
    void setAirProbe(const float worldVoxel[3]) {
        for (int i = 0; i < 3; ++i) airProbe_[i] = worldVoxel[i];
    }
    const AirView& air() const { return air_; }
    void setBreath(const BreathView& b) { breath_ = b; }

    // Up to three spot lights for the next frames (more are ignored).
    void setSpots(const std::vector<SpotLight>& spots) { spots_ = spots; }

    // Stats text drawn in the top-left corner. Empty hides the overlay.
    void setOverlayText(const std::vector<std::string>& lines);

private:
    enum Pass {
        CaveGen,
        OccBrick,
        OccCoarse,
        LightInit,
        LightPropagate,
        LiquidList,
        LiquidSim,
        GasList,
        GasSim,
        Edit,
        March,
        Overlay,
        AudioProbe,
        ChunkIO,
        SonarScan,
        MapView,
        GasSeed,
        NearbyCopy,
        SpotShadow,
        Plants,
        BeaconList,
        MarchB,
        SunShadow,
        OccNear,
        MarchPre,
        Sand,
        BounceTrace,
        BounceReduce,
        PassCount
    };

    static constexpr uint32_t kOverlayLines = 7;
    static constexpr uint32_t kOverlayLineLength = 96;

    struct PushConstants {
        float camPos[4];
        float camFwd[4];
        float camRight[4];
        float camUp[4];
        int32_t dims[4];
        float params[4];
        uint32_t misc[4];
        float sonar[4];
    };
    static_assert(sizeof(PushConstants) == 128, "keep push constants within the guaranteed 128 bytes");

    void createResources();
    void createPipelines();
    void writeDescriptors();
    void dispatch(VkCommandBuffer cmd, Pass pass, PushConstants& pc, uint32_t x, uint32_t y, uint32_t z);
    // stampQuery: first query of this frame's slot to timestamp the liquid
    // and gas halves of this tick, or UINT32_MAX for none.
    // firstTick: carry out the queued player edits in this tick. lastTick:
    // read back this tick's gas blast count into the slot.
    void recordFlowTick(VkCommandBuffer cmd, PushConstants& pc, uint32_t stampQuery, uint32_t slot, bool firstTick,
                        bool lastTick);
    void recordAudioProbe(VkCommandBuffer cmd, PushConstants& pc, const CameraState& camera, uint32_t slot);
    void readAudio(uint32_t slot);
    void readEcology(uint32_t slot);
    void recordBounce(VkCommandBuffer cmd, const PushConstants& pc);
    void recordLight(VkCommandBuffer cmd, PushConstants& pc, const CameraState& camera);
    PushConstants basePush(float timeSeconds) const;

    // --- Streaming -----------------------------------------------------------
    // A box of chunks in world coarse cells (32 voxels).
    struct ChunkBox {
        int cell[3];
        int size[3];
    };
    struct LightJob {
        int voxel[3];  // world voxel of the first light cell
        int size[3];   // light cells
        int stepsLeft;
    };
    // Grows `into` to cover `job` when the two are boxes side by side on
    // one slab; false (nothing changed) otherwise.
    static bool mergeLightJob(LightJob& into, const LightJob& job);
    void writeWindowUbo(VkCommandBuffer cmd);
    // Moves the window one chunk toward the camera if it has drifted from
    // the middle: packs the changed chunks leaving it, then fills the strip
    // coming in with rock and queues its generation. Returns true if it moved.
    bool streamWindow(VkCommandBuffer cmd, uint32_t slot, const float cameraWorld[3]);  // true if it moved
    // Generates queued boxes, up to the per-frame budget (all of them when
    // all is set). Stored chunks go through the slot's upload area.
    void generatePending(VkCommandBuffer cmd, uint32_t slot, bool all);
    void fillRock(VkCommandBuffer cmd, const int voxel[3], const int size[3]);
    // Packs the changed chunks of a window box into the slot's pack area.
    void recordPack(VkCommandBuffer cmd, uint32_t slot, const int voxel[3], const int size[3]);
    // Stores what the slot's last pack found.
    void collectPack(uint32_t slot);
    VkDeviceSize packAreaWords() const;
    VkDeviceSize uploadAreaWords() const;
    VkDeviceSize slotAreaBase(uint32_t slot) const;
    static uint64_t chunkKey(int x, int y, int z);
    int physical(int logical, int axis, int scale) const;  // window cell -> stored cell
    void updateStreamStats();
    Gpu& gpu_;
    EngineConfig config_;
    int dims_[3]{};
    uint32_t brickCount_ = 0;
    uint32_t gasTileCount_ = 0;
    int lightWindowFrames_ = 0;  // frames left to run the light window
    float plantCentre_[3] = {0, 0, 0};  // camera in window voxels, for the plant box
    uint32_t parity_ = 0;
    uint32_t frameIndex_ = 0;
public:
    static std::string describeCheckpoint(uint32_t tag);
private:
    uint32_t tickIndex_ = 0;
    int lastTicks_[kFramesInFlight]{};
    bool timestampsValid_[kFramesInFlight]{};
    // Finer timestamps inside the streaming work, to split a slow move.
    static constexpr uint32_t kDetailStamps = 16;
    VkQueryPool detailPool_ = VK_NULL_HANDLE;
    // Timestamps between the steps of the frame's last flow tick.
    static constexpr uint32_t kFlowStamps = FrameStats::kFlowParts + 1;
    VkQueryPool flowPool_ = VK_NULL_HANDLE;
    bool flowStamped_[kFramesInFlight]{};
    uint32_t detailSlot_ = 0;
    bool detailOn_ = false;  // only inside recordFrame's streaming step
    uint32_t detailCount_[kFramesInFlight]{};
    const char* detailLabel_[kFramesInFlight][kDetailStamps]{};
    void stampDetail(VkCommandBuffer cmd, const char* label);
    int lightStepsLeft_ = 0;

    GpuImage material_, waterA_, waterB_, brickOcc_, coarseOcc_;
    GpuImage lightA_, lightB_, lightInit_, output_;
    GpuImage gasA_, gasB_, gasEmit_, spore_;
    GpuBuffer audioGrid_, audioProbe_;
    GpuBuffer windowUbo_, chunkIo_, dirty_;
    int origin_[3] = {0, 0, 0};  // world voxel of window (0, 0, 0); multiples of 32
    int worldH_ = 0;             // world height in voxels (>= dims_[1]; more: the window moves in y too)
    int ring_[3] = {0, 0, 0};    // where window (0, 0, 0) is stored in the images
    int slotOrigin_[kFramesInFlight][3] = {};  // origin_ of the frame recorded in each slot
    bool packPending_[kFramesInFlight]{};
    int packOrigin_[kFramesInFlight][3] = {};
    uint32_t packCapacity_ = 0;    // chunks per pack area (one slab of the window)
    uint32_t uploadCapacity_ = 0;  // chunks per upload area
    std::deque<ChunkBox> pending_;
    std::vector<LightJob> lightJobs_;
    // Chunks that differ from the generator, compressed: world chunk -> bytes.
    std::unordered_map<uint64_t, std::vector<uint8_t>> store_;
    // Sonar map of chunks outside the window (8^3 cells each, compressed).
    std::unordered_map<uint64_t, std::vector<uint8_t>> mapStore_;
    GpuImage sonarMap_;
    GpuImage sunShadow_;   // r32f, the sun's shadow map over the sinkhole (shaders/sun.glsl)
    GpuImage brickNear_;   // r8ui per brick: it or a neighbour holds something (march prepass)
    GpuImage marchStart_;  // r32f per prepass block corner: where camera rays may start
    // Bounce light cache (shaders/bounce.glsl): rgba16f, 80 cm, 1.6, 3.2 and 6.4 m nodes.
    GpuImage bounce_[4];
    GpuImage spotShadow_;  // r32f, one SPOT_SHADOW_RES square per spot light, stacked in y
    GpuImage soundField_;  // r32f on the light grid: how far sound travels to the listener (audio_probe.comp)
    GpuBuffer nearbyBuffer_;
    float nearbyCentre_[3] = {};
    int nearbyOrigin_[kFramesInFlight][3] = {};
    bool nearbyRecorded_[kFramesInFlight]{};
    Nearby nearby_;
    std::vector<std::array<float, 3>> creatureCentres_;
    std::vector<std::array<int, 3>> creatureOrigins_[kFramesInFlight];
    std::vector<Nearby> creatureBoxes_;
    EcologyFeed ecoFeed_;
    uint32_t ecoRead_ = 0;  // moss samples already handed out
    int beaconOrigin_[kFramesInFlight][3] = {};
    bool beaconsRecorded_[kFramesInFlight]{};
    VehicleView vehicle_;
    // Voxel models (binding 30, shaders/models.glsl).
    ModelGpu modelGpu_;
    std::vector<ModelInstanceView> modelInstances_;
    std::vector<SpotLight> spots_;
    MapViewState mapView_;
    float scanRadius_ = 0.0f;  // how far the current pulse has mapped (voxels)
    float scanOrigin_[3] = {}; // its origin, world voxels
    size_t storeBytes_ = 0;
    uint32_t windowMoves_ = 0;
    uint32_t lastPackCount_ = 0;
    std::vector<AudioQuery> audioQueries_;
    std::vector<int> probedAudio_[kFramesInFlight];
    bool probeRecorded_[kFramesInFlight]{};
    AudioView audio_;
    GpuBuffer changed_, activeList_, gasChanged_, gasActiveList_, readback_, overlay_, edits_;
    std::vector<EditRequest> pendingEdits_;
    uint32_t editsThisFrame_ = 0;
    uint32_t editSeed_ = 1;
    std::vector<ChargeView> charges_;
    bool crosshair_ = false;
    std::vector<int> probedCharges_[kFramesInFlight];  // charge ids whose fire each slot reads back
    PickResult pick_;
    std::vector<std::pair<int, float>> chargeFire_;
    float airProbe_[3] = {-1e9f, -1e9f, -1e9f};
    bool airProbed_[kFramesInFlight] = {};
    AirView air_;
    BreathView breath_;
    uint32_t overlayLines_ = 0;
    VkSampler lightSampler_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    // Two descriptor sets that differ only in the water images: in set i,
    // binding 1 (the current water, read by every pass) is waterA_ for i = 0
    // and waterB_ for i = 1, and binding 2 is the other. Each flow tick reads
    // the current image and writes the other in one pass, then flips
    // waterCur_, so the images trade roles instead of being copied.
    VkDescriptorSet descriptorSets_[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    uint32_t waterCur_ = 0;
    VkDescriptorSet currentSet() const { return descriptorSets_[waterCur_]; }
    std::array<VkPipeline, PassCount> pipelines_{};
    VkQueryPool queryPool_ = VK_NULL_HANDLE;
    double timestampPeriodNs_ = 1.0;

    FrameStats stats_;
};
