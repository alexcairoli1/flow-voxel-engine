#include "engine.h"

#include "font.h"
#include "profile.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace {

// Descriptor bindings shared by every compute shader (see shaders/common.glsl).
enum Binding : uint32_t {
    BindMaterial = 0,
    BindWaterA = 1,
    BindWaterB = 2,
    BindBrickOcc = 3,
    BindCoarseOcc = 4,
    BindLightA = 5,
    BindLightB = 6,
    BindLightInit = 7,
    BindOutput = 8,
    BindChanged = 9,
    BindActiveList = 10,
    BindLightSampler = 11,
    BindOverlay = 12,
    BindGasA = 13,
    BindGasB = 14,
    BindGasEmit = 15,
    BindGasChanged = 16,
    BindGasActiveList = 17,
    BindGasSampler = 18,
    BindEdits = 19,
    BindAudioGrid = 20,
    BindAudioProbe = 21,
    BindWindow = 22,
    BindChunkIO = 23,
    BindDirty = 24,
    BindSonarMap = 25,
    BindNearby = 26,
    BindSpotShadow = 27,
    BindBrickNear = 28,
    BindMarchStart = 29,
    BindModels = 30,
    BindSoundField = 31,
    BindSunShadow = 32,
    BindSpore = 33,         // spore cloud on the gas grid (r, g take turns like gasA/gasB)
    BindSporeSampler = 34,  // the same, sampled (linear) for fog
    BindBounce0 = 35,  // 35..38: the bounce light cache's four levels (storage)
    BindBounceTex0 = 39,  // 39..42: the same, sampled (linear) by the march
    BindingCount = 43,
};

bool isBufferBinding(uint32_t b) {
    return b == BindChanged || b == BindActiveList || b == BindOverlay || b == BindGasChanged ||
           b == BindGasActiveList || b == BindEdits || b == BindAudioGrid || b == BindAudioProbe ||
           b == BindChunkIO || b == BindDirty || b == BindNearby || b == BindModels;
}
bool isUniformBinding(uint32_t b) { return b == BindWindow; }
bool isSamplerBinding(uint32_t b) {
    return b == BindLightSampler || b == BindGasSampler || b == BindSporeSampler ||
           (b >= BindBounceTex0 && b < BindBounceTex0 + 4);
}

const char* kShaderFiles[] = {
    "cave_gen.comp.spv",       "occupancy_brick.comp.spv", "occupancy_coarse.comp.spv", "light_init.comp.spv",
    "light_propagate.comp.spv", "liquid_list.comp.spv",    "liquid_sim.comp.spv",       "gas_list.comp.spv",
    "gas_sim.comp.spv",        "edit.comp.spv",            "march.comp.spv",            "overlay.comp.spv",
    "audio_probe.comp.spv",    "chunk_io.comp.spv",        "sonar_scan.comp.spv",       "map_view.comp.spv",
    "gas_seed.comp.spv",
    "nearby.comp.spv",          "spot_shadow.comp.spv",
    "plants.comp.spv",
    "beacon_list.comp.spv",    "march_b.comp.spv",          "sun_shadow.comp.spv",
    "occupancy_near.comp.spv",  "march_pre.comp.spv",
    "sand.comp.spv",
    "bounce_trace.comp.spv",    "bounce_reduce.comp.spv",
};
constexpr VkDeviceSize kNearbyWords = VkDeviceSize(Nearby::kSize[0]) * Nearby::kSize[1] * Nearby::kSize[2] / 4;
// The nearby buffer (binding 26, host-visible) holds, in words: the moss
// ring the plants pass writes for the cave creatures (ECO_RING_* in
// common.glsl: a header of 4, then ECO_RING_SIZE entries of 4), then the
// player's box for each frame slot, then the creatures' boxes for each slot.
constexpr uint32_t kEcoRingSize = 256;  // ECO_RING_SIZE
constexpr VkDeviceSize kEcoRingWords = 4 + kEcoRingSize * 4;
constexpr VkDeviceSize kCreatureBoxWords =
    VkDeviceSize(Engine::kCreatureBox[0]) * Engine::kCreatureBox[1] * Engine::kCreatureBox[2] / 4;
constexpr VkDeviceSize kPlayerBoxBase = kEcoRingWords;
constexpr VkDeviceSize kCreatureBoxBase = kPlayerBoxBase + kNearbyWords * Engine::kFramesInFlight;
constexpr VkDeviceSize kNearbyBufferWords =
    kCreatureBoxBase + kCreatureBoxWords * Engine::kCreatureBoxes * Engine::kFramesInFlight;

// Streaming (shaders/chunk_io.comp): a chunk is one 32^3 coarse cell; its
// materials and liquid amounts travel as 2 x 8192 words, then its sonar map
// (8^3 cells) as 128. Flags as DIRTY_* in common.glsl.
constexpr VkDeviceSize kChunkWords = 2 * 8192;
constexpr VkDeviceSize kMapWords = 128;
constexpr VkDeviceSize kSlotWords = kChunkWords + kMapWords;
constexpr uint32_t kDirtyTerrain = 1, kDirtyMap = 2;
constexpr int kChunk = 32;
// Light steps run around a freshly generated box, and how far around it.
constexpr int kBoxLightSteps = 96;
constexpr int kBoxLightMargin = 12;  // light cells

int imod(int a, int m) { return ((a % m) + m) % m; }
int floorDiv(int a, int b) { return (a - imod(a, b)) / b; }

// Run-length coding of a chunk's 65536 bytes: (run - 1, value) pairs.
std::vector<uint8_t> compressChunk(const uint8_t* bytes, size_t n) {
    std::vector<uint8_t> out;
    size_t i = 0;
    while (i < n) {
        const uint8_t v = bytes[i];
        size_t run = 1;
        while (i + run < n && run < 256 && bytes[i + run] == v) ++run;
        out.push_back(uint8_t(run - 1));
        out.push_back(v);
        i += run;
    }
    return out;
}
bool decompressChunk(const std::vector<uint8_t>& in, uint8_t* bytes, size_t n) {
    size_t o = 0;
    for (size_t i = 0; i + 1 < in.size(); i += 2) {
        const size_t run = size_t(in[i]) + 1;
        if (o + run > n) return false;
        std::memset(bytes + o, in[i + 1], run);
        o += run;
    }
    return o == n;
}

// The edit buffer (binding 19), laid out as in shaders/edits.glsl: the gas
// blast list header and entries, the player's edits, the pick result, then
// the charges. Every entry (Edit) is 32 bytes.
constexpr uint32_t kMaxGasBlasts = 256;
constexpr uint32_t kMaxCpuEdits = 64;
constexpr uint32_t kMaxCharges = 16;
constexpr VkDeviceSize kEditEntryBytes = 32;
constexpr VkDeviceSize kCpuEditsOffset = 16 + kMaxGasBlasts * kEditEntryBytes;
constexpr VkDeviceSize kPickOffset = kCpuEditsOffset + kMaxCpuEdits * kEditEntryBytes;
constexpr VkDeviceSize kChargeInfoOffset = kPickOffset + 32;
constexpr VkDeviceSize kChargesOffset = kChargeInfoOffset + 16;
constexpr VkDeviceSize kVehicleOffset = kChargesOffset + kMaxCharges * 16;  // two vec4
constexpr VkDeviceSize kSpotsOffset = kVehicleOffset + 32;  // uvec4 count, then three vec4 per spot
constexpr uint32_t kMaxSpots = 3;                            // MAX_SPOTS in common.glsl
constexpr uint32_t kSpotShadowRes = 256;                     // SPOT_SHADOW_RES
constexpr uint32_t kSunMapRes = 768;                         // SUN_MAP_RES (shaders/sun.glsl)
constexpr VkDeviceSize kBeaconsOffset = kSpotsOffset + 16 + kMaxSpots * 48;  // uvec4 count, then a vec4 each
constexpr uint32_t kMaxBeacons = 64;                                          // MAX_BEACONS
constexpr float kBeaconListM = 24.0f;                                         // BEACON_LIST_M
constexpr VkDeviceSize kBreathOffset = kBeaconsOffset + 16 + kMaxBeacons * 16;  // vec4 playerBreath
constexpr VkDeviceSize kEditBufferBytes = kBreathOffset + 16;


// Per frame slot: the liquid active list header (count, 1, 1, material
// changes), the gas active list header (count, 1, 1, fire tiles), the gas
// blast header (count, 1, 1, 0) and first blast, the pick result (two
// vec4), then the gas cell (rgba8) of each charge.
constexpr uint32_t kReadbackBlast = 32;
constexpr uint32_t kReadbackPick = 80;
constexpr uint32_t kReadbackCharges = 112;
constexpr uint32_t kReadbackAudio = kReadbackCharges + kMaxCharges * 4;

// Sound (shaders/audio.glsl, audio_probe.comp): one 12-uint audio grid entry
// per coarse cell, and the probe buffer read back every frame.
constexpr uint32_t kAudioStride = 12;
constexpr uint32_t kAudioRays = 128;
constexpr uint32_t kAudioQueries = 16;
constexpr uint32_t kAudioMaxEmitters = 512;
constexpr uint32_t kAudioWindow = 13;
constexpr uint32_t kAudioBounces = AudioView::kBounces;
// The sound field: 80^3 light cells round the listener (FIELD_HALF in
// audio_probe.comp), updated this many times a frame (each run carries it
// at least one cell, 80 cm, further).
constexpr uint32_t kSoundFieldCells = 80 * 80 * 80;
constexpr int kSoundFieldRuns = 2;
constexpr VkDeviceSize kProbeQueriesOffset = 16 + kAudioRays * 16;
constexpr VkDeviceSize kProbeQueryPathsOffset = kProbeQueriesOffset + kAudioQueries * 16;
constexpr VkDeviceSize kProbeEmittersOffset = kProbeQueryPathsOffset + kAudioQueries * 16;
constexpr VkDeviceSize kProbeBouncesOffset = kProbeEmittersOffset + kAudioMaxEmitters * 48;
constexpr VkDeviceSize kProbeBytes = kProbeBouncesOffset + kAudioRays * kAudioBounces * 32;
// Then the beacon list (count, then a vec4 each) for the cave creatures,
// then the air the player breathes: the gas cell (rgba8) and spore cell
// (rgba8, r current) at the air probe.
constexpr uint32_t kReadbackBeacons = kReadbackAudio + uint32_t(kProbeBytes);
constexpr uint32_t kReadbackAir = kReadbackBeacons + 16 + kMaxBeacons * 16;
constexpr uint32_t kReadbackBytes = kReadbackAir + 8;

uint32_t groups(uint32_t n, uint32_t size) { return (n + size - 1) / size; }
// Pixels per side of a march prepass block (KBLOCK in march.comp and march_pre.comp).
constexpr uint32_t kMarchBlock = 8;
// cave_gen.comp's workgroup: a 4 x 32 x 4 block of voxels.
constexpr uint32_t kGenGroup[3] = {4, 32, 4};

enum Query : uint32_t {
    QueryStart = 0,
    QuerySim = 1,
    QueryGas = 2,
    QueryLight = 3,
    QueryMarch = 4,
    QueryStream = 5,
    QueryAudio = 6,
    QueryBounce = 7,  // between the light volume and the bounce light passes
    QueryCount = 8
};

} // namespace

Engine::Engine(Gpu& gpu, const EngineConfig& config) : gpu_(gpu), config_(config) {
    gpu_.describeCheckpoint = &Engine::describeCheckpoint;
    config_.lightIterations = std::max(2, config_.lightIterations & ~1);
    config_.lightConvergeSteps = std::max(0, config_.lightConvergeSteps & ~1);
    // Grid sizes must be multiples of 32 (one coarse occupancy cell).
    const float metres[3] = {config_.extent, config_.height, config_.extent};
    for (int i = 0; i < 3; ++i) {
        int voxels = static_cast<int>(std::lround(metres[i] / config_.voxelSize));
        dims_[i] = std::max(32, (voxels / 32) * 32);
    }
    brickCount_ = uint32_t(dims_[0] / 8) * uint32_t(dims_[1] / 8) * uint32_t(dims_[2] / 8);
    gasTileCount_ = uint32_t(dims_[0] / 32) * uint32_t(dims_[1] / 32) * uint32_t(dims_[2] / 32);
    config_.lightWindowSteps = std::max(2, config_.lightWindowSteps & ~1);
    // One pack area holds a whole slab of chunks leaving the window; one
    // upload area a frame's worth of generated chunks.
    // A world taller than the window streams in y too: its slabs lie flat.
    worldH_ = config_.worldHeight > 0.0f
                  ? std::max(dims_[1], int(std::lround(config_.worldHeight / config_.voxelSize)) / kChunk * kChunk)
                  : dims_[1];
    packCapacity_ = uint32_t(dims_[1] / kChunk) * uint32_t(std::max(dims_[0], dims_[2]) / kChunk);
    if (worldH_ > dims_[1]) {
        packCapacity_ = std::max(packCapacity_, uint32_t(dims_[0] / kChunk) * uint32_t(dims_[2] / kChunk));
    }
    config_.streamChunksPerFrame = std::max(config_.streamChunksPerFrame, dims_[1] / kChunk);
    // Up to four boxes a frame when a backlog builds.
    uploadCapacity_ = uint32_t(config_.streamChunksPerFrame) * 4;

    gpu_.requireFormat(VK_FORMAT_R8_UINT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT, "voxel materials (r8ui storage)");
    gpu_.requireFormat(VK_FORMAT_R32_UINT, VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT, "occupancy (r32ui atomics)");
    gpu_.requireFormat(VK_FORMAT_R16G16B16A16_SFLOAT,
                       VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT,
                       "light volume (rgba16f storage + linear filtering)");
    gpu_.requireFormat(VK_FORMAT_R8G8B8A8_UNORM,
                       VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT,
                       "gas volume (rgba8 storage + linear filtering)");

    if (config_.onLoadProgress) config_.onLoadProgress(LoadStep::Memory, 0, 1);
    createResources();
    if (config_.onLoadProgress) config_.onLoadProgress(LoadStep::Memory, 1, 1);
    createPipelines();
    writeDescriptors();
}

