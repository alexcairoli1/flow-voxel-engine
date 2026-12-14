#include "model_gpu.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// Laid out as in shaders/models.glsl: count, instances (48 bytes), parts
// (64 bytes), palettes (16 bytes an entry), then the voxel words.
constexpr uint32_t kMaxModelInstances = 32;
constexpr uint32_t kMaxModelParts = 512;
constexpr uint32_t kMaxModels = 16;
constexpr VkDeviceSize kModelInstancesOffset = 16;
constexpr VkDeviceSize kModelPartsOffset = kModelInstancesOffset + kMaxModelInstances * 48;
constexpr VkDeviceSize kModelPaletteOffset = kModelPartsOffset + kMaxModelParts * 64;
constexpr VkDeviceSize kModelVoxelsOffset = kModelPaletteOffset + kMaxModels * 256 * 16;
constexpr VkDeviceSize kModelVoxelBytes = 4u << 20;
constexpr VkDeviceSize kModelBufferBytes = kModelVoxelsOffset + kModelVoxelBytes;

}  // namespace

void ModelGpu::create(Gpu& gpu) {
    buffer_ = gpu.createBuffer(kModelBufferBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               false);
}

void ModelGpu::destroy(Gpu& gpu) { gpu.destroyBuffer(buffer_); }

void ModelGpu::clear() {
    parts_.clear();
    palette_.clear();
    words_.clear();
    uploadedWords_ = 0;
    uploadedPalettes_ = 0;
}


int ModelGpu::add(const VoxelModel& model, std::string& error) {
    if (parts_.size() >= kMaxModels) {
        error = "too many models (at most " + std::to_string(kMaxModels) + ")";
        return -1;
    }
    std::vector<PartGpu> parts;
    std::vector<uint32_t> words;
    for (const ModelPart& p : model.parts) {
        for (int k = 0; k < 3; ++k) {
            if (p.size[k] < 1 || p.size[k] > 1023) {
                error = model.name + ": part " + p.name + " has a bad size";
                return -1;
            }
        }
        PartGpu g;
        g.sizePacked = uint32_t(p.size[0]) | uint32_t(p.size[1]) << 10 | uint32_t(p.size[2]) << 20;
        g.firstWord = uint32_t(words_.size() + words.size());
        for (int k = 0; k < 3; ++k) {
            g.origin[k] = p.origin[k];
            g.lo[k] = float(p.origin[k]);
            g.hi[k] = float(p.origin[k] + p.size[k]);
        }
        const size_t n = p.voxels.size();
        for (size_t i = 0; i < n; i += 4) {
            uint32_t w = 0;
            for (size_t j = 0; j < 4 && i + j < n; ++j) w |= uint32_t(p.voxels[i + j]) << (8 * j);
            words.push_back(w);
        }
        parts.push_back(g);
    }
    if ((words_.size() + words.size()) * 4 > kModelVoxelBytes) {
        error = model.name + ": not enough room for its voxels (4 MB for all models)";
        return -1;
    }
    words_.insert(words_.end(), words.begin(), words.end());
    for (const PaletteEntry& e : model.palette) {
        // sRGB to linear (close enough for albedo).
        palette_.push_back(std::pow(float(e.r) / 255.0f, 2.2f));
        palette_.push_back(std::pow(float(e.g) / 255.0f, 2.2f));
        palette_.push_back(std::pow(float(e.b) / 255.0f, 2.2f));
        palette_.push_back(float(e.emissive) / 255.0f);
    }
    parts_.push_back(std::move(parts));
    return int(parts_.size()) - 1;
}

