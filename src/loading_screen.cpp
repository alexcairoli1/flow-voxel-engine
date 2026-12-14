#include "loading_screen.h"

#include "font.h"
#include "swapchain.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#include <cstddef>
#include <cstdio>
extern "C" {
#include "pl_mpeg.h"
}

namespace {

constexpr uint32_t kMaxItems = 8;
constexpr uint32_t kMaxChars = 96;  // shaders/loading.comp MAX_CHARS
constexpr uint32_t kItemWords = 8 + kMaxChars;
constexpr VkDeviceSize kUiBytes = (256 + kMaxItems * kItemWords) * sizeof(uint32_t);

struct Push {
    float bar[4];
    float videoSize[2];
    float progress;
    float time;
    float fade;
    uint32_t itemCount;
    float ui;
    float pad;
};

uint32_t rgba(int r, int g, int b, int a = 255) {
    return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | (uint32_t(a) << 24);
}

// Hints shown under the bar, a new one every few seconds.
const char* const kTips[] = {
    "WATER ON LAVA TURNS TO STEAM. STEAM RISES AND HIDES THE WAY OUT.",
    "Q SENDS A SONAR PULSE: IT SHOWS WHAT LIES BEHIND THE ROCK.",
    "N OPENS THE SONAR MAP. WHATEVER YOUR PULSES TOUCHED IS ON IT.",
    "BLUE BEACONS (4) LIGHT THE DARK, AND PLANTS GROW ONLY IN THEIR LIGHT.",
    "GAS SETTLES IN LOW PLACES. ONE SPARK AND IT BURNS.",
    "CHARGES (3) BREAK MORE ROCK THAN THE DRILL, AND WAKE WHAT FLOWS BEHIND IT.",
    "E GETS YOU INTO THE DRILL VEHICLE. V CALLS IT TO YOU.",
    "THE BIG PLASTIC CHARGE (5) TAKES OUT A ROOM. STAND WELL BACK.",
    "SAND AND MUD FALL WHEN YOU DIG UNDER THEM. MUD HOLDS TO ROCK UNTIL IT GETS WET.",
    "PURPLE CRYSTALS GROW TOWARDS LIGHT. A BEACON WAKES THEM.",
    "L SWITCHES YOUR HELMET LAMP. F3 SHOWS THE CAVES WITHOUT THE DARK.",
};

void computeToTransfer(VkCommandBuffer cmd) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                      VK_ACCESS_TRANSFER_READ_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                      VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &b, 0, nullptr, 0,
                         nullptr);
}

} // namespace

LoadingScreen::LoadingScreen(Gpu& gpu, const std::string& shaderDir, const std::string& videoPath) : gpu_(gpu) {
    VkDevice dev = gpu_.device();

    // The video: MPEG-1 in an MPEG program stream, looped, no sound.
    plm_ = plm_create_with_filename(videoPath.c_str());
    if (plm_ != nullptr && plm_probe(plm_, 5000 * 1024) && plm_get_num_video_streams(plm_) > 0) {
        plm_set_audio_enabled(plm_, 0);
        plm_set_loop(plm_, 1);
        videoW_ = plm_get_width(plm_);
        videoH_ = plm_get_height(plm_);
        const double fps = plm_get_framerate(plm_);
        frameTime_ = fps > 1.0 ? 1.0 / fps : 1.0 / 30.0;
    } else {
        if (plm_ != nullptr) plm_destroy(plm_);
        plm_ = nullptr;
        std::fprintf(stderr, "Loading screen: no video at %s (showing a plain background)\n", videoPath.c_str());
    }
    const uint32_t vw = plm_ ? uint32_t(videoW_) : 4u, vh = plm_ ? uint32_t(videoH_) : 4u;
    video_ = gpu_.createImage(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {vw, vh, 1},
                              VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    for (uint32_t s = 0; s < kSlots; ++s) {
        staging_[s] = gpu_.createBuffer(VkDeviceSize(vw) * vh * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true);
        ui_[s] = gpu_.createBuffer(kUiBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
        packFont(static_cast<uint32_t*>(ui_[s].mapped));
    }
    gpu_.immediate([&](VkCommandBuffer cmd) {
        imageLayoutBarrier(cmd, video_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_ACCESS_TRANSFER_WRITE_BIT);
        VkClearColorValue black{};
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, video_.image, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &range);
        computeToTransfer(cmd);
    });

    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(dev, &samplerInfo, nullptr, &sampler_));

    std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
    const VkDescriptorType types[3] = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    for (uint32_t i = 0; i < 3; ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorCount = 1;
        bindings[i].descriptorType = types[i];
        bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = 3;
    setInfo.pBindings = bindings.data();
    VK_CHECK(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &setLayout_));

    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout_;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &pipelineLayout_));

    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSlots},
                                    {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSlots},
                                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSlots}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = kSlots;
    poolInfo.poolSizeCount = 3;
    poolInfo.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &pool_));
    VkDescriptorSetLayout layouts[kSlots];
    for (VkDescriptorSetLayout& l : layouts) l = setLayout_;
    VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocInfo.descriptorPool = pool_;
    allocInfo.descriptorSetCount = kSlots;
    allocInfo.pSetLayouts = layouts;
    VK_CHECK(vkAllocateDescriptorSets(dev, &allocInfo, sets_));

    VkShaderModule module = gpu_.loadShader(shaderDir + "/loading.comp.spv");
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = module;
    info.stage.pName = "main";
    info.layout = pipelineLayout_;
    const VkResult r = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline_);
    vkDestroyShaderModule(dev, module, nullptr);
    VK_CHECK(r);
}

