#pragma once

#include "gpu.h"
#include "model_gpu.h"
#include "voxel_model.h"

#include <cstdint>
#include <string>
#include <vector>

struct ImDrawData;

// What the editor's 3D view shows this frame (shaders/model_view.comp). The
// unit is one model voxel; the floor is y = 0.
struct ModelViewParams {
    float eye[3] = {0, 10, 40};
    float right[3] = {1, 0, 0}, up[3] = {0, 1, 0}, forward[3] = {0, 0, -1};
    float tanHalfFov = 0.5f;
    float viewport[4] = {};  // the free area under the panels: x, y, width, height (pixels)
    bool grid = true;
    float time = 0.0f;
    float brushRadius = 0.0f;
    int hoverCell[3] = {}, hoverPart = -1;  // the brush: cell and part under the mouse
    int selectedPart = -1;
    bool solo = false;                      // dim every part but the selected one
    int ghostPart = -1, ghostCell[3] = {}, ghostColour = 0;  // the voxel a paint stroke would add
};

// The asset editor's renderer: the model view (a compute pass) into an image,
// Dear ImGui's panels drawn over it (dynamic rendering), then copied to the
// window or read back for a screenshot. One model at a time, re-sent whenever
// it changes.
class ModelViewer {
public:
    static constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;

    ModelViewer(Gpu& gpu, const std::string& shaderDir);
    ~ModelViewer();
    ModelViewer(const ModelViewer&) = delete;
    ModelViewer& operator=(const ModelViewer&) = delete;

    // The model to show (sent with the next record).
    void setModel(const VoxelModel& model);
    // Records the view at width x height with the parts placed by `parts`
    // (model voxel to view space, one per part), then ImGui's draw data (may
    // be null). Leaves output() in GENERAL layout, ready to be copied.
    void record(VkCommandBuffer cmd, uint32_t width, uint32_t height, const ModelViewParams& view,
                const std::vector<Mat34>& parts, ImDrawData* ui);
    const GpuImage& output() const { return output_; }

    // Headless: record one frame and save it as a .ppm.
    void saveFrame(const std::string& path, uint32_t width, uint32_t height, const ModelViewParams& view,
                   const std::vector<Mat34>& parts, ImDrawData* ui);

private:
    void resize(uint32_t width, uint32_t height);

    Gpu& gpu_;
    ModelGpu models_;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    GpuImage output_{};
    bool modelReady_ = false;
};