Engine::~Engine() {
    VkDevice dev = gpu_.device();
    vkDeviceWaitIdle(dev);
    for (VkPipeline p : pipelines_) {
        vkDestroyPipeline(dev, p, nullptr);
    }
    vkDestroyQueryPool(dev, queryPool_, nullptr);
    vkDestroyQueryPool(dev, detailPool_, nullptr);
    vkDestroyQueryPool(dev, flowPool_, nullptr);
    vkDestroyDescriptorPool(dev, descriptorPool_, nullptr);
    vkDestroyPipelineLayout(dev, pipelineLayout_, nullptr);
    vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
    vkDestroySampler(dev, lightSampler_, nullptr);
    for (GpuImage* img : {&material_, &waterA_, &waterB_, &brickOcc_, &coarseOcc_, &lightA_, &lightB_, &lightInit_,
                          &output_, &gasA_, &gasB_, &gasEmit_, &spore_, &sonarMap_, &spotShadow_, &brickNear_, &marchStart_,
                          &soundField_, &sunShadow_, &bounce_[0], &bounce_[1],
                          &bounce_[2], &bounce_[3]}) {
        gpu_.destroyImage(*img);
    }
    gpu_.destroyBuffer(gasChanged_);
    gpu_.destroyBuffer(gasActiveList_);
    gpu_.destroyBuffer(changed_);
    gpu_.destroyBuffer(activeList_);
    gpu_.destroyBuffer(readback_);
    gpu_.destroyBuffer(overlay_);
    gpu_.destroyBuffer(edits_);
    gpu_.destroyBuffer(audioGrid_);
    gpu_.destroyBuffer(audioProbe_);
    gpu_.destroyBuffer(windowUbo_);
    gpu_.destroyBuffer(chunkIo_);
    gpu_.destroyBuffer(dirty_);
    gpu_.destroyBuffer(nearbyBuffer_);
    modelGpu_.destroy(gpu_);
}

uint64_t Engine::gpuBytes() const {
    uint64_t total = 0;
    for (const GpuImage* img :
         {&material_, &waterA_, &waterB_, &brickOcc_, &coarseOcc_, &lightA_, &lightB_, &lightInit_, &output_, &gasA_,
          &gasB_, &gasEmit_, &spore_, &sonarMap_, &spotShadow_, &brickNear_, &marchStart_, &soundField_, &sunShadow_,
          &bounce_[0], &bounce_[1], &bounce_[2], &bounce_[3]}) {
        total += img->bytes;
    }
    return total + changed_.size + activeList_.size + gasChanged_.size + gasActiveList_.size + edits_.size +
           audioGrid_.size + audioProbe_.size + dirty_.size + modelGpu_.buffer().size;
}

void Engine::createResources() {
    const VkExtent3D voxels{uint32_t(dims_[0]), uint32_t(dims_[1]), uint32_t(dims_[2])};
    const VkExtent3D bricks{voxels.width / 8, voxels.height / 8, voxels.depth / 8};
    const VkExtent3D coarse{voxels.width / 32, voxels.height / 32, voxels.depth / 32};
    const VkExtent3D light{voxels.width / 4, voxels.height / 4, voxels.depth / 4};
    const VkImageUsageFlags storage = VK_IMAGE_USAGE_STORAGE_BIT;

    material_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, voxels, storage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    waterA_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, voxels, storage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    waterB_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, voxels, storage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    brickOcc_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, bricks, storage);
    brickNear_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, bricks, storage);
    coarseOcc_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R32_UINT, coarse, storage);
    lightA_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, light,
                               storage | VK_IMAGE_USAGE_SAMPLED_BIT);
    lightB_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, light, storage);
    lightInit_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, light, storage);
    // Gas shares the light grid. gasA is also sampled (linear) for fog.
    const VkImageUsageFlags clearable = storage | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    // Also copied from: each frame reads back the gas cell of every charge.
    gasA_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8G8B8A8_UNORM, light,
                             clearable | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    gasB_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8G8B8A8_UNORM, light, clearable);
    gasEmit_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R32_UINT, light, clearable);
    // Spores (gas_sim.comp): r and g take turns; sampled for fog; read back at the player.
    spore_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8G8B8A8_UNORM, light,
                              clearable | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    sonarMap_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, light, storage);
    // Sound (audio_probe.comp): how far sound travels through open cells to the listener.
    soundField_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R32_SFLOAT, light, clearable);
    // Bounce light cache: level 0 on the light grid, each level after it half as fine.
    for (int k = 0; k < 4; ++k) {
        const VkExtent3D e{light.width >> k, light.height >> k, light.depth >> k};
        bounce_[k] = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, e,
                                      clearable | VK_IMAGE_USAGE_SAMPLED_BIT);
    }
    spotShadow_ = gpu_.createImage(VK_IMAGE_TYPE_2D, VK_FORMAT_R32_SFLOAT, {kSpotShadowRes, kSpotShadowRes * kMaxSpots, 1},
                                   storage);
    sunShadow_ = gpu_.createImage(VK_IMAGE_TYPE_2D, VK_FORMAT_R32_SFLOAT, {kSunMapRes, kSunMapRes, 1}, storage);
    gasChanged_ = gpu_.createBuffer(VkDeviceSize(gasTileCount_) * 2 * sizeof(uint32_t),
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    gasActiveList_ = gpu_.createBuffer(16 + VkDeviceSize(gasTileCount_) * sizeof(uint32_t),
                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                           VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                       false);

    changed_ = gpu_.createBuffer(VkDeviceSize(brickCount_) * 2 * sizeof(uint32_t),
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    activeList_ = gpu_.createBuffer(16 + VkDeviceSize(brickCount_) * sizeof(uint32_t),
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                    false);
    edits_ = gpu_.createBuffer(kEditBufferBytes,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               false);
    audioGrid_ = gpu_.createBuffer(VkDeviceSize(gasTileCount_) * kAudioStride * sizeof(uint32_t),
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    audioProbe_ = gpu_.createBuffer(kProbeBytes,
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                    false);
    readback_ = gpu_.createBuffer(kReadbackBytes * kFramesInFlight, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    modelGpu_.create(gpu_);
    windowUbo_ = gpu_.createBuffer(32, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    nearbyBuffer_ = gpu_.createBuffer(kNearbyBufferWords * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    std::memset(nearbyBuffer_.mapped, 0, size_t(kNearbyBufferWords * 4));
    dirty_ = gpu_.createBuffer(VkDeviceSize(gasTileCount_) * sizeof(uint32_t),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    chunkIo_ = gpu_.createBuffer(slotAreaBase(kFramesInFlight) * sizeof(uint32_t),
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    overlay_ = gpu_.createBuffer((256 + 4 + kOverlayLines * kOverlayLineLength) * sizeof(uint32_t),
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    {
        auto* words = static_cast<uint32_t*>(overlay_.mapped);
        packFont(words);
        words[256] = 0;  // line count
        words[257] = kOverlayLineLength;
    }

    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    // The volumes are rings (see common.glsl): filtering wraps across the seam.
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    VK_CHECK(vkCreateSampler(gpu_.device(), &samplerInfo, nullptr, &lightSampler_));

    gpu_.immediate([&](VkCommandBuffer cmd) {
        for (GpuImage* img : {&material_, &waterA_, &waterB_, &brickOcc_, &coarseOcc_, &lightA_, &lightB_, &lightInit_,
                              &gasA_, &gasB_, &gasEmit_, &spore_, &sonarMap_, &spotShadow_, &brickNear_, &soundField_, &sunShadow_}) {
            imageLayoutBarrier(cmd, img->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                               VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        }
        VkClearColorValue far{};
        far.float32[0] = 10000.0f;
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, soundField_.image, VK_IMAGE_LAYOUT_GENERAL, &far, 1, &range);
        VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                             nullptr, 0, nullptr);
        // The bounce cache starts empty (no samples anywhere).
        for (GpuImage& img : bounce_) {
            imageLayoutBarrier(cmd, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                               VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_ACCESS_TRANSFER_WRITE_BIT);
            const VkClearColorValue zero{};
            const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(cmd, img.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
            imageLayoutBarrier(cmd, img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        }
    });

    resizeOutput(config_.renderWidth, config_.renderHeight);

    if (gpu_.properties().limits.timestampComputeAndGraphics) {
        VkQueryPoolCreateInfo queryInfo{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queryInfo.queryCount = QueryCount * kFramesInFlight;
        VK_CHECK(vkCreateQueryPool(gpu_.device(), &queryInfo, nullptr, &queryPool_));
        timestampPeriodNs_ = gpu_.properties().limits.timestampPeriod;
        queryInfo.queryCount = kDetailStamps * kFramesInFlight;
        VK_CHECK(vkCreateQueryPool(gpu_.device(), &queryInfo, nullptr, &detailPool_));
        queryInfo.queryCount = kFlowStamps * kFramesInFlight;
        VK_CHECK(vkCreateQueryPool(gpu_.device(), &queryInfo, nullptr, &flowPool_));
    }
}

void Engine::resizeOutput(uint32_t width, uint32_t height) {
    vkDeviceWaitIdle(gpu_.device());
    gpu_.destroyImage(output_);
    config_.renderWidth = width;
    config_.renderHeight = height;
    output_ = gpu_.createImage(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {width, height, 1},
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    // The march prepass: one distance per corner of each kMarchBlock-pixel block.
    gpu_.destroyImage(marchStart_);
    marchStart_ = gpu_.createImage(VK_IMAGE_TYPE_2D, VK_FORMAT_R32_SFLOAT,
                                   {groups(width, kMarchBlock) + 1, groups(height, kMarchBlock) + 1, 1},
                                   VK_IMAGE_USAGE_STORAGE_BIT);
    // Keep the output in TRANSFER_SRC between frames; recordFrame moves it to GENERAL.
    gpu_.immediate([&](VkCommandBuffer cmd) {
        imageLayoutBarrier(cmd, output_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_ACCESS_TRANSFER_READ_BIT);
        imageLayoutBarrier(cmd, marchStart_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    });
    if (descriptorSets_[0] != VK_NULL_HANDLE) {
        writeDescriptors();
    }
}

void Engine::createPipelines() {
    VkDevice dev = gpu_.device();

    std::array<VkDescriptorSetLayoutBinding, BindingCount> bindings{};
    for (uint32_t i = 0; i < BindingCount; ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        if (isUniformBinding(i)) {
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        } else if (isBufferBinding(i)) {
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        } else if (isSamplerBinding(i)) {
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        } else {
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        }
    }
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = BindingCount;
    setInfo.pBindings = bindings.data();
    VK_CHECK(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &setLayout_));

    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout_;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &pipelineLayout_));

    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 23 * 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 12 * 2},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 7 * 2},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 * 2},
    };
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 2;
    poolInfo.poolSizeCount = 4;
    poolInfo.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &descriptorPool_));

    VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocInfo.descriptorPool = descriptorPool_;
    const VkDescriptorSetLayout layouts[2] = {setLayout_, setLayout_};
    allocInfo.descriptorSetCount = 2;
    allocInfo.pSetLayouts = layouts;
    VK_CHECK(vkAllocateDescriptorSets(dev, &allocInfo, descriptorSets_));

    // Compile the passes on worker threads (the driver's compile is most of
    // a cold start) while this thread reports progress, so the loading
    // screen keeps moving.
    std::atomic<int> nextPass{0}, donePasses{0};
    std::atomic<bool> stop{false};
    std::mutex errorMutex;
    std::exception_ptr error;
    auto worker = [&]() {
        for (int pass = nextPass++; pass < PassCount && !stop; pass = nextPass++) {
            try {
                VkShaderModule module = gpu_.loadShader(config_.shaderDir + "/" + kShaderFiles[pass]);
                VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
                info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
                info.stage.module = module;
                info.stage.pName = "main";
                info.layout = pipelineLayout_;
                const VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &pipelines_[pass]);
                vkDestroyShaderModule(dev, module, nullptr);
                VK_CHECK(r);
            } catch (...) {
                std::lock_guard<std::mutex> lock(errorMutex);
                if (!error) error = std::current_exception();
                stop = true;
            }
            ++donePasses;
        }
    };
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < threads; ++i) pool.emplace_back(worker);
    try {
        while (true) {
            const int done = std::min<int>(donePasses, PassCount);
            // Every few milliseconds, not only when a pass is done: the
            // loading screen's video plays on while one long pass compiles.
            if (config_.onLoadProgress) config_.onLoadProgress(LoadStep::Shaders, done, PassCount);
            if (done >= PassCount || stop) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(config_.onLoadProgress ? 8 : 1));
        }
    } catch (...) {
        // The window was closed while loading: let the workers finish first.
        stop = true;
        for (std::thread& t : pool) t.join();
        throw;
    }
    for (std::thread& t : pool) t.join();
    if (error) std::rethrow_exception(error);
}