LoadingScreen::~LoadingScreen() {
    VkDevice dev = gpu_.device();
    vkDeviceWaitIdle(dev);
    vkDestroyPipeline(dev, pipeline_, nullptr);
    vkDestroyPipelineLayout(dev, pipelineLayout_, nullptr);
    vkDestroyDescriptorPool(dev, pool_, nullptr);
    vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
    vkDestroySampler(dev, sampler_, nullptr);
    gpu_.destroyImage(output_);
    gpu_.destroyImage(video_);
    for (uint32_t s = 0; s < kSlots; ++s) {
        gpu_.destroyBuffer(ui_[s]);
        gpu_.destroyBuffer(staging_[s]);
    }
    if (plm_ != nullptr) plm_destroy(plm_);
}

void LoadingScreen::setTitle(const std::string& title, const std::string& subtitle) {
    title_ = title;
    subtitle_ = subtitle;
}

void LoadingScreen::setStatus(const std::string& headline, const std::string& detail, float progress) {
    headline_ = headline;
    detail_ = detail;
    // The bar never goes back.
    progress_ = std::clamp(std::max(progress_, progress), 0.0f, 1.0f);
}

void LoadingScreen::resize(uint32_t width, uint32_t height) {
    if (output_.image != VK_NULL_HANDLE && output_.extent.width == width && output_.extent.height == height) return;
    vkDeviceWaitIdle(gpu_.device());
    gpu_.destroyImage(output_);
    output_ = gpu_.createImage(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {width, height, 1},
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    gpu_.immediate([&](VkCommandBuffer cmd) {
        imageLayoutBarrier(cmd, output_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_ACCESS_SHADER_WRITE_BIT);
    });
    writeDescriptors();
}

void LoadingScreen::writeDescriptors() {
    for (uint32_t s = 0; s < kSlots; ++s) {
        VkDescriptorImageInfo out{VK_NULL_HANDLE, output_.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo vid{sampler_, video_.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo ui{ui_[s].buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet w[3] = {};
        for (uint32_t i = 0; i < 3; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = sets_[s];
            w[i].dstBinding = i;
            w[i].descriptorCount = 1;
        }
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[0].pImageInfo = &out;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[1].pImageInfo = &vid;
        w[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[2].pBufferInfo = &ui;
        vkUpdateDescriptorSets(gpu_.device(), 3, w, 0, nullptr);
    }
}

// Places the text (pixels) and the bar for this frame's size.
void LoadingScreen::layoutText(uint32_t slot, uint32_t width, uint32_t height, double seconds, float bar[4]) {
    auto* words = static_cast<uint32_t*>(ui_[slot].mapped);
    uint32_t count = 0;
    // One font dot is `s` pixels: 2 at 720p, 3 at 900p/1080p, 4 at 1440p.
    const int s = std::max(1, int(std::lround(double(height) / 360.0)));
    const int W = int(width), H = int(height);
    auto charW = [](int scale) { return 6 * scale; };
    auto add = [&](const std::string& text, int x, int y, int scale, uint32_t colour) {
        if (count >= kMaxItems || text.empty()) return;
        uint32_t* it = words + 256 + count * kItemWords;
        const int n = int(std::min<size_t>(text.size(), kMaxChars));
        int32_t head[8] = {x, y, scale, int32_t(colour), n, 0, 0, 0};
        std::memcpy(it, head, sizeof(head));
        for (int i = 0; i < n; ++i) {
            const unsigned char c = static_cast<unsigned char>(text[size_t(i)]);
            it[8 + i] = uint32_t(std::toupper(c));
        }
        ++count;
    };

    const int left = std::max(16, W * 8 / 100);
    const int barW = W - 2 * left;
    const int barH = 3 * s;
    const int barY = H - 34 * s;
    bar[0] = float(left);
    bar[1] = float(barY);
    bar[2] = float(barW);
    bar[3] = float(barH);

    // Title, top left.
    add(title_, left, std::max(16, H * 8 / 100), 2 * s, rgba(236, 232, 224));
    add(subtitle_, left + s, std::max(16, H * 8 / 100) + 20 * s, s, rgba(255, 176, 92));
    // What is loading, above the bar; the percentage at its right end.
    add(headline_, left, barY - 13 * s, s, rgba(240, 236, 228));
    char pct[16];
    std::snprintf(pct, sizeof(pct), "%d%%", int(progress_ * 100.0f + 0.5f));
    add(pct, left + barW - int(std::strlen(pct)) * charW(s) + s, barY - 13 * s, s, rgba(255, 190, 110));
    // Detail under the bar, a tip at the bottom.
    const int small = std::max(1, s - 1);
    add(detail_, left, barY + barH + 6 * s, small, rgba(190, 186, 178));
    const size_t tips = sizeof(kTips) / sizeof(kTips[0]);
    const size_t tip = size_t(seconds / 7.0) % tips;
    add(kTips[tip], left, H - 12 * s, small, rgba(150, 146, 140, 220));
    pushCount_ = count;
}

void LoadingScreen::record(VkCommandBuffer cmd, uint32_t slot, uint32_t width, uint32_t height, double seconds) {
    resize(width, height);
    slot %= kSlots;

    // Next video frame, when it is due (at most one a call: after a long
    // loading step the video goes on where it was instead of skipping).
    if (plm_ != nullptr && (nextFrameAt_ < 0.0 || seconds >= nextFrameAt_)) {
        if (plm_frame_t* frame = plm_decode_video(plm_)) {
            plm_frame_to_rgba(frame, static_cast<uint8_t*>(staging_[slot].mapped), videoW_ * 4);
            computeToTransfer(cmd);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {uint32_t(videoW_), uint32_t(videoH_), 1};
            vkCmdCopyBufferToImage(cmd, staging_[slot].buffer, video_.image, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
            videoReady_ = true;
        }
        nextFrameAt_ = (nextFrameAt_ < 0.0 || seconds - nextFrameAt_ > 0.25) ? seconds + frameTime_
                                                                              : nextFrameAt_ + frameTime_;
    }
    computeToTransfer(cmd);

    Push pc{};
    layoutText(slot, width, height, seconds, pc.bar);
    pc.videoSize[0] = videoReady_ ? float(videoW_) : 0.0f;
    pc.videoSize[1] = videoReady_ ? float(videoH_) : 0.0f;
    pc.progress = progress_;
    pc.time = float(seconds);
    pc.fade = fade_;
    pc.itemCount = pushCount_;
    pc.ui = float(std::max(1, int(std::lround(double(height) / 360.0))));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &sets_[slot], 0, nullptr);
    vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
    computeToTransfer(cmd);
}

void LoadingScreen::saveFrame(const std::string& path, uint32_t width, uint32_t height, double seconds) {
    resize(width, height);
    GpuBuffer host = gpu_.createBuffer(VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    gpu_.immediate([&](VkCommandBuffer cmd) {
        record(cmd, 0, width, height, seconds);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {width, height, 1};
        vkCmdCopyImageToBuffer(cmd, output_.image, VK_IMAGE_LAYOUT_GENERAL, host.buffer, 1, &copy);
    });
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    const auto* px = static_cast<const uint8_t*>(host.mapped);
    std::vector<uint8_t> row(size_t(width) * 3);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            std::memcpy(&row[size_t(x) * 3], px + (size_t(y) * width + x) * 4, 3);
        }
        out.write(reinterpret_cast<const char*>(row.data()), std::streamsize(row.size()));
    }
    gpu_.destroyBuffer(host);
}

// ---------------------------------------------------------------------------

LoadingPresenter::LoadingPresenter(Gpu& gpu, Swapchain& swapchain, LoadingScreen& screen, SDL_Window* window)
    : gpu_(gpu), swapchain_(swapchain), screen_(screen), window_(window) {
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = gpu_.commandPool();
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VK_CHECK(vkAllocateCommandBuffers(gpu_.device(), &alloc, &cmd_));
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VK_CHECK(vkCreateFence(gpu_.device(), &fenceInfo, nullptr, &fence_));
    VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VK_CHECK(vkCreateSemaphore(gpu_.device(), &semInfo, nullptr, &acquired_));
    start_ = SDL_GetPerformanceCounter();
}

LoadingPresenter::~LoadingPresenter() {
    vkDeviceWaitIdle(gpu_.device());
    vkDestroySemaphore(gpu_.device(), acquired_, nullptr);
    vkDestroyFence(gpu_.device(), fence_, nullptr);
    vkFreeCommandBuffers(gpu_.device(), gpu_.commandPool(), 1, &cmd_);
}

void LoadingPresenter::pump(bool force) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) throw LoadCancelled{};
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) throw LoadCancelled{};
        if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) needResize_ = true;
    }
    const uint64_t now = SDL_GetPerformanceCounter();
    const uint64_t freq = SDL_GetPerformanceFrequency();
    if (!force && drawn_ && now - last_ < freq / 60) return;
    last_ = now;
    draw();
}

