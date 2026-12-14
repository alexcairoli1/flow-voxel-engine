#pragma once

#include "gpu.h"

#include <cstdint>
#include <string>
#include <vector>

struct SDL_Window;
class Swapchain;
typedef struct plm_t plm_t;

// The loading screen: a looping flyover video of the sinkhole behind a
// progress bar, what is loading now, and a tip (shaders/loading.comp). It
// needs only the Gpu, so it shows before the engine exists. The video is an
// MPEG-1 file (assets/loading/sinkhole.mpg) decoded on the CPU by pl_mpeg
// (third_party/pl_mpeg), one frame at a time; without it the screen shows a
// dark gradient instead.
class LoadingScreen {
public:
    static constexpr uint32_t kSlots = 2;  // frames in flight that may each hold a video frame

    LoadingScreen(Gpu& gpu, const std::string& shaderDir, const std::string& videoPath);
    ~LoadingScreen();
    LoadingScreen(const LoadingScreen&) = delete;
    LoadingScreen& operator=(const LoadingScreen&) = delete;

    void setTitle(const std::string& title, const std::string& subtitle);
    // What is loading now (upper case reads best: the font has no lower case),
    // a smaller line under the bar, and the whole load's progress, 0..1.
    void setStatus(const std::string& headline, const std::string& detail, float progress);
    // 0: the screen, 1: black (the hand-over to the game).
    void setFade(float fade) { fade_ = fade; }
    float progress() const { return progress_; }

    // Records the screen into output() at width x height (the image is made
    // again when the size changes, after waiting for the GPU). The previous
    // use of `slot` must have finished on the GPU. Leaves output() in
    // GENERAL layout, its writes visible to transfers (ready to blit).
    void record(VkCommandBuffer cmd, uint32_t slot, uint32_t width, uint32_t height, double seconds);
    const GpuImage& output() const { return output_; }
    bool hasVideo() const { return plm_ != nullptr; }

    // Headless tests: draw one frame and save it as a .ppm.
    void saveFrame(const std::string& path, uint32_t width, uint32_t height, double seconds);

private:
    void resize(uint32_t width, uint32_t height);
    void writeDescriptors();
    void layoutText(uint32_t slot, uint32_t width, uint32_t height, double seconds, float bar[4]);

    Gpu& gpu_;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[kSlots] = {};
    VkSampler sampler_ = VK_NULL_HANDLE;
    GpuImage output_{};
    GpuImage video_{};
    GpuBuffer ui_[kSlots] = {};
    GpuBuffer staging_[kSlots] = {};

    plm_t* plm_ = nullptr;
    int videoW_ = 0, videoH_ = 0;
    double frameTime_ = 1.0 / 30.0;
    double nextFrameAt_ = -1.0;
    bool videoReady_ = false;  // a frame has been copied in

    std::string title_, subtitle_, headline_, detail_;
    float progress_ = 0.0f;
    float fade_ = 0.0f;
    uint32_t pushCount_ = 0;  // text items this frame
};

// Thrown from LoadingPresenter::pump when the window is closed while loading.
struct LoadCancelled {};

// Shows the loading screen in the window between loading steps (before the
// game's own frame loop runs): its own command buffer and fence, one frame
// at a time.
class LoadingPresenter {
public:
    LoadingPresenter(Gpu& gpu, Swapchain& swapchain, LoadingScreen& screen, SDL_Window* window);
    ~LoadingPresenter();
    LoadingPresenter(const LoadingPresenter&) = delete;
    LoadingPresenter& operator=(const LoadingPresenter&) = delete;

    // Handles window events and draws a frame if the last one is older than
    // about 1/60 s (force: always). Throws LoadCancelled if the window was
    // closed.
    void pump(bool force = false);

private:
    void draw();

    Gpu& gpu_;
    Swapchain& swapchain_;
    LoadingScreen& screen_;
    SDL_Window* window_;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
    VkSemaphore acquired_ = VK_NULL_HANDLE;
    uint64_t start_ = 0, last_ = 0;
    bool drawn_ = false;
    bool needResize_ = false;
};
