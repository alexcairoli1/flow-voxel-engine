#include "editor/model_viewer.h"

#include "imgui.h"
#include "imgui_impl_vulkan.h"

#include <cstring>
#include <fstream>

namespace {

struct Push {
    float camPos[4];
    float camRight[4];
    float camUp[4];
    float camFwd[4];
    float viewport[4];
    int32_t hover[4];
    int32_t select[4];
    int32_t ghost[4];
};
static_assert(sizeof(Push) == 128);

void fullBarrier(VkCommandBuffer cmd) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &b, 0,
                         nullptr, 0, nullptr);
}

}  // namespace

ModelViewer::ModelViewer(Gpu& gpu, const std::string& shaderDir) : gpu_(gpu) {
    VkDevice dev = gpu_.device();
    models_.create(gpu_);

    VkDescriptorSetLayoutBinding bindings[2] = {};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    bindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = 2;
    setInfo.pBindings = bindings;
    VK_CHECK(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &setLayout_));

    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout_;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    VK_CHECK(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &pipelineLayout_));

    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &pool_));
    VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocInfo.descriptorPool = pool_;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &setLayout_;
    VK_CHECK(vkAllocateDescriptorSets(dev, &allocInfo, &set_));

    VkShaderModule module = gpu_.loadShader(shaderDir + "/model_view.comp.spv");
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

ModelViewer::~ModelViewer() {
    VkDevice dev = gpu_.device();
    vkDeviceWaitIdle(dev);
    vkDestroyPipeline(dev, pipeline_, nullptr);
    vkDestroyPipelineLayout(dev, pipelineLayout_, nullptr);
    vkDestroyDescriptorPool(dev, pool_, nullptr);
    vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
    gpu_.destroyImage(output_);
    models_.destroy(gpu_);
}

void ModelViewer::setModel(const VoxelModel& model) {
    models_.clear();
    std::string error;
    modelReady_ = models_.add(model, error) >= 0;
}

void ModelViewer::resize(uint32_t width, uint32_t height) {
    if (output_.image != VK_NULL_HANDLE && output_.extent.width == width && output_.extent.height == height) return;
    vkDeviceWaitIdle(gpu_.device());
    gpu_.destroyImage(output_);
    output_ = gpu_.createImage(VK_IMAGE_TYPE_2D, kFormat, {width, height, 1},
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    gpu_.immediate([&](VkCommandBuffer cmd) {
        imageLayoutBarrier(cmd, output_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                           VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                           VK_ACCESS_SHADER_WRITE_BIT);
    });
    VkDescriptorImageInfo out{VK_NULL_HANDLE, output_.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo buf{models_.buffer().buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[2] = {};
    for (uint32_t i = 0; i < 2; ++i) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = set_;
        w[i].dstBinding = i;
        w[i].descriptorCount = 1;
    }
    w[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    w[0].pImageInfo = &out;
    w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[1].pBufferInfo = &buf;
    vkUpdateDescriptorSets(gpu_.device(), 2, w, 0, nullptr);
}

void ModelViewer::record(VkCommandBuffer cmd, uint32_t width, uint32_t height, const ModelViewParams& v,
                         const std::vector<Mat34>& parts, ImDrawData* ui) {
    resize(width, height);
    fullBarrier(cmd);
    std::vector<ModelInstanceView> views;
    if (modelReady_) views.push_back({0, parts});
    const int origin[3] = {0, 0, 0};
    models_.upload(cmd, views, origin);
    fullBarrier(cmd);

    Push pc{};
    for (int k = 0; k < 3; ++k) {
        pc.camPos[k] = v.eye[k];
        pc.camRight[k] = v.right[k];
        pc.camUp[k] = v.up[k];
        pc.camFwd[k] = v.forward[k];
        pc.hover[k] = v.hoverCell[k];
        pc.ghost[k] = v.ghostCell[k];
    }
    pc.camPos[3] = v.tanHalfFov;
    pc.camRight[3] = v.grid ? 1.0f : 0.0f;
    pc.camUp[3] = v.time;
    pc.camFwd[3] = v.brushRadius;
    std::memcpy(pc.viewport, v.viewport, sizeof(pc.viewport));
    if (pc.viewport[2] <= 0.0f || pc.viewport[3] <= 0.0f) {
        pc.viewport[0] = pc.viewport[1] = 0.0f;
        pc.viewport[2] = float(width);
        pc.viewport[3] = float(height);
    }
    pc.hover[3] = v.hoverPart;
    pc.select[0] = v.selectedPart;
    pc.select[1] = v.solo ? 1 : 0;
    pc.select[2] = v.ghostPart;
    pc.select[3] = v.ghostColour;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout_, 0, 1, &set_, 0, nullptr);
    vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (width + 7) / 8, (height + 7) / 8, 1);
    fullBarrier(cmd);

    if (ui != nullptr && ui->CmdListsCount > 0) {
        VkRenderingAttachmentInfo colour{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        colour.imageView = output_.view;
        colour.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        colour.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea = {{0, 0}, {width, height}};
        info.layerCount = 1;
        info.colorAttachmentCount = 1;
        info.pColorAttachments = &colour;
        vkCmdBeginRendering(cmd, &info);
        ImGui_ImplVulkan_RenderDrawData(ui, cmd);
        vkCmdEndRendering(cmd);
        fullBarrier(cmd);
    }
}

void ModelViewer::saveFrame(const std::string& path, uint32_t width, uint32_t height, const ModelViewParams& view,
                            const std::vector<Mat34>& parts, ImDrawData* ui) {
    resize(width, height);
    GpuBuffer host = gpu_.createBuffer(VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    gpu_.immediate([&](VkCommandBuffer cmd) {
        record(cmd, width, height, view, parts, ui);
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
        for (uint32_t x = 0; x < width; ++x) std::memcpy(&row[size_t(x) * 3], px + (size_t(y) * width + x) * 4, 3);
        out.write(reinterpret_cast<const char*>(row.data()), std::streamsize(row.size()));
    }
    gpu_.destroyBuffer(host);
}