void LoadingPresenter::draw() {
    if (needResize_) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        if (w == 0 || h == 0) return;  // minimised
        swapchain_.recreate(uint32_t(w), uint32_t(h));
        needResize_ = false;
    }
    gpu_.waitFence(fence_, "loading screen frame");
    uint32_t imageIndex = 0;
    const VkResult acquire =
        vkAcquireNextImageKHR(gpu_.device(), swapchain_.handle(), UINT64_MAX, acquired_, VK_NULL_HANDLE, &imageIndex);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        needResize_ = true;
        return;
    }
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) VK_CHECK(acquire);
    VK_CHECK(vkResetFences(gpu_.device(), 1, &fence_));

    const VkExtent2D extent = swapchain_.extent();
    const double seconds = double(SDL_GetPerformanceCounter() - start_) / double(SDL_GetPerformanceFrequency());
    VK_CHECK(vkResetCommandBuffer(cmd_, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd_, &begin));
    screen_.record(cmd_, 0, extent.width, extent.height, seconds);
    VkImage target = swapchain_.image(imageIndex);
    imageLayoutBarrier(cmd_, target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {int32_t(extent.width), int32_t(extent.height), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[1] = {int32_t(extent.width), int32_t(extent.height), 1};
    vkCmdBlitImage(cmd_, screen_.output().image, VK_IMAGE_LAYOUT_GENERAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                   &blit, VK_FILTER_NEAREST);
    imageLayoutBarrier(cmd_, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                       0);
    VK_CHECK(vkEndCommandBuffer(cmd_));

    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSemaphore done = swapchain_.renderFinished(imageIndex);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &acquired_;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd_;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &done;
    VK_CHECK(vkQueueSubmit(gpu_.queue(), 1, &submit, fence_));

    VkSwapchainKHR sc = swapchain_.handle();
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &done;
    present.swapchainCount = 1;
    present.pSwapchains = &sc;
    present.pImageIndices = &imageIndex;
    const VkResult presented = vkQueuePresentKHR(gpu_.queue(), &present);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR) {
        needResize_ = true;
    } else if (presented != VK_SUCCESS) {
        VK_CHECK(presented);
    }
    drawn_ = true;
}