void Engine::writeDescriptors() {
    std::array<VkDescriptorImageInfo, BindingCount> imageInfos{};
    std::array<VkDescriptorBufferInfo, BindingCount> bufferInfos{};
    std::array<VkWriteDescriptorSet, BindingCount> writes{};
    auto storageImage = [&](uint32_t b, const GpuImage& img) {
        imageInfos[b] = {VK_NULL_HANDLE, img.view, VK_IMAGE_LAYOUT_GENERAL};
        writes[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[b].pImageInfo = &imageInfos[b];
    };
    auto sampled = [&](uint32_t b, const GpuImage& img) {
        imageInfos[b] = {lightSampler_, img.view, VK_IMAGE_LAYOUT_GENERAL};
        writes[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[b].pImageInfo = &imageInfos[b];
    };
    auto storageBuffer = [&](uint32_t b, const GpuBuffer& buf) {
        bufferInfos[b] = {buf.buffer, 0, VK_WHOLE_SIZE};
        writes[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[b].pBufferInfo = &bufferInfos[b];
    };
    storageImage(BindMaterial, material_);
    storageImage(BindWaterA, waterA_);
    storageImage(BindWaterB, waterB_);
    storageImage(BindBrickOcc, brickOcc_);
    storageImage(BindCoarseOcc, coarseOcc_);
    storageImage(BindLightA, lightA_);
    storageImage(BindLightB, lightB_);
    storageImage(BindLightInit, lightInit_);
    storageImage(BindOutput, output_);
    storageBuffer(BindChanged, changed_);
    storageBuffer(BindActiveList, activeList_);
    sampled(BindLightSampler, lightA_);
    storageBuffer(BindOverlay, overlay_);
    storageImage(BindGasA, gasA_);
    storageImage(BindGasB, gasB_);
    storageImage(BindGasEmit, gasEmit_);
    storageBuffer(BindGasChanged, gasChanged_);
    storageBuffer(BindGasActiveList, gasActiveList_);
    sampled(BindGasSampler, gasA_);
    storageImage(BindSpore, spore_);
    sampled(BindSporeSampler, spore_);
    storageBuffer(BindEdits, edits_);
    storageBuffer(BindAudioGrid, audioGrid_);
    storageBuffer(BindAudioProbe, audioProbe_);
    bufferInfos[BindWindow] = {windowUbo_.buffer, 0, VK_WHOLE_SIZE};
    writes[BindWindow].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[BindWindow].pBufferInfo = &bufferInfos[BindWindow];
    storageBuffer(BindChunkIO, chunkIo_);
    storageBuffer(BindDirty, dirty_);
    storageImage(BindSonarMap, sonarMap_);
    storageBuffer(BindNearby, nearbyBuffer_);
    storageImage(BindSpotShadow, spotShadow_);
    storageImage(BindSunShadow, sunShadow_);
    storageImage(BindBrickNear, brickNear_);
    storageImage(BindMarchStart, marchStart_);
    storageBuffer(BindModels, modelGpu_.buffer());
    storageImage(BindSoundField, soundField_);
    for (uint32_t k = 0; k < 4; ++k) {
        storageImage(BindBounce0 + k, bounce_[k]);
        sampled(BindBounceTex0 + k, bounce_[k]);
    }
    for (uint32_t b = 0; b < BindingCount; ++b) {
        writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[b].dstSet = descriptorSets_[0];
        writes[b].dstBinding = b;
        writes[b].descriptorCount = 1;
    }
    vkUpdateDescriptorSets(gpu_.device(), BindingCount, writes.data(), 0, nullptr);
    // Set 1: the same with the water images swapped.
    storageImage(BindWaterA, waterB_);
    storageImage(BindWaterB, waterA_);
    for (uint32_t b = 0; b < BindingCount; ++b) writes[b].dstSet = descriptorSets_[1];
    vkUpdateDescriptorSets(gpu_.device(), BindingCount, writes.data(), 0, nullptr);
}

Engine::PushConstants Engine::basePush(float timeSeconds) const {
    PushConstants pc{};
    pc.dims[0] = dims_[0];
    pc.dims[1] = dims_[1];
    pc.dims[2] = dims_[2];
    pc.dims[3] = int32_t(config_.springBrickBudget);
    pc.params[0] = timeSeconds;
    pc.params[1] = config_.voxelSize;
    pc.params[2] = config_.lightDecay;
    pc.camUp[3] = config_.exposure;
    pc.misc[2] = frameIndex_;
    pc.misc[3] = tickIndex_;
    return pc;
}

void Engine::dispatch(VkCommandBuffer cmd, Pass pass, PushConstants& pc, uint32_t x, uint32_t y, uint32_t z) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_[pass]);
    vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants), &pc);
    // Hang diagnostics: frame number and pass, before and after the dispatch.
    gpu_.checkpoint(cmd, (frameIndex_ << 9) | (uint32_t(pass) << 1));
    vkCmdDispatch(cmd, x, y, z);
    gpu_.checkpoint(cmd, (frameIndex_ << 9) | (uint32_t(pass) << 1) | 1u);
}

std::string Engine::describeCheckpoint(uint32_t tag) {
    const uint32_t pass = (tag >> 1) & 255u;
    std::string name = pass < sizeof(kShaderFiles) / sizeof(kShaderFiles[0]) ? kShaderFiles[pass] : "pass " + std::to_string(pass);
    return std::string(tag & 1u ? "after " : "before ") + name + " in frame " + std::to_string(tag >> 9);
}

void Engine::placeWindow(const float worldVoxel[3]) {
    for (int a : {0, 2}) {
        const float at = config_.fixedAcross ? config_.centreAcross[a / 2] / config_.voxelSize : worldVoxel[a];
        const int cell = floorDiv(int(std::floor(at)), kChunk);
        origin_[a] = (cell - dims_[a] / kChunk / 2) * kChunk;
        ring_[a] = imod(origin_[a], dims_[a]);
    }
    // In y the window centres on the camera too, kept inside the world.
    const int cellY = floorDiv(int(std::floor(worldVoxel[1] + config_.windowLift / config_.voxelSize)), kChunk);
    origin_[1] = std::clamp((cellY - dims_[1] / kChunk / 2) * kChunk, 0, worldH_ - dims_[1]);
    ring_[1] = imod(origin_[1], dims_[1]);
}

uint64_t Engine::chunkKey(int x, int y, int z) {
    // 24 bits a side (+-8 M chunks, far beyond any walk), y gets 16.
    return (uint64_t(uint32_t(x + (1 << 23)) & 0xffffffu) << 40) | (uint64_t(uint32_t(y) & 0xffffu) << 24) |
           uint64_t(uint32_t(z + (1 << 23)) & 0xffffffu);
}

int Engine::physical(int logical, int axis, int scale) const {
    return imod(logical + ring_[axis] / scale, dims_[axis] / scale);
}

VkDeviceSize Engine::packAreaWords() const { return 4 + VkDeviceSize(packCapacity_) * (4 + kSlotWords); }
VkDeviceSize Engine::uploadAreaWords() const { return 4 + VkDeviceSize(uploadCapacity_) * (4 + kSlotWords); }
VkDeviceSize Engine::slotAreaBase(uint32_t slot) const { return VkDeviceSize(slot) * (packAreaWords() + uploadAreaWords()); }

void Engine::writeWindowUbo(VkCommandBuffer cmd) {
    const int32_t data[8] = {ring_[0], ring_[1], ring_[2], config_.world, origin_[0], origin_[1], origin_[2], worldH_};
    computeBarrier(cmd);
    vkCmdUpdateBuffer(cmd, windowUbo_.buffer, 0, sizeof(data), data);
    computeBarrier(cmd);
}

void Engine::fillRock(VkCommandBuffer cmd, const int voxel[3], const int size[3]) {
    // Plain rock with no liquid, gas or light, asleep: cheap, and safe for
    // the flows next to it until the real thing is generated.
    PushConstants pc = basePush(0.0f);
    for (int i = 0; i < 3; ++i) {
        pc.camPos[i] = float(voxel[i]);
        pc.camFwd[i] = float(size[i]);
    }
    pc.misc[0] = 1;
    dispatch(cmd, CaveGen, pc, groups(uint32_t(size[0]), kGenGroup[0]), groups(uint32_t(size[1]), kGenGroup[1]),
             groups(uint32_t(size[2]), kGenGroup[2]));
    computeBarrier(cmd);
    stampDetail(cmd, "rock");
    // The rock fill wrote brick occupancy and the light cells itself.
    pc.misc[0] = 0;
    dispatch(cmd, OccCoarse, pc, groups(uint32_t(size[0] / 32), 4), groups(uint32_t(size[1] / 32), 4),
             groups(uint32_t(size[2] / 32), 4));
    computeBarrier(cmd);
    stampDetail(cmd, "coarse");
}

void Engine::recordPack(VkCommandBuffer cmd, uint32_t slot, const int voxel[3], const int size[3]) {
    const VkDeviceSize base = slotAreaBase(slot);
    computeBarrier(cmd);
    vkCmdFillBuffer(cmd, chunkIo_.buffer, base * 4, 4, 0u);
    computeBarrier(cmd);
    PushConstants pc = basePush(0.0f);
    for (int i = 0; i < 3; ++i) {
        pc.camPos[i] = float(voxel[i]);
        pc.camFwd[i] = float(size[i]);
    }
    pc.misc[0] = 0;
    pc.misc[1] = uint32_t(base);
    pc.misc[2] = packCapacity_;
    const uint32_t cells = uint32_t(size[0] / kChunk) * uint32_t(size[1] / kChunk) * uint32_t(size[2] / kChunk);
    dispatch(cmd, ChunkIO, pc, cells, 1, 1);
    computeBarrier(cmd);
    packPending_[slot] = true;
    for (int i = 0; i < 3; ++i) packOrigin_[slot][i] = origin_[i];
}

void Engine::collectPack(uint32_t slot) {
    if (!packPending_[slot]) return;
    packPending_[slot] = false;
    const auto* words = static_cast<const uint32_t*>(chunkIo_.mapped) + slotAreaBase(slot);
    const uint32_t n = std::min(words[0], packCapacity_);
    const uint32_t* table = words + 4;
    const uint32_t* data = table + VkDeviceSize(packCapacity_) * 4;
    std::vector<uint8_t> raw(kSlotWords * 4);
    for (uint32_t i = 0; i < n; ++i) {
        const int cell[3] = {int(table[i * 4]) + packOrigin_[slot][0] / kChunk,
                             int(table[i * 4 + 1]) + packOrigin_[slot][1] / kChunk,
                             int(table[i * 4 + 2]) + packOrigin_[slot][2] / kChunk};
        const uint32_t flags = table[i * 4 + 3];
        const uint64_t key = chunkKey(cell[0], cell[1], cell[2]);
        // One bulk copy out of mapped memory, then compress from the copy.
        std::memcpy(raw.data(), data + VkDeviceSize(i) * kSlotWords, raw.size());
        if (flags & kDirtyTerrain) {
            std::vector<uint8_t> packed = compressChunk(raw.data(), kChunkWords * 4);
            auto& entry = store_[key];
            storeBytes_ = storeBytes_ - entry.size() + packed.size();
            entry = std::move(packed);
        }
        if (flags & kDirtyMap) mapStore_[key] = compressChunk(raw.data() + kChunkWords * 4, kMapWords * 4);
    }
    lastPackCount_ = n;
}

bool Engine::streamWindow(VkCommandBuffer cmd, uint32_t slot, const float cameraWorld[3]) {
    // Keep the camera within a chunk of the middle; move one chunk a frame.
    float off[3] = {};
    for (int a = 0; a < 3; ++a) off[a] = cameraWorld[a] - (float(origin_[a]) + float(dims_[a]) * 0.5f);
    off[1] += config_.windowLift / config_.voxelSize;
    if (config_.fixedAcross) off[0] = off[2] = 0.0f;
    // Up and down only in a world taller than the window, and not past its
    // top or bottom.
    if (worldH_ <= dims_[1] || (off[1] > 0.0f && origin_[1] + dims_[1] >= worldH_) || (off[1] < 0.0f && origin_[1] <= 0)) {
        off[1] = 0.0f;
    }
    int axis = std::abs(off[0]) >= std::abs(off[2]) ? 0 : 2;
    if (std::abs(off[1]) > float(kChunk) && std::abs(off[1]) >= std::abs(off[axis])) axis = 1;
    if (std::abs(off[axis]) <= float(kChunk)) return false;
    const int dir = off[axis] > 0.0f ? 1 : -1;
    collectPack(slot);  // the caller waited for this slot, so its last pack is in

    // The slab leaving the window keeps whatever changed in it.
    int box[3] = {0, 0, 0};
    int size[3] = {dims_[0], dims_[1], dims_[2]};
    size[axis] = kChunk;
    box[axis] = dir > 0 ? 0 : dims_[axis] - kChunk;
    recordPack(cmd, slot, box, size);
    stampDetail(cmd, "pack");

    origin_[axis] += dir * kChunk;
    ring_[axis] = imod(origin_[axis], dims_[axis]);
    writeWindowUbo(cmd);
    stampDetail(cmd, "ubo");

    // The slab coming in is plain rock until its generation comes round.
    box[axis] = dir > 0 ? dims_[axis] - kChunk : 0;
    fillRock(cmd, box, size);
    const int cellsY = dims_[1] / kChunk;
    if (axis == 1) {
        // A flat slab: rows of chunks along x, a frame's worth each.
        const int run = std::min(config_.streamChunksPerFrame, dims_[0] / kChunk);
        for (int z = 0; z < dims_[2] / kChunk; ++z) {
            for (int x = 0; x < dims_[0] / kChunk; x += run) {
                ChunkBox b{};
                b.cell[0] = origin_[0] / kChunk + x;
                b.cell[1] = (origin_[1] + box[1]) / kChunk;
                b.cell[2] = origin_[2] / kChunk + z;
                b.size[0] = std::min(run, dims_[0] / kChunk - x);
                b.size[1] = 1;
                b.size[2] = 1;
                pending_.push_back(b);
            }
        }
        ++windowMoves_;
        return true;
    }
    const int other = axis == 0 ? 2 : 0;
    const int run = std::max(1, config_.streamChunksPerFrame / cellsY);
    for (int c = 0; c < dims_[other] / kChunk; c += run) {
        ChunkBox b{};
        b.cell[axis] = (origin_[axis] + box[axis]) / kChunk;
        b.cell[1] = origin_[1] / kChunk;
        b.cell[other] = origin_[other] / kChunk + c;
        b.size[axis] = 1;
        b.size[1] = cellsY;
        b.size[other] = std::min(run, dims_[other] / kChunk - c);
        pending_.push_back(b);
    }
    ++windowMoves_;
    return true;
}

