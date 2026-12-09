#include "engine.h"

#include "font.h"
#include "profile.h"

#include <algorithm>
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
    BindingCount = 13,
};

const char* kShaderFiles[] = {
    "cave_gen.comp.spv",   "occupancy_brick.comp.spv", "occupancy_coarse.comp.spv", "light_init.comp.spv",
    "light_propagate.comp.spv", "water_list.comp.spv", "water_sim.comp.spv",       "march.comp.spv",
    "overlay.comp.spv",
};

uint32_t groups(uint32_t n, uint32_t size) { return (n + size - 1) / size; }

enum Query : uint32_t { QueryStart = 0, QuerySim = 1, QueryLight = 2, QueryMarch = 3, QueryCount = 4 };

} // namespace

Engine::Engine(Gpu& gpu, const EngineConfig& config) : gpu_(gpu), config_(config) {
    config_.lightIterations = std::max(2, config_.lightIterations & ~1);
    config_.lightConvergeSteps = std::max(0, config_.lightConvergeSteps & ~1);
    // Grid sizes must be multiples of 32 (one coarse occupancy cell).
    const float metres[3] = {config_.extent, config_.height, config_.extent};
    for (int i = 0; i < 3; ++i) {
        int voxels = static_cast<int>(std::lround(metres[i] / config_.voxelSize));
        dims_[i] = std::max(32, (voxels / 32) * 32);
    }
    brickCount_ = uint32_t(dims_[0] / 8) * uint32_t(dims_[1] / 8) * uint32_t(dims_[2] / 8);

    gpu_.requireFormat(VK_FORMAT_R8_UINT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT, "voxel materials (r8ui storage)");
    gpu_.requireFormat(VK_FORMAT_R32_UINT, VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT, "occupancy (r32ui atomics)");
    gpu_.requireFormat(VK_FORMAT_R16G16B16A16_SFLOAT,
                       VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT,
                       "light volume (rgba16f storage + linear filtering)");

    createResources();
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
    vkDestroyDescriptorPool(dev, descriptorPool_, nullptr);
    vkDestroyPipelineLayout(dev, pipelineLayout_, nullptr);
    vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
    vkDestroySampler(dev, lightSampler_, nullptr);
    for (GpuImage* img : {&material_, &waterA_, &waterB_, &brickOcc_, &coarseOcc_, &lightA_, &lightB_, &lightInit_,
                          &output_}) {
        gpu_.destroyImage(*img);
    }
    gpu_.destroyBuffer(changed_);
    gpu_.destroyBuffer(activeList_);
    gpu_.destroyBuffer(readback_);
    gpu_.destroyBuffer(overlay_);
}

uint64_t Engine::gpuBytes() const {
    uint64_t total = 0;
    for (const GpuImage* img :
         {&material_, &waterA_, &waterB_, &brickOcc_, &coarseOcc_, &lightA_, &lightB_, &lightInit_, &output_}) {
        total += img->bytes;
    }
    return total + changed_.size + activeList_.size;
}

void Engine::createResources() {
    const VkExtent3D voxels{uint32_t(dims_[0]), uint32_t(dims_[1]), uint32_t(dims_[2])};
    const VkExtent3D bricks{voxels.width / 8, voxels.height / 8, voxels.depth / 8};
    const VkExtent3D coarse{voxels.width / 32, voxels.height / 32, voxels.depth / 32};
    const VkExtent3D light{voxels.width / 4, voxels.height / 4, voxels.depth / 4};
    const VkImageUsageFlags storage = VK_IMAGE_USAGE_STORAGE_BIT;

    material_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, voxels, storage);
    waterA_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, voxels, storage);
    waterB_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, voxels, storage);
    brickOcc_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R8_UINT, bricks, storage);
    coarseOcc_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R32_UINT, coarse, storage);
    lightA_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, light,
                               storage | VK_IMAGE_USAGE_SAMPLED_BIT);
    lightB_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, light, storage);
    lightInit_ = gpu_.createImage(VK_IMAGE_TYPE_3D, VK_FORMAT_R16G16B16A16_SFLOAT, light, storage);

    changed_ = gpu_.createBuffer(VkDeviceSize(brickCount_) * 2 * sizeof(uint32_t),
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, false);
    activeList_ = gpu_.createBuffer(16 + VkDeviceSize(brickCount_) * sizeof(uint32_t),
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                    false);
    readback_ = gpu_.createBuffer(4 * kFramesInFlight, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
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
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(gpu_.device(), &samplerInfo, nullptr, &lightSampler_));

    gpu_.immediate([&](VkCommandBuffer cmd) {
        for (GpuImage* img : {&material_, &waterA_, &waterB_, &brickOcc_, &coarseOcc_, &lightA_, &lightB_, &lightInit_}) {
            imageLayoutBarrier(cmd, img->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                               VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                               VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
        }
    });

    resizeOutput(config_.renderWidth, config_.renderHeight);

    if (gpu_.properties().limits.timestampComputeAndGraphics) {
        VkQueryPoolCreateInfo queryInfo{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        queryInfo.queryCount = QueryCount * kFramesInFlight;
        VK_CHECK(vkCreateQueryPool(gpu_.device(), &queryInfo, nullptr, &queryPool_));
        timestampPeriodNs_ = gpu_.properties().limits.timestampPeriod;
    }
}

void Engine::resizeOutput(uint32_t width, uint32_t height) {
    vkDeviceWaitIdle(gpu_.device());
    gpu_.destroyImage(output_);
    config_.renderWidth = width;
    config_.renderHeight = height;
    output_ = gpu_.createImage(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {width, height, 1},
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    // Keep the output in TRANSFER_SRC between frames; recordFrame moves it to GENERAL.
    gpu_.immediate([&](VkCommandBuffer cmd) {
        imageLayoutBarrier(cmd, output_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_ACCESS_TRANSFER_READ_BIT);
    });
    if (descriptorSet_ != VK_NULL_HANDLE) {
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
        if (i == BindChanged || i == BindActiveList || i == BindOverlay) {
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        } else if (i == BindLightSampler) {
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
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 9},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
    };
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 3;
    poolInfo.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &descriptorPool_));

    VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocInfo.descriptorPool = descriptorPool_;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &setLayout_;
    VK_CHECK(vkAllocateDescriptorSets(dev, &allocInfo, &descriptorSet_));

    for (int pass = 0; pass < PassCount; ++pass) {
        VkShaderModule module = gpu_.loadShader(config_.shaderDir + "/" + kShaderFiles[pass]);
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = module;
        info.stage.pName = "main";
        info.layout = pipelineLayout_;
        VK_CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &pipelines_[pass]));
        vkDestroyShaderModule(dev, module, nullptr);
    }
}