void ModelGpu::upload(VkCommandBuffer cmd, const std::vector<ModelInstanceView>& views, const int origin[3]) {
    // New palettes and voxels (once per model), in pieces vkCmdUpdateBuffer takes.
    auto upload = [&](VkDeviceSize offset, const void* data, size_t bytes) {
        const auto* b = static_cast<const uint8_t*>(data);
        for (size_t done = 0; done < bytes;) {
            const size_t n = std::min<size_t>(bytes - done, 65536);
            vkCmdUpdateBuffer(cmd, buffer_.buffer, offset + done, n, b + done);
            done += n;
        }
    };
    if (uploadedPalettes_ < parts_.size()) {
        const size_t first = uploadedPalettes_ * 256 * 4;
        upload(kModelPaletteOffset + first * 4, palette_.data() + first, (palette_.size() - first) * 4);
        uploadedPalettes_ = parts_.size();
    }
    if (uploadedWords_ < words_.size()) {
        upload(kModelVoxelsOffset + uploadedWords_ * 4, words_.data() + uploadedWords_,
               (words_.size() - uploadedWords_) * 4);
        uploadedWords_ = words_.size();
    }

    // This frame's instances: per part the window-voxel to grid-cell transform,
    // per instance the box round its parts.
    struct GpuInstance {
        float lo[4], hi[4];
        uint32_t info[4];
    };
    struct GpuPart {
        float rows[12];
        uint32_t info[4];
    };
    static_assert(sizeof(GpuInstance) == 48 && sizeof(GpuPart) == 64);
    std::vector<GpuInstance> instances;
    std::vector<GpuPart> parts;
    for (const ModelInstanceView& view : views) {
        if (view.model < 0 || size_t(view.model) >= parts_.size()) continue;
        const auto& mp = parts_[size_t(view.model)];
        if (instances.size() >= kMaxModelInstances || parts.size() + mp.size() > kMaxModelParts) break;
        GpuInstance inst{};
        for (int k = 0; k < 3; ++k) {
            inst.lo[k] = 1e30f;
            inst.hi[k] = -1e30f;
        }
        inst.info[0] = uint32_t(parts.size());
        inst.info[1] = uint32_t(mp.size());
        inst.info[2] = uint32_t(view.model) * 256u;
        for (size_t i = 0; i < mp.size() && i < view.parts.size(); ++i) {
            const PartGpu& g = mp[i];
            // Grid cells -> window voxels, then inverted.
            const Mat34 gridToWindow = Mat34::translation(-float(origin[0]), -float(origin[1]), -float(origin[2])) *
                                       view.parts[i] *
                                       Mat34::translation(float(g.origin[0]), float(g.origin[1]), float(g.origin[2]));
            const Mat34 inv = gridToWindow.inverse();
            GpuPart gp{};
            std::memcpy(gp.rows, inv.m, sizeof(gp.rows));
            gp.info[0] = g.sizePacked;
            gp.info[1] = g.firstWord;
            gp.info[2] = uint32_t(i * 7919u + size_t(view.model) * 104729u);
            parts.push_back(gp);
            // Bounds: the grid box's eight corners.
            const float sz[3] = {g.hi[0] - g.lo[0], g.hi[1] - g.lo[1], g.hi[2] - g.lo[2]};
            for (int c = 0; c < 8; ++c) {
                const float corner[3] = {(c & 1) ? sz[0] : 0.0f, (c & 2) ? sz[1] : 0.0f, (c & 4) ? sz[2] : 0.0f};
                float w[3];
                gridToWindow.apply(corner, w);
                for (int k = 0; k < 3; ++k) {
                    inst.lo[k] = std::min(inst.lo[k], w[k]);
                    inst.hi[k] = std::max(inst.hi[k], w[k]);
                }
            }
        }
        inst.info[1] = uint32_t(parts.size()) - inst.info[0];
        instances.push_back(inst);
    }
    const uint32_t count[4] = {uint32_t(instances.size()), 0, 0, 0};
    vkCmdUpdateBuffer(cmd, buffer_.buffer, 0, sizeof(count), count);
    if (!instances.empty()) {
        vkCmdUpdateBuffer(cmd, buffer_.buffer, kModelInstancesOffset, instances.size() * sizeof(GpuInstance),
                          instances.data());
        upload(kModelPartsOffset, parts.data(), parts.size() * sizeof(GpuPart));
    }
}