void Engine::generatePending(VkCommandBuffer cmd, uint32_t slot, bool all) {
    // Boxes for this frame, clipped to the window (window voxels).
    struct Box {
        int voxel[3];
        int size[3];
    };
    std::vector<Box> boxes;
    uint32_t cells = 0;
    // One box a frame; more only when more than a slab is waiting (flying
    // fast), up to three.
    const int boxCells = std::max(1, config_.streamChunksPerFrame / (dims_[1] / kChunk));
    size_t slabBoxes = size_t(std::max(1, std::max(dims_[0], dims_[2]) / kChunk / boxCells));
    if (worldH_ > dims_[1]) {
        // Flat slabs (moving in y) come in rows of chunks.
        const int run = std::min(config_.streamChunksPerFrame, dims_[0] / kChunk);
        slabBoxes = std::max(slabBoxes, size_t((dims_[0] / kChunk + run - 1) / run) * size_t(dims_[2] / kChunk));
    }
    const size_t budget = all ? pending_.size() : std::min<size_t>(3, 1 + (pending_.empty() ? 0 : (pending_.size() - 1) / slabBoxes));
    while (!pending_.empty()) {
        const ChunkBox& b = pending_.front();
        Box w{};
        bool empty = false;
        for (int a = 0; a < 3; ++a) {
            const int lo = std::max(b.cell[a] - origin_[a] / kChunk, 0);
            const int hi = std::min(b.cell[a] + b.size[a] - origin_[a] / kChunk, dims_[a] / kChunk);
            empty = empty || hi <= lo;
            w.voxel[a] = lo * kChunk;
            w.size[a] = (hi - lo) * kChunk;
        }
        if (empty) {
            pending_.pop_front();
            continue;
        }
        const uint32_t n = uint32_t(w.size[0] / kChunk) * uint32_t(w.size[1] / kChunk) * uint32_t(w.size[2] / kChunk);
        if (cells + n > uploadCapacity_ && !boxes.empty()) break;
        if (boxes.size() >= budget) break;
        boxes.push_back(w);
        cells += n;
        pending_.pop_front();
    }
    if (boxes.empty()) return;

    // Generate, put the stored chunks back, then occupancy and light.
    for (const Box& b : boxes) {
        PushConstants pc = basePush(0.0f);
        for (int i = 0; i < 3; ++i) {
            pc.camPos[i] = float(b.voxel[i]);
            pc.camFwd[i] = float(b.size[i]);
        }
        dispatch(cmd, CaveGen, pc, groups(uint32_t(b.size[0]), kGenGroup[0]), groups(uint32_t(b.size[1]), kGenGroup[1]),
                 groups(uint32_t(b.size[2]), kGenGroup[2]));
    }
    computeBarrier(cmd);
    stampDetail(cmd, "gen");
    // Dead vines from the new caves' ceilings, before kept chunks go back.
    for (const Box& b : boxes) {
        PushConstants pc = basePush(0.0f);
        for (int i = 0; i < 3; ++i) {
            pc.camPos[i] = float(b.voxel[i]);
            pc.camFwd[i] = float(b.size[i]);
        }
        pc.misc[0] = 1;
        dispatch(cmd, Plants, pc, groups(uint32_t(b.size[0] * b.size[2]), 64), 1, 1);
    }
    computeBarrier(cmd);
    stampDetail(cmd, "vines");
    const VkDeviceSize area = slotAreaBase(slot) + packAreaWords();
    auto* words = static_cast<uint32_t*>(chunkIo_.mapped) + area;
    uint32_t* table = words + 4;
    auto* data = reinterpret_cast<uint8_t*>(table + VkDeviceSize(uploadCapacity_) * 4);  // kSlotWords per chunk
    uint32_t uploads = 0;
    for (const Box& b : boxes) {
        for (int z = 0; z < b.size[2] / kChunk; ++z) {
            for (int y = 0; y < b.size[1] / kChunk; ++y) {
                for (int x = 0; x < b.size[0] / kChunk; ++x) {
                    const int cell[3] = {b.voxel[0] / kChunk + x, b.voxel[1] / kChunk + y, b.voxel[2] / kChunk + z};
                    const uint64_t key =
                        chunkKey(cell[0] + origin_[0] / kChunk, cell[1] + origin_[1] / kChunk, cell[2] + origin_[2] / kChunk);
                    auto terrain = store_.find(key);
                    auto map = mapStore_.find(key);
                    if ((terrain == store_.end() && map == mapStore_.end()) || uploads >= uploadCapacity_) continue;
                    uint8_t* slotBytes = data + VkDeviceSize(uploads) * kSlotWords * 4;
                    uint32_t flags = 0;
                    if (terrain != store_.end() && decompressChunk(terrain->second, slotBytes, kChunkWords * 4)) {
                        flags |= kDirtyTerrain;
                    }
                    if (map != mapStore_.end() &&
                        decompressChunk(map->second, slotBytes + kChunkWords * 4, kMapWords * 4)) {
                        flags |= kDirtyMap;
                    }
                    if (flags == 0) continue;
                    table[uploads * 4] = uint32_t(cell[0]);
                    table[uploads * 4 + 1] = uint32_t(cell[1]);
                    table[uploads * 4 + 2] = uint32_t(cell[2]);
                    table[uploads * 4 + 3] = flags;
                    ++uploads;
                }
            }
        }
    }
    words[0] = uploads;
    if (uploads > 0) {
        PushConstants pc = basePush(0.0f);
        pc.misc[0] = 1;
        pc.misc[1] = uint32_t(area);
        pc.misc[2] = uploadCapacity_;
        dispatch(cmd, ChunkIO, pc, uploads, 1, 1);
        computeBarrier(cmd);
        stampDetail(cmd, "unpack");
    }
    for (const Box& b : boxes) {
        PushConstants pc = basePush(0.0f);
        for (int i = 0; i < 3; ++i) {
            pc.camPos[i] = float(b.voxel[i]);
            pc.camFwd[i] = float(b.size[i]);
        }
        dispatch(cmd, OccBrick, pc, uint32_t(b.size[0] / 8), uint32_t(b.size[1] / 8), uint32_t(b.size[2] / 8));
    }
    computeBarrier(cmd);
    stampDetail(cmd, "occ");
    for (const Box& b : boxes) {
        PushConstants pc = basePush(0.0f);
        for (int i = 0; i < 3; ++i) {
            pc.camPos[i] = float(b.voxel[i]);
            pc.camFwd[i] = float(b.size[i]);
        }
        dispatch(cmd, OccCoarse, pc, groups(uint32_t(b.size[0] / 32), 4), groups(uint32_t(b.size[1] / 32), 4),
                 groups(uint32_t(b.size[2] / 32), 4));
        dispatch(cmd, LightInit, pc, groups(uint32_t(b.size[0] / 4), 4), groups(uint32_t(b.size[1] / 4), 4),
                 groups(uint32_t(b.size[2] / 4), 4));
        // Light from lava in the new box spreads into it over the next frames.
        LightJob job{};
        for (int i = 0; i < 3; ++i) {
            job.voxel[i] = b.voxel[i] + origin_[i] - kBoxLightMargin * 4;
            job.size[i] = b.size[i] / 4 + 2 * kBoxLightMargin;
        }
        job.stepsLeft = kBoxLightSteps;
        // Boxes of one slab come one after another: one job grows over them
        // instead of each spreading its own (their margins overlap).
        if (!lightJobs_.empty() && mergeLightJob(lightJobs_.back(), job)) continue;
        lightJobs_.push_back(job);
    }
    computeBarrier(cmd);
    stampDetail(cmd, "lightinit");
    // Gas zones' pockets (they need the openness and heat light_init wrote).
    for (const Box& b : boxes) {
        PushConstants pc = basePush(0.0f);
        for (int i = 0; i < 3; ++i) {
            pc.camPos[i] = float(b.voxel[i]);
            pc.camFwd[i] = float(b.size[i]);
        }
        dispatch(cmd, GasSeed, pc, uint32_t(b.size[0] / 32), uint32_t(b.size[1] / 32), uint32_t(b.size[2] / 32));
    }
    computeBarrier(cmd);
    stampDetail(cmd, "gasseed");
    // Light changes near the camera, too (lava coming into view).
    // In the sinkhole, daylight fills the open air of the hole: it takes
    // longer to build up again when the window comes back over it.
    lightWindowFrames_ = std::max(lightWindowFrames_, config_.world == 1 ? 150 : 30);
}

bool Engine::mergeLightJob(LightJob& into, const LightJob& job) {
    // Same extent on two axes, touching or overlapping on the third.
    int differ = -1;
    for (int i = 0; i < 3; ++i) {
        if (into.voxel[i] == job.voxel[i] && into.size[i] == job.size[i]) continue;
        if (differ >= 0) return false;
        differ = i;
    }
    if (differ >= 0) {
        const int a0 = into.voxel[differ], a1 = a0 + into.size[differ] * 4;
        const int b0 = job.voxel[differ], b1 = b0 + job.size[differ] * 4;
        if (b0 > a1 || a0 > b1) return false;
        into.voxel[differ] = std::min(a0, b0);
        into.size[differ] = (std::max(a1, b1) - into.voxel[differ]) / 4;
    }
    into.stepsLeft = job.stepsLeft;
    return true;
}

void Engine::updateStreamStats() {
    uint32_t pending = 0;
    for (const ChunkBox& b : pending_) pending += uint32_t(b.size[0] * b.size[1] * b.size[2]);
    stats_.windowMoves = windowMoves_;
    stats_.pendingChunks = pending;
    stats_.storedChunks = store_.size();
    stats_.storedBytes = storeBytes_;
    stats_.mappedChunks = mapStore_.size();
    stats_.chunksSavedLastMove = lastPackCount_;
}

void Engine::generateWorld() {
    FVE_ZONE("GenerateWorld");
    vkDeviceWaitIdle(gpu_.device());
    for (uint32_t s = 0; s < kFramesInFlight; ++s) packPending_[s] = false;
    pending_.clear();
    lightJobs_.clear();
    gpu_.immediate([&](VkCommandBuffer cmd) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &descriptorSets_[waterCur_], 0,
                                nullptr);
        writeWindowUbo(cmd);
        // Generation wakes the bricks that hold liquid and puts gas to sleep
        // (occupancy passes); these start clean.
        vkCmdFillBuffer(cmd, activeList_.buffer, 0, VK_WHOLE_SIZE, 0u);
        vkCmdFillBuffer(cmd, gasActiveList_.buffer, 0, VK_WHOLE_SIZE, 0u);
        vkCmdFillBuffer(cmd, edits_.buffer, 0, VK_WHOLE_SIZE, 0u);
        vkCmdFillBuffer(cmd, audioGrid_.buffer, 0, VK_WHOLE_SIZE, 0u);
        vkCmdFillBuffer(cmd, audioProbe_.buffer, 0, VK_WHOLE_SIZE, 0u);
        computeBarrier(cmd);
        const uint32_t yz[2] = {1u, 1u};
        vkCmdUpdateBuffer(cmd, activeList_.buffer, 4, sizeof(yz), yz);
        vkCmdUpdateBuffer(cmd, gasActiveList_.buffer, 4, sizeof(yz), yz);
        vkCmdUpdateBuffer(cmd, edits_.buffer, 4, sizeof(yz), yz);
        computeBarrier(cmd);
    });
    // The whole window, box by box (each box's stored chunks fit the upload area).
    const int cellsY = dims_[1] / kChunk;
    const int run = std::max(1, config_.streamChunksPerFrame / cellsY);
    for (int x = 0; x < dims_[0] / kChunk; ++x) {
        for (int z = 0; z < dims_[2] / kChunk; z += run) {
            ChunkBox b{};
            b.cell[0] = origin_[0] / kChunk + x;
            b.cell[1] = origin_[1] / kChunk;
            b.cell[2] = origin_[2] / kChunk + z;
            b.size[0] = 1;
            b.size[1] = cellsY;
            b.size[2] = std::min(run, dims_[2] / kChunk - z);
            pending_.push_back(b);
        }
    }
    const int totalBoxes = int(pending_.size());
    if (config_.onLoadProgress) config_.onLoadProgress(LoadStep::World, 0, totalBoxes);
    while (!pending_.empty()) {
        gpu_.immediate([&](VkCommandBuffer cmd) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &descriptorSets_[waterCur_], 0,
                                    nullptr);
            generatePending(cmd, 0, true);
        });
        if (config_.onLoadProgress) config_.onLoadProgress(LoadStep::World, totalBoxes - int(pending_.size()), totalBoxes);
    }
    lightJobs_.clear();
    parity_ = 0;
    invalidateLight();
    updateStreamStats();
}