void Engine::writeDescriptors() {
    const GpuImage* images[] = {&material_, &waterA_,  &waterB_,    &brickOcc_, &coarseOcc_,
                                &lightA_,   &lightB_,  &lightInit_, &output_};
    std::array<VkDescriptorImageInfo, 10> imageInfos{};
    std::array<VkWriteDescriptorSet, BindingCount> writes{};
    for (uint32_t i = 0; i < 9; ++i) {
        imageInfos[i] = {VK_NULL_HANDLE, images[i]->view, VK_IMAGE_LAYOUT_GENERAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = descriptorSet_;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[i].pImageInfo = &imageInfos[i];
    }
    VkDescriptorBufferInfo bufferInfos[2] = {{changed_.buffer, 0, VK_WHOLE_SIZE},
                                             {activeList_.buffer, 0, VK_WHOLE_SIZE}};
    VkDescriptorBufferInfo overlayInfo{overlay_.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet& o = writes[BindOverlay];
    o = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    o.dstSet = descriptorSet_;
    o.dstBinding = BindOverlay;
    o.descriptorCount = 1;
    o.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    o.pBufferInfo = &overlayInfo;
    for (uint32_t i = 0; i < 2; ++i) {
        VkWriteDescriptorSet& w = writes[BindChanged + i];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = descriptorSet_;
        w.dstBinding = BindChanged + i;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &bufferInfos[i];
    }
    imageInfos[9] = {lightSampler_, lightA_.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet& s = writes[BindLightSampler];
    s = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    s.dstSet = descriptorSet_;
    s.dstBinding = BindLightSampler;
    s.descriptorCount = 1;
    s.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    s.pImageInfo = &imageInfos[9];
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
    vkCmdDispatch(cmd, x, y, z);
}

void Engine::generateWorld() {
    FVE_ZONE("GenerateWorld");
    const uint32_t bx = uint32_t(dims_[0] / 8), by = uint32_t(dims_[1] / 8), bz = uint32_t(dims_[2] / 8);
    gpu_.immediate([&](VkCommandBuffer cmd) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &descriptorSet_, 0,
                                nullptr);
        PushConstants pc = basePush(0.0f);
        dispatch(cmd, CaveGen, pc, bx, by, bz);
        computeBarrier(cmd);
        dispatch(cmd, OccBrick, pc, groups(bx, 4), groups(by, 4), groups(bz, 4));
        computeBarrier(cmd);
        dispatch(cmd, OccCoarse, pc, groups(bx / 4, 4), groups(by / 4, 4), groups(bz / 4, 4));
        dispatch(cmd, LightInit, pc, groups(bx * 2, 4), groups(by * 2, 4), groups(bz * 2, 4));

        // Every brick starts "changed" with water on all faces, so the first
        // water tick visits them all (CHANGED_BIT | all six face bits).
        vkCmdFillBuffer(cmd, changed_.buffer, 0, VK_WHOLE_SIZE, 127u);
        vkCmdFillBuffer(cmd, activeList_.buffer, 0, VK_WHOLE_SIZE, 0u);
        computeBarrier(cmd);
        const uint32_t yz[2] = {1u, 1u};
        vkCmdUpdateBuffer(cmd, activeList_.buffer, 4, sizeof(yz), yz);
        computeBarrier(cmd);
    });
    parity_ = 0;
    invalidateLight();
}

void Engine::recordWaterTick(VkCommandBuffer cmd, PushConstants& pc) {
    const uint32_t bx = uint32_t(dims_[0] / 8), by = uint32_t(dims_[1] / 8), bz = uint32_t(dims_[2] / 8);
    pc.misc[1] = parity_;
    pc.misc[3] = tickIndex_;

    vkCmdFillBuffer(cmd, activeList_.buffer, 0, 4, 0u);
    computeBarrier(cmd);
    dispatch(cmd, WaterList, pc, groups(bx, 4), groups(by, 4), groups(bz, 4));
    computeBarrier(cmd);

    const VkDeviceSize half = VkDeviceSize(brickCount_) * sizeof(uint32_t);
    vkCmdFillBuffer(cmd, changed_.buffer, (1u - parity_) * half, half, 0u);
    computeBarrier(cmd);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_[WaterSim]);
    for (uint32_t pass = 0; pass < 2; ++pass) {
        pc.misc[0] = pass;
        vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants), &pc);
        vkCmdDispatchIndirect(cmd, activeList_.buffer, 0);
        computeBarrier(cmd);
    }
    pc.misc[0] = 0;
    parity_ ^= 1u;
    ++tickIndex_;
}

