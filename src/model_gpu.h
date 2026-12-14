#pragma once

#include "gpu.h"
#include "voxel_model.h"

#include <string>
#include <vector>

// A voxel model in the world (see voxel_model.h): which model (from
// Engine::addModel) and, per part, its model-voxel to world-voxel transform
// (partTransforms).
struct ModelInstanceView {
    int model = 0;
    std::vector<Mat34> parts;
};

// The GPU side of voxel models, shared by the engine's march (binding 30) and
// the editor's model view: one storage buffer laid out as in
// shaders/models.glsl. Palettes and voxels are uploaded once per model; the
// instances (per part transforms and boxes) every frame.
class ModelGpu {
public:
    void create(Gpu& gpu);
    void destroy(Gpu& gpu);
    const GpuBuffer& buffer() const { return buffer_; }

    // Adds a model; its id, or -1 with a message when there is no room
    // (16 models, 4 MB of voxels).
    int add(const VoxelModel& model, std::string& error);
    // Drops every model; ids start again from 0.
    void clear();
    int modelCount() const { return int(parts_.size()); }

    // Uploads new models and this frame's instances (at most 32 instances,
    // 512 parts). origin: world voxel at the view's (0, 0, 0), subtracted
    // from every transform.
    void upload(VkCommandBuffer cmd, const std::vector<ModelInstanceView>& instances, const int origin[3]);

private:
    struct PartGpu {
        uint32_t sizePacked = 0;  // x | y << 10 | z << 20
        uint32_t firstWord = 0;   // into the voxel words
        int origin[3] = {};       // model voxel of the grid's first cell
        float lo[3] = {}, hi[3] = {};  // the grid's box in model voxels
    };
    GpuBuffer buffer_;
    std::vector<std::vector<PartGpu>> parts_;
    std::vector<float> palette_;      // 4 floats per entry, 256 per model
    std::vector<uint32_t> words_;
    size_t uploadedWords_ = 0;        // voxel words already on the GPU
    size_t uploadedPalettes_ = 0;     // models whose palette is on the GPU
};