void Engine::recordFlowTick(VkCommandBuffer cmd, PushConstants& pc, uint32_t stampQuery, uint32_t slot,
                            bool firstTick, bool lastTick) {
    const uint32_t bx = uint32_t(dims_[0] / 8), by = uint32_t(dims_[1] / 8), bz = uint32_t(dims_[2] / 8);
    const uint32_t tx = uint32_t(dims_[0] / 32), ty = uint32_t(dims_[1] / 32), tz = uint32_t(dims_[2] / 32);
    pc.misc[1] = parity_;
    pc.misc[3] = tickIndex_;
    // Timestamps between the steps (the timed tick only; they sit after
    // barriers the tick has anyway, so they add none).
    const bool stamped = stampQuery != UINT32_MAX && flowPool_ != VK_NULL_HANDLE;
    auto stampFlow = [&](uint32_t i) {
        if (stamped) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, flowPool_, slot * kFlowStamps + i);
    };
    if (stamped) {
        vkCmdResetQueryPool(cmd, flowPool_, slot * kFlowStamps, kFlowStamps);
        flowStamped_[slot] = true;
    }
    stampFlow(0);

    // Reset the liquid list's count and side counter (word 3). The gas list
    // keeps last tick's count until the gas half, for the vents' budget.
    vkCmdFillBuffer(cmd, activeList_.buffer, 0, 4, 0u);
    vkCmdFillBuffer(cmd, activeList_.buffer, 12, 4, 0u);
    // Sound made this tick is counted afresh (audio_probe reads the last tick's).
    vkCmdFillBuffer(cmd, audioGrid_.buffer, 0, VK_WHOLE_SIZE, 0u);
    computeBarrier(cmd);

    // Terrain edits: the player's (uploaded by recordFrame), then the blasts
    // burning gas asked for last tick. They wake the bricks and tiles around
    // them, so this tick's lists pick those up.
    if (firstTick && editsThisFrame_ > 0) {
        pc.misc[0] = 0;
        dispatch(cmd, Edit, pc, editsThisFrame_, 1, 1);
    }
    pc.misc[0] = 1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_[Edit]);
    vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants), &pc);
    vkCmdDispatchIndirect(cmd, edits_.buffer, 0);
    pc.misc[0] = 0;
    computeBarrier(cmd);
    if (lastTick) {
        VkBufferCopy copy{0, VkDeviceSize(slot) * kReadbackBytes + kReadbackBlast, 48};
        vkCmdCopyBuffer(cmd, edits_.buffer, readback_.buffer, 1, &copy);
        computeBarrier(cmd);
    }
    vkCmdFillBuffer(cmd, edits_.buffer, 0, 4, 0u);
    computeBarrier(cmd);
    stampFlow(1);

    // Liquids (water and lava).
    dispatch(cmd, LiquidList, pc, groups(bx, 4), groups(by, 4), groups(bz, 4));
    computeBarrier(cmd);
    stampFlow(2);
    const VkDeviceSize half = VkDeviceSize(brickCount_) * sizeof(uint32_t);
    vkCmdFillBuffer(cmd, changed_.buffer, (1u - parity_) * half, half, 0u);
    computeBarrier(cmd);
    // One dispatch does the whole liquid tick, reading the current water
    // image and writing the other; then the two trade places.
    stampFlow(3);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_[LiquidSim]);
    pc.misc[0] = 0;
    vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants), &pc);
    vkCmdDispatchIndirect(cmd, activeList_.buffer, 0);
    computeBarrier(cmd);
    stampFlow(4);
    waterCur_ ^= 1u;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &descriptorSets_[waterCur_], 0,
                            nullptr);
    // Sand and mud fall, on the same bricks (woken by digs, blasts, water and
    // their own moves), reading and writing the liquids' result.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_[Sand]);
    vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants), &pc);
    vkCmdDispatchIndirect(cmd, activeList_.buffer, 0);
    computeBarrier(cmd);

    if (stampQuery != UINT32_MAX) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, stampQuery + QuerySim);
    }

    // Gases. Runs after the liquids so this tick's steam is picked up now.
    pc.misc[0] = 0;
    vkCmdFillBuffer(cmd, gasActiveList_.buffer, 0, 4, 0u);
    vkCmdFillBuffer(cmd, gasActiveList_.buffer, 12, 4, 0u);
    computeBarrier(cmd);
    dispatch(cmd, GasList, pc, groups(tx, 4), groups(ty, 4), groups(tz, 4));
    computeBarrier(cmd);
    stampFlow(5);
    const VkDeviceSize gasHalf = VkDeviceSize(gasTileCount_) * sizeof(uint32_t);
    vkCmdFillBuffer(cmd, gasChanged_.buffer, (1u - parity_) * gasHalf, gasHalf, 0u);
    computeBarrier(cmd);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_[GasSim]);
    for (uint32_t pass = 0; pass < 2; ++pass) {
        pc.misc[0] = pass;
        vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants), &pc);
        vkCmdDispatchIndirect(cmd, gasActiveList_.buffer, 0);
        computeBarrier(cmd);
        stampFlow(6 + pass);
    }
    pc.misc[0] = 0;
    // Plants, in a box around the camera (counted with the gases).
    if (config_.plantSpeed > 0) {
        PushConstants plants = pc;
        const int full[3] = {dims_[0] / 4, dims_[1] / 4, dims_[2] / 4};
        int size[3];
        for (int i = 0; i < 3; ++i) {
            // Full height in the caves (64 m); a tall window (the sinkhole) keeps it to 64 m too.
            size[i] = std::min(i == 1 ? 80 : config_.plantWindowCells, full[i]);
            const int lo = std::clamp(int(plantCentre_[i]) / 4 - size[i] / 2, 0, full[i] - size[i]);
            plants.sonar[i] = float(lo);
            plants.camFwd[i] = float(size[i]);
        }
        plants.misc[0] = 0;
        const uint32_t cells = uint32_t(size[0]) * uint32_t(size[1]) * uint32_t(size[2]);
        for (int k = 0; k < config_.plantSpeed; ++k) {
            plants.misc[3] = tickIndex_ * uint32_t(config_.plantSpeed) + uint32_t(k);
            dispatch(cmd, Plants, plants, groups(cells, 64), 1, 1);
            computeBarrier(cmd);
        }
    }
    if (stampQuery != UINT32_MAX) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, stampQuery + QueryGas);
    }
    parity_ ^= 1u;
    ++tickIndex_;
}

void Engine::recordAudioProbe(VkCommandBuffer cmd, PushConstants& pc, const CameraState& camera, uint32_t slot) {
    // Points the sound system asked about this frame (w < 0: unused).
    float queries[kAudioQueries * 4];
    probedAudio_[slot].clear();
    for (uint32_t i = 0; i < kAudioQueries; ++i) {
        const bool used = i < audioQueries_.size();
        for (int k = 0; k < 3; ++k) queries[i * 4 + k] = used ? audioQueries_[i].position[k] - float(origin_[k]) : 0.0f;
        queries[i * 4 + 3] = used ? 0.0f : -1.0f;
        if (used) probedAudio_[slot].push_back(audioQueries_[i].id);
    }
    vkCmdFillBuffer(cmd, audioProbe_.buffer, 0, 16, 0u);
    vkCmdUpdateBuffer(cmd, audioProbe_.buffer, kProbeQueriesOffset, sizeof(queries), queries);
    computeBarrier(cmd);
    PushConstants probe = pc;
    for (int i = 0; i < 3; ++i) probe.camPos[i] = camera.position[i];
    // Step 3 (first, a few runs): the sound field spreads from the listener.
    // Step 0: the reverb rays bounce; 1: which bounces the listener sees, and
    // the sounding cells; 2: ways round corners (see audio_probe.comp).
    probe.misc[0] = 3;
    for (int i = 0; i < kSoundFieldRuns; ++i) {
        dispatch(cmd, AudioProbe, probe, groups(kSoundFieldCells, 64), 1, 1);
        computeBarrier(cmd);
    }
    const uint32_t steps[3] = {kAudioRays, kAudioRays * kAudioBounces + kAudioWindow * kAudioWindow * kAudioWindow,
                               kAudioMaxEmitters + kAudioQueries};
    for (uint32_t s = 0; s < 3; ++s) {
        probe.misc[0] = s;
        dispatch(cmd, AudioProbe, probe, groups(steps[s], 64), 1, 1);
        computeBarrier(cmd);
    }
    VkBufferCopy copy{0, VkDeviceSize(slot) * kReadbackBytes + kReadbackAudio, kProbeBytes};
    vkCmdCopyBuffer(cmd, audioProbe_.buffer, readback_.buffer, 1, &copy);
    computeBarrier(cmd);
}

void Engine::setAudioQueries(const std::vector<AudioQuery>& queries) {
    audioQueries_.assign(queries.begin(),
                         queries.begin() + std::min<ptrdiff_t>(ptrdiff_t(queries.size()), kAudioQueries));
}

void Engine::readAudio(uint32_t slot) {
    const uint8_t* back = static_cast<const uint8_t*>(readback_.mapped) + slot * kReadbackBytes + kReadbackAudio;
    AudioView& a = audio_;
    a.valid = true;
    a.listener[0] = a.listener[1] = a.listener[2] = 0.0f;
    uint32_t header[4];
    std::memcpy(header, back, sizeof(header));
    a.rays.resize(kAudioRays);
    for (uint32_t i = 0; i < kAudioRays; ++i) {
        float r[4];
        std::memcpy(r, back + 16 + i * 16, sizeof(r));
        a.rays[i].distance = r[0];
        a.rays[i].material = uint32_t(r[1] + 0.5f);
        a.rays[i].water = r[2] > 0.5f;
    }
    auto unpackPath = [](const uint32_t w[2]) {
        AudioPath p;
        std::memcpy(&p.length, &w[0], sizeof(float));
        for (int k = 0; k < 3; ++k) p.dir[k] = float((w[1] >> (6 * k)) & 63u) / 63.0f * 2.0f - 1.0f;
        p.turns = int((w[1] >> 18) & 15u);
        p.legRock = float(w[1] >> 22) / 10.0f;
        return p;
    };
    a.queries.clear();
    for (size_t i = 0; i < probedAudio_[slot].size(); ++i) {
        float q[4];
        uint32_t qp[2];
        std::memcpy(q, back + kProbeQueriesOffset + i * 16, sizeof(q));
        std::memcpy(qp, back + kProbeQueryPathsOffset + i * 16, sizeof(qp));
        AudioQueryResult r;
        r.id = probedAudio_[slot][i];
        r.rock = q[3];
        r.path = unpackPath(qp);
        a.queries.push_back(r);
    }
    a.emitters.clear();
    const uint32_t n = std::min(header[0], kAudioMaxEmitters);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* e = back + kProbeEmittersOffset + i * 48;
        AudioEmitter em;
        float pos[4];
        uint32_t counts[8];
        std::memcpy(pos, e, sizeof(pos));
        std::memcpy(counts, e + 16, sizeof(counts));
        for (int k = 0; k < 3; ++k) em.position[k] = pos[k] + float(slotOrigin_[slot][k]);
        em.rock = pos[3];
        for (int k = 0; k < AudioEmitter::kChannels; ++k) em.amount[k] = float(counts[k]);
        em.path = unpackPath(&counts[6]);
        a.emitters.push_back(em);
    }
    a.bounces.resize(kAudioRays * kAudioBounces);
    for (uint32_t i = 0; i < kAudioRays * kAudioBounces; ++i) {
        float b[8];
        std::memcpy(b, back + kProbeBouncesOffset + i * 32, sizeof(b));
        AudioBounce& o = a.bounces[i];
        o.used = b[7] > 0.5f;
        for (int k = 0; k < 3; ++k) o.at[k] = b[k];
        o.path = b[3];
        o.energy = b[4];
        o.material = uint32_t(b[5] + 0.5f);
        o.back = b[6];
    }
}

// Bounce light (shaders/bounce.glsl): cells near surfaces cast their rays
// into the cache's leaves, then each coarser level pools the one below.
void Engine::recordBounce(VkCommandBuffer cmd, const PushConstants& base) {
    PushConstants pc = base;
    const uint32_t lx = uint32_t(dims_[0] / 4), ly = uint32_t(dims_[1] / 4), lz = uint32_t(dims_[2] / 4);
    dispatch(cmd, BounceTrace, pc, groups(lx, 4), groups(ly, 4), groups(lz, 4));
    computeBarrier(cmd);
    for (uint32_t level = 0; level < 3; ++level) {
        pc.misc[0] = level;
        const uint32_t s = level + 1;
        dispatch(cmd, BounceReduce, pc, groups(lx >> s, 4), groups(ly >> s, 4), groups(lz >> s, 4));
        computeBarrier(cmd);
    }
}

void Engine::recordLight(VkCommandBuffer cmd, PushConstants& pc, const CameraState& camera) {
    // An even number of ping-pong steps so the result lands in lightA.
    // After generation or an edit: the whole volume until converged. While
    // flows change the light: a window around the camera. Otherwise nothing.
    const int lx = dims_[0] / 4, ly = dims_[1] / 4, lz = dims_[2] / 4;
    int steps = 0;
    int offset[3] = {0, 0, 0};
    int size[3] = {lx, ly, lz};
    if (lightStepsLeft_ > 0) {
        steps = std::min(config_.lightIterations, lightStepsLeft_);
        lightStepsLeft_ -= steps;
    } else if (lightWindowFrames_ > 0) {
        --lightWindowFrames_;
        steps = config_.lightWindowSteps;
        const int full[3] = {lx, ly, lz};
        for (int i = 0; i < 3; ++i) {
            size[i] = std::min(config_.lightWindowCells, full[i]);
            const int centre = int(camera.position[i]) / 4;
            offset[i] = std::clamp(centre - size[i] / 2, 0, full[i] - size[i]);
        }
    }
    stats_.lightWindow = steps > 0 && lightStepsLeft_ == 0;
    for (int i = 0; i < 3; ++i) {
        pc.sonar[i] = float(offset[i]);
    }
    for (int i = 0; i < steps; ++i) {
        pc.misc[1] = uint32_t(i & 1);
        dispatch(cmd, LightPropagate, pc, groups(uint32_t(size[0]), 4), groups(uint32_t(size[1]), 4),
                 groups(uint32_t(size[2]), 4));
        computeBarrier(cmd);
    }
    // Boxes the window just generated: light spreads into them from their
    // own lava and from around. The whole-volume pass covers them anyway.
    if (lightStepsLeft_ > 0) lightJobs_.clear();
    const int full[3] = {lx, ly, lz};
    for (LightJob& job : lightJobs_) {
        int lo[3], hi[3];
        bool empty = false;
        for (int i = 0; i < 3; ++i) {
            lo[i] = std::max(0, floorDiv(job.voxel[i] - origin_[i], 4));
            hi[i] = std::min(full[i], floorDiv(job.voxel[i] - origin_[i], 4) + job.size[i]);
            empty = empty || hi[i] <= lo[i];
        }
        // Four steps a frame per box (24 frames each), so a run of boxes
        // spreads its light cost instead of stacking it.
        const int n = std::min(4, job.stepsLeft) & ~1;
        job.stepsLeft = empty ? 0 : job.stepsLeft - n;
        if (empty) continue;
        for (int i = 0; i < 3; ++i) pc.sonar[i] = float(lo[i]);
        for (int i = 0; i < n; ++i) {
            pc.misc[1] = uint32_t(i & 1);
            dispatch(cmd, LightPropagate, pc, groups(uint32_t(hi[0] - lo[0]), 4), groups(uint32_t(hi[1] - lo[1]), 4),
                     groups(uint32_t(hi[2] - lo[2]), 4));
            computeBarrier(cmd);
        }
    }
    lightJobs_.erase(std::remove_if(lightJobs_.begin(), lightJobs_.end(), [](const LightJob& j) { return j.stepsLeft <= 0; }),
                     lightJobs_.end());
    for (int i = 0; i < 3; ++i) {
        pc.sonar[i] = 0.0f;
    }
}