void Engine::recordFrame(VkCommandBuffer cmd, uint32_t slot, const CameraState& camera, float timeSeconds,
                         int simTicks) {
    FVE_ZONE("RecordFrame");
    ++frameIndex_;
    lastTicks_[slot] = simTicks;
    const uint32_t q = slot * QueryCount;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &descriptorSet_, 0, nullptr);

    if (queryPool_ != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(cmd, queryPool_, q, QueryCount);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queryPool_, q + QueryStart);
    }

    PushConstants pc = basePush(timeSeconds);

    // Water: fixed-rate ticks decided by the caller.
    for (int i = 0; i < simTicks; ++i) {
        recordWaterTick(cmd, pc);
    }
    if (simTicks > 0) {
        VkBufferCopy copy{0, VkDeviceSize(slot) * 4, 4};
        vkCmdCopyBuffer(cmd, activeList_.buffer, readback_.buffer, 1, &copy);
    }
    if (queryPool_ != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, queryPool_, q + QuerySim);
    }

    // Light: an even number of ping-pong steps so the result lands in lightA.
    // Only while converging after a change; a settled light volume is free.
    const uint32_t lx = uint32_t(dims_[0] / 4), ly = uint32_t(dims_[1] / 4), lz = uint32_t(dims_[2] / 4);
    const int lightSteps = std::min(config_.lightIterations, lightStepsLeft_);
    lightStepsLeft_ -= lightSteps;
    for (int i = 0; i < lightSteps; ++i) {
        pc.misc[1] = uint32_t(i & 1);
        dispatch(cmd, LightPropagate, pc, groups(lx, 4), groups(ly, 4), groups(lz, 4));
        computeBarrier(cmd);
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
    pc.misc[1] = 0;
    pc.dims[3] = int32_t(std::max(0.0f, camera.microRadius));
    for (int i = 0; i < 3; ++i) {
        pc.sonar[i] = camera.sonarOrigin[i];
    }
    pc.sonar[3] = camera.sonarRadius;
    dispatch(cmd, March, pc, groups(config_.renderWidth, 8), groups(config_.renderHeight, 8), 1);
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
}

void Engine::collectStats(uint32_t slot) {
    const int ticks = lastTicks_[slot];
    stats_.simTicks = ticks;
    stats_.lightStepsLeft = lightStepsLeft_;
    if (ticks > 0) {
        std::memcpy(&stats_.activeBricks, static_cast<const uint8_t*>(readback_.mapped) + slot * 4, sizeof(uint32_t));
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
    // Water ticks run at 30 Hz, so most frames have none: keep the last
    // tick's cost instead of showing 0.
    if (ticks > 0) {
        stats_.simMs = ms(ts[QueryStart], ts[QuerySim]) / ticks;
    }
    stats_.lightMs = ms(ts[QuerySim], ts[QueryLight]);
    stats_.marchMs = ms(ts[QueryLight], ts[QueryMarch]);
    stats_.gpuTotalMs = ms(ts[QueryStart], ts[QueryMarch]);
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
    const auto* px = static_cast<const uint8_t*>(staging.mapped);
    for (uint64_t i = 0; i < uint64_t(w) * h; ++i) {
        out.write(reinterpret_cast<const char*>(px + i * 4), 3);
    }
    gpu_.destroyBuffer(staging);
}