void Engine::recordFrame(VkCommandBuffer cmd, uint32_t slot, const CameraState& worldCamera, float timeSeconds,
                         int simTicks) {
    FVE_ZONE("RecordFrame");
    ++frameIndex_;
    lastTicks_[slot] = simTicks;
    const uint32_t q = slot * QueryCount;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &descriptorSets_[waterCur_], 0, nullptr);

    if (queryPool_ != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(cmd, queryPool_, q, QueryCount);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queryPool_, q + QueryStart);
    }

    // Streaming: the window follows the camera; new ground is generated a
    // box a frame. From here on positions go to the GPU in window voxels.
    const auto cpuStart = std::chrono::steady_clock::now();
    detailSlot_ = slot;
    detailCount_[slot] = 0;
    detailOn_ = true;
    if (detailPool_ != VK_NULL_HANDLE) vkCmdResetQueryPool(cmd, detailPool_, slot * kDetailStamps, kDetailStamps);
    stampDetail(cmd, "start");
    collectPack(slot);
    // A frame that moves the window packs, fills and queues; every frame
    // generates one box (a column of chunks) while any are waiting.
    streamWindow(cmd, slot, worldCamera.position);
    generatePending(cmd, slot, false);
    stampDetail(cmd, "end");
    detailOn_ = false;
    stats_.streamCpuMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpuStart).count();
    for (int i = 0; i < 3; ++i) slotOrigin_[slot][i] = origin_[i];
    CameraState camera = worldCamera;
    for (int i = 0; i < 3; ++i) {
        camera.position[i] -= float(origin_[i]);
        camera.sonarOrigin[i] -= float(origin_[i]);
    }
    for (int i = 0; i < 3; ++i) plantCentre_[i] = camera.position[i];
    if (queryPool_ != VK_NULL_HANDLE) {
        computeBarrier(cmd);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, q + QueryStream);
    }

    PushConstants pc = basePush(timeSeconds);

    // Flows: fixed-rate ticks decided by the caller. The liquid and gas
    // halves are timed separately, summed over this frame's ticks.
    const bool timed = queryPool_ != VK_NULL_HANDLE;
    // Player edits and charges go up with the frame's commands. Edits wait
    // for a frame that runs a flow tick.
    computeBarrier(cmd);
    editsThisFrame_ = 0;
    if (simTicks > 0 && !pendingEdits_.empty()) {
        struct GpuEdit {
            float posRadius[4];
            uint32_t info[4];
        };
        static_assert(sizeof(GpuEdit) == kEditEntryBytes);
        std::vector<GpuEdit> upload;
        const size_t n = std::min<size_t>(pendingEdits_.size(), kMaxCpuEdits);
        for (size_t i = 0; i < n; ++i) {
            const EditRequest& e = pendingEdits_[i];
            // The octants of a big blast (2..8 follow 1) share one seed, so
            // their ragged edges meet.
            if (!(e.kind == EditRequest::Blast && e.direction > 1)) editSeed_ = editSeed_ * 1664525u + 1013904223u;
            upload.push_back({{e.centre[0] - float(origin_[0]), e.centre[1] - float(origin_[1]),
                               e.centre[2] - float(origin_[2]), e.radius},
                              {uint32_t(e.kind), editSeed_, std::clamp(e.chance, 1u, 255u), e.direction}});
        }
        pendingEdits_.erase(pendingEdits_.begin(), pendingEdits_.begin() + ptrdiff_t(n));
        vkCmdUpdateBuffer(cmd, edits_.buffer, kCpuEditsOffset, upload.size() * sizeof(GpuEdit), upload.data());
        editsThisFrame_ = uint32_t(n);
        // New space changes the light near the camera (scraping moss off,
        // a grazer's bite, opens none: no need to wake the light).
        if (std::any_of(upload.begin(), upload.end(), [](const GpuEdit& g) { return g.info[0] != uint32_t(EditRequest::Scrub); })) {
            lightWindowFrames_ = std::max(lightWindowFrames_, 90);
        }
    }
    {
        uint32_t info[4] = {uint32_t(std::min<size_t>(charges_.size(), kMaxCharges)), crosshair_ ? 1u : 0u, 0u, 0u};
        float centres[kMaxCharges * 4] = {};
        for (uint32_t i = 0; i < info[0]; ++i) {
            for (int k = 0; k < 3; ++k) centres[i * 4 + k] = charges_[i].centre[k] - float(origin_[k]);
            centres[i * 4 + 3] = charges_[i].blink + (charges_[i].big ? 2.0f : 0.0f);
        }
        vkCmdUpdateBuffer(cmd, edits_.buffer, kChargeInfoOffset, sizeof(info), info);
        const float vehicle[8] = {vehicle_.position[0] - float(origin_[0]), vehicle_.position[1] - float(origin_[1]),
                                  vehicle_.position[2] - float(origin_[2]), vehicle_.yaw,
                                  vehicle_.drillPitch, vehicle_.drillSpin, vehicle_.visible ? 1.0f : 0.0f,
                                  vehicle_.lights ? 1.0f : 0.0f};
        vkCmdUpdateBuffer(cmd, edits_.buffer, kVehicleOffset, sizeof(vehicle), vehicle);
        modelGpu_.upload(cmd, modelInstances_, origin_);
        // Spot lights, in window voxels.
        struct GpuSpots {
            uint32_t count[4];
            float data[kMaxSpots * 12];
        } gs{};
        gs.count[0] = uint32_t(std::min<size_t>(spots_.size(), kMaxSpots));
        for (uint32_t i = 0; i < gs.count[0]; ++i) {
            const SpotLight& l = spots_[i];
            float* d = gs.data + i * 12;
            for (int k = 0; k < 3; ++k) {
                d[k] = l.position[k] - float(origin_[k]);
                d[4 + k] = l.direction[k];
                d[8 + k] = l.colour[k];
            }
            d[3] = l.range;
            d[7] = std::cos(l.outerAngle);
            d[11] = std::cos(l.innerAngle);
        }
        vkCmdUpdateBuffer(cmd, edits_.buffer, kSpotsOffset, sizeof(gs), &gs);
        // The beacon list is found again each frame (beacon_list.comp).
        const uint32_t noBeacons[4] = {0u, 0u, 0u, 0u};
        vkCmdUpdateBuffer(cmd, edits_.buffer, kBeaconsOffset, sizeof(noBeacons), noBeacons);
        const float breath[4] = {breath_.exposure, breath_.health, breath_.down, breath_.cough};
        vkCmdUpdateBuffer(cmd, edits_.buffer, kBreathOffset, sizeof(breath), breath);
        if (info[0] > 0) {
            vkCmdUpdateBuffer(cmd, edits_.buffer, kChargesOffset, info[0] * 16, centres);
        }
    }
    computeBarrier(cmd);

    for (int i = 0; i < simTicks; ++i) {
        recordFlowTick(cmd, pc, (timed && i == simTicks - 1) ? q : UINT32_MAX, slot, i == 0, i == simTicks - 1);
    }
    // Read back the gas cell of every charge, so fire can set it off.
    probedCharges_[slot].clear();
    if (!charges_.empty()) {
        std::vector<VkBufferImageCopy> regions;
        for (size_t i = 0; i < charges_.size() && i < kMaxCharges; ++i) {
            const ChargeView& c = charges_[i];
            VkBufferImageCopy r{};
            r.bufferOffset = VkDeviceSize(slot) * kReadbackBytes + kReadbackCharges + i * 4;
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            int cell[3];
            for (int k = 0; k < 3; ++k) {
                cell[k] = std::clamp(int32_t(std::floor(c.centre[k] - float(origin_[k]))) / 4, 0, dims_[k] / 4 - 1);
            }
            r.imageOffset = {physical(cell[0], 0, 4), cell[1], physical(cell[2], 2, 4)};
            r.imageExtent = {1, 1, 1};
            regions.push_back(r);
            probedCharges_[slot].push_back(c.id);
        }
        vkCmdCopyImageToBuffer(cmd, gasA_.image, VK_IMAGE_LAYOUT_GENERAL, readback_.buffer, uint32_t(regions.size()),
                               regions.data());
    }
    // The air at the probe (the player's head), for breathing.
    airProbed_[slot] = false;
    {
        int cell[3];
        bool inside = true;
        for (int k = 0; k < 3; ++k) {
            cell[k] = int(std::floor(airProbe_[k] - float(origin_[k]))) / 4;
            if (airProbe_[k] < float(origin_[k]) || cell[k] >= dims_[k] / 4) inside = false;
        }
        if (inside) {
            VkBufferImageCopy r{};
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            r.imageOffset = {physical(cell[0], 0, 4), physical(cell[1], 1, 4), physical(cell[2], 2, 4)};
            r.imageExtent = {1, 1, 1};
            r.bufferOffset = VkDeviceSize(slot) * kReadbackBytes + kReadbackAir;
            vkCmdCopyImageToBuffer(cmd, gasA_.image, VK_IMAGE_LAYOUT_GENERAL, readback_.buffer, 1, &r);
            r.bufferOffset += 4;
            vkCmdCopyImageToBuffer(cmd, spore_.image, VK_IMAGE_LAYOUT_GENERAL, readback_.buffer, 1, &r);
            airProbed_[slot] = true;
        }
    }
    if (simTicks > 0) {
        VkBufferCopy copies[2] = {{0, VkDeviceSize(slot) * kReadbackBytes, 16},
                                  {0, VkDeviceSize(slot) * kReadbackBytes + 16, 16}};
        vkCmdCopyBuffer(cmd, activeList_.buffer, readback_.buffer, 1, &copies[0]);
        vkCmdCopyBuffer(cmd, gasActiveList_.buffer, readback_.buffer, 1, &copies[1]);
    }
    if (timed && simTicks == 0) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, q + QuerySim);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, q + QueryGas);
    }

    recordAudioProbe(cmd, pc, camera, slot);
    if (timed) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, q + QueryAudio);

    // The voxels around the player for the CPU's collision.
    {
        PushConstants near = pc;
        for (int i = 0; i < 3; ++i) {
            const int lo = int(std::floor(nearbyCentre_[i])) - Nearby::kSize[i] / 2;
            nearbyOrigin_[slot][i] = lo;
            near.camPos[i] = float(lo - origin_[i]);
            near.camFwd[i] = float(Nearby::kSize[i]);
        }
        near.misc[1] = uint32_t(kPlayerBoxBase + kNearbyWords * slot);
        dispatch(cmd, NearbyCopy, near, groups(uint32_t(Nearby::kSize[0] / 4), 4), groups(uint32_t(Nearby::kSize[1]), 4),
                 groups(uint32_t(Nearby::kSize[2]), 4));
        // And the smaller boxes round the cave creatures (each its own
        // stretch of the buffer, so no barrier between them).
        creatureOrigins_[slot].clear();
        for (size_t b = 0; b < creatureCentres_.size() && b < size_t(kCreatureBoxes); ++b) {
            std::array<int, 3> lo{};
            for (int i = 0; i < 3; ++i) {
                lo[size_t(i)] = int(std::floor(creatureCentres_[b][size_t(i)])) - kCreatureBox[i] / 2;
                near.camPos[i] = float(lo[size_t(i)] - origin_[i]);
                near.camFwd[i] = float(kCreatureBox[i]);
            }
            near.misc[1] = uint32_t(kCreatureBoxBase + kCreatureBoxWords * (slot * kCreatureBoxes + b));
            dispatch(cmd, NearbyCopy, near, groups(uint32_t(kCreatureBox[0] / 4), 4), groups(uint32_t(kCreatureBox[1]), 4),
                     groups(uint32_t(kCreatureBox[2]), 4));
            creatureOrigins_[slot].push_back(lo);
        }
        computeBarrier(cmd);
        nearbyRecorded_[slot] = true;
    }

    // Sonar map: the shell swept from where it was last frame to where it is.
    if (camera.sonarRadius > 0.0f) {
        bool samePulse = camera.sonarRadius >= scanRadius_;
        for (int i = 0; i < 3; ++i) samePulse = samePulse && worldCamera.sonarOrigin[i] == scanOrigin_[i];
        const float r0 = samePulse ? scanRadius_ : 0.0f;
        const float r1 = std::min(camera.sonarRadius, camera.sonarRange + 2.0f);
        if (r1 > r0) {
            PushConstants scan = pc;
            int lo[3], size[3];
            for (int i = 0; i < 3; ++i) {
                lo[i] = std::max(0, int(std::floor((camera.sonarOrigin[i] - r1) / 4.0f)));
                const int hi = std::min(dims_[i] / 4, int(std::ceil((camera.sonarOrigin[i] + r1) / 4.0f)) + 1);
                size[i] = std::max(0, hi - lo[i]);
                scan.camPos[i] = float(lo[i]);
                scan.camFwd[i] = float(size[i]);
                scan.sonar[i] = camera.sonarOrigin[i];
            }
            scan.sonar[3] = r1;
            scan.camUp[0] = r0;
            scan.camUp[1] = camera.sonarRange;
            if (size[0] > 0 && size[1] > 0 && size[2] > 0) {
                dispatch(cmd, SonarScan, scan, groups(uint32_t(size[0]), 4), groups(uint32_t(size[1]), 4),
                         groups(uint32_t(size[2]), 4));
                computeBarrier(cmd);
            }
        }
        scanRadius_ = std::max(r1, r0);
        for (int i = 0; i < 3; ++i) scanOrigin_[i] = worldCamera.sonarOrigin[i];
    } else {
        scanRadius_ = 0.0f;
    }
    probeRecorded_[slot] = true;
    recordLight(cmd, pc, camera);
    if (queryPool_ != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, q + QueryBounce);
    }
    if (camera.bounce && !mapView_.open) {
        PushConstants b = pc;
        for (int i = 0; i < 3; ++i) b.camPos[i] = camera.position[i];
        b.misc[1] = camera.horror ? 4u : 0u;
        recordBounce(cmd, b);
    }
    if (queryPool_ != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, q + QueryLight);
    }

    // Ray march into the output image.
    imageLayoutBarrier(cmd, output_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                       VK_ACCESS_SHADER_WRITE_BIT);
    for (int i = 0; i < 3; ++i) {
        pc.camPos[i] = camera.position[i];
        pc.camFwd[i] = camera.forward[i];
        pc.camRight[i] = camera.right[i];
        pc.camUp[i] = camera.up[i];
    }
    pc.camFwd[3] = camera.tanHalfFov;
    pc.camRight[3] = camera.aspect;
    pc.params[3] = camera.lamp ? 1.0f : 0.0f;
    pc.misc[0] = uint32_t(std::max(0.0f, camera.sonarRange));
    pc.misc[1] = (camera.gasFog ? 1u : 0u) | (camera.sonarXray ? 2u : 0u) | (camera.horror ? 4u : 0u) |
                 (camera.noDust ? 8u : 0u) | (camera.noMotes ? 16u : 0u) | (camera.prepass ? 32u : 0u) |
                 (camera.bounce ? 64u : 0u);
    pc.dims[3] = int32_t(std::max(0.0f, camera.microRadius));
    for (int i = 0; i < 3; ++i) {
        pc.sonar[i] = camera.sonarOrigin[i];
    }
    pc.sonar[3] = camera.sonarRadius;
    if (mapView_.open) {
        // The map instead of the view: an orbit camera around the player.
        PushConstants map = pc;
        const float cp = std::cos(mapView_.pitch), sp = std::sin(mapView_.pitch);
        const float cy = std::cos(mapView_.yaw), sy = std::sin(mapView_.yaw);
        const float fwd[3] = {sy * cp, sp, cy * cp};
        const float right[3] = {cy, 0.0f, -sy};
        const float up[3] = {fwd[1] * right[2] - fwd[2] * right[1], fwd[2] * right[0] - fwd[0] * right[2],
                             fwd[0] * right[1] - fwd[1] * right[0]};
        for (int i = 0; i < 3; ++i) {
            map.camPos[i] = camera.position[i] - fwd[i] * mapView_.distance;
            map.camFwd[i] = fwd[i];
            map.camRight[i] = right[i];
            map.camUp[i] = up[i];
            map.sonar[i] = camera.position[i];
        }
        map.sonar[3] = camera.position[1] + mapView_.cutAbove;
        dispatch(cmd, MapView, map, groups((config_.renderWidth + 1) / 2, 8), groups((config_.renderHeight + 1) / 2, 8), 1);  // 2x2 pixels a ray
    } else {
        if (!camera.abVariantB) {
            // The beacons near the camera, for the traced shadows.
            PushConstants list = pc;
            const int reach = int(std::ceil(kBeaconListM / config_.voxelSize / 4.0f));
            int size[3];
            for (int i = 0; i < 3; ++i) {
                const int c = int(std::floor(camera.position[i] / 4.0f));
                const int lo = std::max(0, c - reach);
                const int hi = std::min(dims_[i] / 4, c + reach + 1);
                size[i] = std::max(0, hi - lo);
                list.camPos[i] = float(lo);
                list.camFwd[i] = float(size[i]);
            }
            if (size[0] > 0 && size[1] > 0 && size[2] > 0) {
                dispatch(cmd, BeaconList, list, groups(uint32_t(size[0]), 4), groups(uint32_t(size[1]), 4),
                         groups(uint32_t(size[2]), 4));
            }
        }
        if (!camera.abVariantB && config_.world == 1) {
            // The sun's shadow map over the sinkhole, for the shafts of sun.
            dispatch(cmd, SunShadow, pc, kSunMapRes / 8, kSunMapRes / 8, 1);
        }
        if (!spots_.empty()) {
            // Shadow maps for the spot lights, then the march.
            dispatch(cmd, SpotShadow, pc, kSpotShadowRes / 8, kSpotShadowRes / 8,
                     uint32_t(std::min<size_t>(spots_.size(), kMaxSpots)));
            computeBarrier(cmd);
        }
        computeBarrier(cmd);
        if (camera.prepass) {
            // Where each block of rays can start (march_pre.comp): bricks near
            // anything, then one brick walk per block corner.
            dispatch(cmd, OccNear, pc, groups(uint32_t(dims_[0] / 8), 4), groups(uint32_t(dims_[1] / 8), 4),
                     groups(uint32_t(dims_[2] / 8), 4));
            computeBarrier(cmd);
            PushConstants pre = pc;
            pre.misc[2] = config_.renderWidth;
            pre.misc[3] = config_.renderHeight;
            dispatch(cmd, MarchPre, pre, groups(groups(config_.renderWidth, kMarchBlock) + 1, 8),
                     groups(groups(config_.renderHeight, kMarchBlock) + 1, 8), 1);
            computeBarrier(cmd);
        }
        dispatch(cmd, camera.abVariantB ? MarchB : March, pc, groups(config_.renderWidth, 8),
                 groups(config_.renderHeight, 8), 1);
    }
    if (overlayLines_ > 0) {
        computeBarrier(cmd);
        const uint32_t w = std::min(config_.renderWidth, kOverlayLineLength * 12 + 32);
        const uint32_t h = std::min(config_.renderHeight, overlayLines_ * 20 + 32);
        dispatch(cmd, Overlay, pc, groups(w, 8), groups(h, 8), 1);
    }
    imageLayoutBarrier(cmd, output_.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    if (queryPool_ != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, q + QueryMarch);
    }
    timestampsValid_[slot] = queryPool_ != VK_NULL_HANDLE;
    computeBarrier(cmd);
    VkBufferCopy pickCopy{kPickOffset, VkDeviceSize(slot) * kReadbackBytes + kReadbackPick, 32};
    vkCmdCopyBuffer(cmd, edits_.buffer, readback_.buffer, 1, &pickCopy);
    // The beacons near the camera, for the cave creatures (window voxels).
    VkBufferCopy beaconCopy{kBeaconsOffset, VkDeviceSize(slot) * kReadbackBytes + kReadbackBeacons, 16 + kMaxBeacons * 16};
    vkCmdCopyBuffer(cmd, edits_.buffer, readback_.buffer, 1, &beaconCopy);
    for (int i = 0; i < 3; ++i) beaconOrigin_[slot][i] = origin_[i];
    beaconsRecorded_[slot] = true;
}

// The moss ring and the beacon list, for the cave creatures (src/ecology.h).
void Engine::readEcology(uint32_t slot) {
    const auto* ring = static_cast<const volatile uint32_t*>(nearbyBuffer_.mapped);
    const uint32_t written = ring[0];
    ecoFeed_.written = written;
    ecoFeed_.mossVisits = ring[1];
    ecoFeed_.fresh.clear();
    // The GPU may still be writing the newest entries (another frame is in
    // flight): an entry whose check word does not match is skipped.
    uint32_t from = ecoRead_;
    if (written - from > kEcoRingSize) from = written - kEcoRingSize;
    for (uint32_t seq = from; seq != written; ++seq) {
        const volatile uint32_t* e = ring + 4 + (seq % kEcoRingSize) * 4;
        const uint32_t x = e[0], y = e[1], z = e[2], check = e[3];
        if (check != ((x * 73856093u) ^ (y * 19349663u) ^ (z * 83492791u) ^ (seq * 2654435761u))) continue;
        ecoFeed_.fresh.push_back({{int(x), int(y), int(z)}});
    }
    ecoRead_ = written;
    if (beaconsRecorded_[slot]) {
        beaconsRecorded_[slot] = false;
        const uint8_t* back = static_cast<const uint8_t*>(readback_.mapped) + slot * kReadbackBytes + kReadbackBeacons;
        uint32_t count = 0;
        std::memcpy(&count, back, 4);
        count = std::min(count, kMaxBeacons);
        ecoFeed_.beacons.clear();
        for (uint32_t b = 0; b < count; ++b) {
            float v[4];
            std::memcpy(v, back + 16 + b * 16, 16);
            ecoFeed_.beacons.push_back({v[0] + float(beaconOrigin_[slot][0]), v[1] + float(beaconOrigin_[slot][1]),
                                        v[2] + float(beaconOrigin_[slot][2])});
        }
    }
    ecoFeed_.valid = true;
}

void Engine::collectStats(uint32_t slot) {
    const int ticks = lastTicks_[slot];
    collectPack(slot);
    updateStreamStats();
    if (nearbyRecorded_[slot]) {
        nearbyRecorded_[slot] = false;
        const auto* base = static_cast<const uint8_t*>(nearbyBuffer_.mapped);
        const auto* bytes = base + (kPlayerBoxBase + kNearbyWords * slot) * 4;
        nearby_.cells.assign(bytes, bytes + kNearbyWords * 4);
        for (int i = 0; i < 3; ++i) nearby_.origin[i] = nearbyOrigin_[slot][i];
        nearby_.valid = true;
        creatureBoxes_.resize(creatureOrigins_[slot].size());
        for (size_t b = 0; b < creatureBoxes_.size(); ++b) {
            Nearby& box = creatureBoxes_[b];
            const auto* cb = base + (kCreatureBoxBase + kCreatureBoxWords * (slot * kCreatureBoxes + b)) * 4;
            box.cells.assign(cb, cb + kCreatureBoxWords * 4);
            for (int i = 0; i < 3; ++i) {
                box.origin[i] = creatureOrigins_[slot][b][size_t(i)];
                box.size[i] = kCreatureBox[i];
            }
            box.valid = true;
        }
    }
    readEcology(slot);
    if (probeRecorded_[slot]) readAudio(slot);
    stats_.simTicks = ticks;
    stats_.lightStepsLeft = lightStepsLeft_;
    const uint8_t* back = static_cast<const uint8_t*>(readback_.mapped) + slot * kReadbackBytes;
    {
        float p[8];
        std::memcpy(p, back + kReadbackPick, sizeof(p));
        pick_.valid = p[3] >= 0.0f && p[7] < 1e29f;
        pick_.material = pick_.valid ? uint32_t(p[3] + 0.5f) : 0u;
        for (int i = 0; i < 3; ++i) {
            pick_.position[i] = p[i] + float(slotOrigin_[slot][i]);
            pick_.normal[i] = p[4 + i];
        }
        pick_.distance = p[7];
        air_.valid = airProbed_[slot];
        if (air_.valid) {
            const uint8_t* a = back + kReadbackAir;
            air_.steam = float(a[0]) / 255.0f;
            air_.toxic = float(a[1]) / 255.0f;
            air_.explosive = float(a[2]) / 255.0f;
            air_.flame = float(a[3]) / 255.0f;
            air_.spores = float(a[4]) / 255.0f;
        }
        chargeFire_.clear();
        for (size_t i = 0; i < probedCharges_[slot].size(); ++i) {
            chargeFire_.push_back({probedCharges_[slot][i], float(back[kReadbackCharges + i * 4 + 3]) / 255.0f});
        }
    }
    if (ticks > 0) {
        uint32_t words[12];
        std::memcpy(words, back, sizeof(words));
        stats_.activeBricks = words[0];
        stats_.materialChanges = words[3];
        stats_.activeGasTiles = words[4];
        stats_.fireTiles = words[7];
        stats_.gasBlasts = words[8];
        std::memcpy(stats_.firstGasBlast, back + kReadbackBlast + 16, sizeof(stats_.firstGasBlast));
        for (int i = 0; i < 3; ++i) stats_.firstGasBlast[i] += float(slotOrigin_[slot][i]);
        // Lava moving or gas drifting or burning changes the light: keep the
        // window around the camera updating for a while after the last change.
        if (stats_.materialChanges > 0 || stats_.fireTiles > 0 || stats_.activeGasTiles > 0) {
            lightWindowFrames_ = 90;
        }
    }
    if (!timestampsValid_[slot]) {
        return;
    }
    uint64_t ts[QueryCount] = {};
    timestampsValid_[slot] = false;
    if (vkGetQueryPoolResults(gpu_.device(), queryPool_, slot * QueryCount, QueryCount, sizeof(ts), ts, sizeof(uint64_t),
                              VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
        return;
    }
    auto ms = [&](uint64_t a, uint64_t b) { return double(b - a) * timestampPeriodNs_ * 1e-6; };
    // Flow ticks run at 30 Hz, so most frames have none: keep the last
    // tick's cost instead of showing 0.
    // The last tick of the frame is stamped between its liquid and gas
    // halves; earlier ticks (when a frame runs two) are split the same way.
    if (ticks > 0) {
        stats_.gasMs = ms(ts[QuerySim], ts[QueryGas]);
        stats_.simMs = ms(ts[QueryStream], ts[QueryGas]) / ticks - stats_.gasMs;
    }
    stats_.audioMs = ms(ts[QueryGas], ts[QueryAudio]);
    stats_.lightMs = ms(ts[QueryAudio], ts[QueryLight]);
    stats_.marchMs = ms(ts[QueryLight], ts[QueryMarch]);
    stats_.bounceMs = ms(ts[QueryBounce], ts[QueryLight]);
    stats_.gpuTotalMs = ms(ts[QueryStart], ts[QueryMarch]);
    stats_.streamMs = ms(ts[QueryStart], ts[QueryStream]);
    if (flowStamped_[slot]) {
        flowStamped_[slot] = false;
        uint64_t f[kFlowStamps] = {};
        if (vkGetQueryPoolResults(gpu_.device(), flowPool_, slot * kFlowStamps, kFlowStamps, sizeof(f), f,
                                  sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            for (int i = 0; i < FrameStats::kFlowParts; ++i) stats_.flowParts[i] = ms(f[i], f[i + 1]);
        }
    }
    stats_.streamParts.clear();
    const uint32_t nd = detailCount_[slot];
    if (detailPool_ != VK_NULL_HANDLE && nd > 2) {
        uint64_t d[kDetailStamps] = {};
        if (vkGetQueryPoolResults(gpu_.device(), detailPool_, slot * kDetailStamps, nd, sizeof(d), d, sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            char part[48];
            for (uint32_t i = 1; i < nd; ++i) {
                std::snprintf(part, sizeof(part), "%s%s %.2f", i > 1 ? " " : "", detailLabel_[slot][i], ms(d[i - 1], d[i]));
                stats_.streamParts += part;
            }
        }
    }
}

void Engine::stampDetail(VkCommandBuffer cmd, const char* label) {
    uint32_t& n = detailCount_[detailSlot_];
    if (!detailOn_ || detailPool_ == VK_NULL_HANDLE || n >= kDetailStamps) return;
    if (n > 0) computeBarrier(cmd);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, detailPool_, detailSlot_ * kDetailStamps + n);
    detailLabel_[detailSlot_][n] = label;
    ++n;
}

void Engine::queueEdit(const EditRequest& edit) { pendingEdits_.push_back(edit); }

void Engine::setCharges(const std::vector<ChargeView>& charges, bool crosshair) {
    charges_.assign(charges.begin(), charges.begin() + std::min<ptrdiff_t>(ptrdiff_t(charges.size()), kMaxCharges));
    crosshair_ = crosshair;
}

void Engine::setOverlayText(const std::vector<std::string>& lines) {
    auto* words = static_cast<uint32_t*>(overlay_.mapped);
    overlayLines_ = std::min<uint32_t>(kOverlayLines, uint32_t(lines.size()));
    words[256] = overlayLines_;
    uint32_t* text = words + 260;
    for (uint32_t l = 0; l < kOverlayLines; ++l) {
        for (uint32_t c = 0; c < kOverlayLineLength; ++c) {
            char ch = (l < overlayLines_ && c < lines[l].size()) ? lines[l][c] : ' ';
            if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
            text[l * kOverlayLineLength + c] = static_cast<unsigned char>(ch);
        }
    }
}

void Engine::saveScreenshot(const std::string& path) {
    const uint32_t w = config_.renderWidth, h = config_.renderHeight;
    GpuBuffer staging = gpu_.createBuffer(VkDeviceSize(w) * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    gpu_.immediate([&](VkCommandBuffer cmd) {
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {w, h, 1};
        vkCmdCopyImageToBuffer(cmd, output_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &region);
    });
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << w << " " << h << "\n255\n";
    // One write: per-pixel writes took long enough for the GPU to drop its
    // clocks, which showed up as slow frames after every headless snapshot.
    const auto* px = static_cast<const uint8_t*>(staging.mapped);
    std::vector<char> rgb(size_t(w) * h * 3);
    for (size_t i = 0; i < size_t(w) * h; ++i) {
        std::memcpy(rgb.data() + i * 3, px + i * 4, 3);
    }
    out.write(rgb.data(), std::streamsize(rgb.size()));
    gpu_.destroyBuffer(staging);
}

std::vector<Engine::Source> Engine::findSources() {
    const uint32_t w = uint32_t(dims_[0]), h = uint32_t(dims_[1]), d = uint32_t(dims_[2]);
    std::vector<Source> out;
    // One z-slab at a time keeps the staging buffer small.
    const uint32_t slab = 32;
    GpuBuffer staging = gpu_.createBuffer(VkDeviceSize(w) * h * slab, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    std::vector<uint8_t> seen;
    for (uint32_t z0 = 0; z0 < d; z0 += slab) {
        gpu_.immediate([&](VkCommandBuffer cmd) {
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageOffset = {0, 0, int32_t(z0)};
            region.imageExtent = {w, h, slab};
            vkCmdCopyImageToBuffer(cmd, material_.image, VK_IMAGE_LAYOUT_GENERAL, staging.buffer, 1, &region);
        });
        const auto* m = static_cast<const uint8_t*>(staging.mapped);
        for (uint32_t z = 0; z < slab; ++z) {
            for (uint32_t y = 0; y < h; ++y) {
                for (uint32_t x = 0; x < w; ++x) {
                    const uint8_t v = m[(uint64_t(z) * h + y) * w + x];
                    if (v != 4 && (v < 6 || v > 9)) continue;  // springs, vents and seeps
                    // Outlets are up to 3x3 voxels: report one voxel per outlet.
                    // Stored position -> world voxel.
                    const int p[3] = {imod(int(x) - ring_[0], dims_[0]) + origin_[0],
                                      imod(int(y) - ring_[1], dims_[1]) + origin_[1],
                                      imod(int(z0 + z) - ring_[2], dims_[2]) + origin_[2]};
                    bool known = false;
                    for (const Source& s : out) {
                        if (s.material == v && std::abs(s.voxel[0] - p[0]) <= 3 && std::abs(s.voxel[1] - p[1]) <= 3 &&
                            std::abs(s.voxel[2] - p[2]) <= 3) {
                            known = true;
                            break;
                        }
                    }
                    if (!known) out.push_back({v, {p[0], p[1], p[2]}});
                }
            }
        }
    }
    gpu_.destroyBuffer(staging);
    return out;
}

std::array<uint64_t, 64> Engine::materialCounts(int find, std::vector<std::array<float, 3>>* where,
                                                std::vector<uint8_t>* volume) {
    const uint32_t w = uint32_t(dims_[0]), h = uint32_t(dims_[1]), d = uint32_t(dims_[2]);
    std::array<uint64_t, 64> out{};
    const uint32_t slab = 32;
    if (volume) volume->assign(size_t(w) * h * d, 0);
    GpuBuffer mats = gpu_.createBuffer(VkDeviceSize(w) * h * slab, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    for (uint32_t z0 = 0; z0 < d; z0 += slab) {
        gpu_.immediate([&](VkCommandBuffer cmd) {
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageOffset = {0, 0, int32_t(z0)};
            region.imageExtent = {w, h, slab};
            vkCmdCopyImageToBuffer(cmd, material_.image, VK_IMAGE_LAYOUT_GENERAL, mats.buffer, 1, &region);
        });
        const auto* m = static_cast<const uint8_t*>(mats.mapped);
        for (uint64_t i = 0; i < uint64_t(w) * h * slab; ++i) {
            ++out[m[i] & 63u];
            if (!volume && !(where && int(m[i]) == find && out[m[i]] % 97 == 1)) continue;
            // Stored (ring) position back to the window and the world.
            const int s[3] = {int(i % w), int((i / w) % h), int(z0 + i / (uint64_t(w) * h))};
            int win[3];
            for (int a = 0; a < 3; ++a) win[a] = ((s[a] - ring_[a]) % dims_[a] + dims_[a]) % dims_[a];
            if (volume) (*volume)[size_t(win[0]) + size_t(w) * (size_t(win[1]) + size_t(h) * size_t(win[2]))] = m[i];
            if (where && int(m[i]) == find && out[m[i]] % 97 == 1) {
                std::array<float, 3> p{};
                for (int a = 0; a < 3; ++a) p[size_t(a)] = float(win[a] + origin_[a]) * voxelSize();
                where->push_back(p);
            }
        }
    }
    gpu_.destroyBuffer(mats);
    return out;
}

Engine::WaterStats Engine::waterStats() {
    const uint32_t w = uint32_t(dims_[0]), h = uint32_t(dims_[1]), d = uint32_t(dims_[2]);
    WaterStats out;
    const uint32_t col = 40;  // 8 m at 20 cm voxels
    const uint32_t cx = (w + col - 1) / col, cz = (d + col - 1) / col;
    std::vector<WaterStats::Pool> columns(size_t(cx) * cz);
    const uint32_t slab = 32;
    const VkDeviceSize bytes = VkDeviceSize(w) * h * slab;
    GpuBuffer mats = gpu_.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    GpuBuffer amts = gpu_.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    for (uint32_t z0 = 0; z0 < d; z0 += slab) {
        gpu_.immediate([&](VkCommandBuffer cmd) {
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageOffset = {0, 0, int32_t(z0)};
            region.imageExtent = {w, h, slab};
            vkCmdCopyImageToBuffer(cmd, material_.image, VK_IMAGE_LAYOUT_GENERAL, mats.buffer, 1, &region);
            vkCmdCopyImageToBuffer(cmd, (waterCur_ ? waterB_ : waterA_).image, VK_IMAGE_LAYOUT_GENERAL, amts.buffer, 1, &region);
        });
        const auto* m = static_cast<const uint8_t*>(mats.mapped);
        const auto* a = static_cast<const uint8_t*>(amts.mapped);
        // Walk each column upwards: a cell is pooled when it is nearly full
        // and rests on rock or on pooled water all the way down. A falling
        // column of full cells (a waterfall) does not count.
        for (uint32_t z = 0; z < slab; ++z) {
            for (uint32_t x = 0; x < w; ++x) {
                bool resting = false;  // the cell below is rock or pooled water
                for (uint32_t y = 0; y < h; ++y) {
                    const uint64_t i = (uint64_t(z) * h + y) * w + x;
                    if (m[i] != 0) {
                        resting = true;
                        continue;
                    }
                    const uint8_t amount = a[i];
                    const bool pooled = resting && amount >= 240;
                    resting = pooled;
                    if (amount == 0) continue;
                    out.units += amount;
                    ++out.wetCells;
                    if (!pooled) continue;
                    ++out.poolCells;
                    out.poolUnits += amount;
                    const uint32_t gz = z0 + z;
                    WaterStats::Pool& c = columns[size_t(gz / col) * cx + x / col];
                    // World voxel of this stored cell.
                    const int wx = imod(int(x) - ring_[0], dims_[0]) + origin_[0];
                    const int wz = imod(int(gz) - ring_[2], dims_[2]) + origin_[2];
                    const int wy = imod(int(y) - ring_[1], dims_[1]) + origin_[1];
                    // Sum positions weighted by water; divided below.
                    c.units += amount;
                    c.sum[0] += double(wx) * amount;
                    c.sum[1] += double(wy) * amount;
                    c.sum[2] += double(wz) * amount;
                    // Open surface: dry air for 3 cells above (not the top of a
                    // waterfall landing on the pool). Kept with its x, z.
                    bool open = y + 3 < h;
                    for (uint32_t k = 1; open && k <= 3; ++k) {
                        const uint64_t j = i + uint64_t(k) * w;
                        open = m[j] == 0 && a[j] == 0;
                    }
                    if (open && wy > c.surface[1]) {
                        c.surface[0] = wx;
                        c.surface[1] = wy;
                        c.surface[2] = wz;
                    }
                }
            }
        }
    }
    gpu_.destroyBuffer(mats);
    gpu_.destroyBuffer(amts);
    std::sort(columns.begin(), columns.end(), [](const auto& a, const auto& b) { return a.units > b.units; });
    for (const auto& c : columns) {
        if (c.units <= 0.0 || out.pools.size() >= 8) break;
        WaterStats::Pool p = c;
        for (int k = 0; k < 3; ++k) p.sum[k] /= c.units;
        out.pools.push_back(p);
    }
    return out;
}


// --- Saving and loading --------------------------------------------------------
// File: "FVEWORLD", version, voxel size, window size (voxels), window origin,
// extra bytes for the game, then every stored chunk: world chunk x, y, z,
// length, run-length coded bytes (materials, then liquid amounts).

namespace {
constexpr char kSaveMagic[8] = {'F', 'V', 'E', 'W', 'O', 'R', 'L', 'D'};
constexpr uint32_t kSaveVersion = 3;  // 2: the sonar map follows the chunks; 3: which world

template <typename T>
void put(std::ofstream& out, const T& v) {
    out.write(reinterpret_cast<const char*>(&v), sizeof(T));
}
template <typename T>
bool get(std::ifstream& in, T& v) {
    in.read(reinterpret_cast<char*>(&v), sizeof(T));
    return bool(in);
}
} // namespace

bool Engine::saveWorld(const std::string& path, const std::vector<uint8_t>& extra, std::string& error) {
    // Everything changed in the window goes into the store first, a slab at a time.
    vkDeviceWaitIdle(gpu_.device());
    for (uint32_t s = 0; s < kFramesInFlight; ++s) collectPack(s);
    for (int x = 0; x < dims_[0] / kChunk; ++x) {
        const int voxel[3] = {x * kChunk, 0, 0};
        const int size[3] = {kChunk, dims_[1], dims_[2]};
        gpu_.immediate([&](VkCommandBuffer cmd) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &descriptorSets_[waterCur_], 0,
                                    nullptr);
            recordPack(cmd, 0, voxel, size);
        });
        collectPack(0);
    }
    updateStreamStats();

    std::ofstream out(path, std::ios::binary);
    if (!out) {
        error = "cannot write " + path;
        return false;
    }
    out.write(kSaveMagic, sizeof(kSaveMagic));
    put(out, kSaveVersion);
    put(out, config_.voxelSize);
    for (int i = 0; i < 3; ++i) put(out, int32_t(dims_[i]));
    for (int i = 0; i < 3; ++i) put(out, int32_t(origin_[i]));
    put(out, int32_t(config_.world));
    put(out, int32_t(worldH_));
    put(out, uint32_t(extra.size()));
    out.write(reinterpret_cast<const char*>(extra.data()), std::streamsize(extra.size()));
    put(out, uint64_t(store_.size()));
    for (const auto* table : {&store_, &mapStore_}) {
        if (table == &mapStore_) put(out, uint64_t(mapStore_.size()));
        for (const auto& [key, bytes] : *table) {
            put(out, key);
            put(out, uint32_t(bytes.size()));
            out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        }
    }
    if (!out) {
        error = "failed writing " + path;
        return false;
    }
    return true;
}

bool Engine::loadWorld(const std::string& path, std::vector<uint8_t>& extra, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open " + path;
        return false;
    }
    char magic[8] = {};
    in.read(magic, sizeof(magic));
    uint32_t version = 0;
    float voxelSize = 0.0f;
    int32_t dims[3] = {}, origin[3] = {};
    if (!in || std::memcmp(magic, kSaveMagic, sizeof(magic)) != 0 || !get(in, version) || version < 1 ||
        version > kSaveVersion) {
        error = path + " is not a saved world of this version";
        return false;
    }
    get(in, voxelSize);
    for (int i = 0; i < 3; ++i) get(in, dims[i]);
    for (int i = 0; i < 3; ++i) get(in, origin[i]);
    if (voxelSize != config_.voxelSize || dims[0] != dims_[0] || dims[1] != dims_[1] || dims[2] != dims_[2]) {
        error = "the save was made with another voxel size or window size (--voxel-cm, --extent-m, --height-m)";
        return false;
    }
    int32_t world = 0, worldH = dims[1];
    if (version >= 3) {
        get(in, world);
        get(in, worldH);
    }
    if (world != config_.world || worldH != worldH_) {
        error = "the save was made in another world (--world)";
        return false;
    }
    uint32_t extraBytes = 0;
    get(in, extraBytes);
    extra.resize(extraBytes);
    in.read(reinterpret_cast<char*>(extra.data()), std::streamsize(extraBytes));
    std::unordered_map<uint64_t, std::vector<uint8_t>> store, mapStore;
    size_t bytesTotal = 0;
    for (auto* table : {&store, &mapStore}) {
        if (table == &mapStore && version < 2) break;
        uint64_t count = 0;
        get(in, count);
        for (uint64_t i = 0; i < count; ++i) {
            uint64_t key = 0;
            uint32_t n = 0;
            if (!get(in, key) || !get(in, n) || n > kChunkWords * 8) {
                error = path + " is cut short or damaged";
                return false;
            }
            std::vector<uint8_t> bytes(n);
            in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(n));
            if (!in) {
                error = path + " is cut short or damaged";
                return false;
            }
            if (table == &store) bytesTotal += n;
            (*table)[key] = std::move(bytes);
        }
    }
    vkDeviceWaitIdle(gpu_.device());
    store_ = std::move(store);
    mapStore_ = std::move(mapStore);
    storeBytes_ = bytesTotal;
    for (int i = 0; i < 3; ++i) {
        origin_[i] = origin[i];
        ring_[i] = imod(origin_[i], dims_[i]);
    }
    pendingEdits_.clear();
    generateWorld();
    return true;
}

int Engine::addModel(const VoxelModel& model, std::string& error) { return modelGpu_.add(model, error); }
