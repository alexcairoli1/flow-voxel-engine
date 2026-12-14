#include "editor/editor_app.h"

#include "editor/editor.h"
#include "editor/mesh_import.h"
#include "editor/model_viewer.h"
#include "gpu.h"
#include "swapchain.h"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_vulkan.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <memory>

namespace fs = std::filesystem;

namespace {

void checkVk(VkResult r) {
    if (r != VK_SUCCESS) std::fprintf(stderr, "ImGui Vulkan: VkResult %d\n", int(r));
}

std::string baseDirectory() {
    const char* base = SDL_GetBasePath();
    return base != nullptr ? std::string(base) : std::string("./");
}

// Dark panels with the game's amber accent.
void applyStyle(float scale) {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 0.0f;
    s.FrameRounding = 4.0f;
    s.GrabRounding = 4.0f;
    s.ChildRounding = 4.0f;
    s.WindowBorderSize = 0.0f;
    s.FramePadding = ImVec2(8, 5);
    s.ItemSpacing = ImVec2(8, 6);
    s.WindowPadding = ImVec2(12, 10);
    ImVec4* c = s.Colors;
    const ImVec4 amber(0.95f, 0.58f, 0.22f, 1.0f), amberDim(0.62f, 0.37f, 0.15f, 1.0f);
    c[ImGuiCol_WindowBg] = ImVec4(0.085f, 0.09f, 0.105f, 0.97f);
    c[ImGuiCol_ChildBg] = ImVec4(0.06f, 0.065f, 0.075f, 1.0f);
    c[ImGuiCol_MenuBarBg] = ImVec4(0.06f, 0.065f, 0.075f, 1.0f);
    c[ImGuiCol_FrameBg] = ImVec4(0.15f, 0.16f, 0.18f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.22f, 0.23f, 0.26f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.26f, 0.27f, 0.30f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.18f, 0.19f, 0.22f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.28f, 0.29f, 0.33f, 1.0f);
    c[ImGuiCol_ButtonActive] = amberDim;
    c[ImGuiCol_Header] = ImVec4(0.18f, 0.19f, 0.22f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.28f, 0.29f, 0.33f, 1.0f);
    c[ImGuiCol_HeaderActive] = amberDim;
    c[ImGuiCol_CheckMark] = amber;
    c[ImGuiCol_SliderGrab] = amber;
    c[ImGuiCol_SliderGrabActive] = ImVec4(1.0f, 0.7f, 0.35f, 1.0f);
    c[ImGuiCol_TitleBg] = ImVec4(0.06f, 0.065f, 0.075f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.06f, 0.065f, 0.075f, 1.0f);
    c[ImGuiCol_Separator] = ImVec4(0.25f, 0.26f, 0.29f, 1.0f);
    c[ImGuiCol_Text] = ImVec4(0.92f, 0.90f, 0.86f, 1.0f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.55f, 0.55f, 0.55f, 1.0f);
    s.ScaleAllSizes(scale);
}

// ImGui with the Vulkan backend drawing into the viewer's image (dynamic rendering).
struct ImGuiContextGuard {
    bool sdl = false;
    ImGuiContextGuard(Gpu& gpu, SDL_Window* window, float scale) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        applyStyle(scale);
        const std::string font = baseDirectory() + "assets/fonts/Roboto-Medium.ttf";
        if (fs::exists(font)) {
            io.Fonts->AddFontFromFileTTF(font.c_str(), std::round(16.0f * scale));
        } else {
            ImFontConfig cfg;
            cfg.SizePixels = std::round(13.0f * scale);
            io.Fonts->AddFontDefault(&cfg);
        }
        if (window != nullptr) {
            ImGui_ImplSDL3_InitForVulkan(window);
            sdl = true;
        }
        ImGui_ImplVulkan_InitInfo info{};
        info.ApiVersion = VK_API_VERSION_1_3;
        info.Instance = gpu.instance();
        info.PhysicalDevice = gpu.physical();
        info.Device = gpu.device();
        info.QueueFamily = gpu.queueFamily();
        info.Queue = gpu.queue();
        info.DescriptorPoolSize = 16;
        info.MinImageCount = 2;
        info.ImageCount = 2;
        info.UseDynamicRendering = true;
        static const VkFormat format = ModelViewer::kFormat;
        info.PipelineRenderingCreateInfo = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
        info.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
        info.PipelineRenderingCreateInfo.pColorAttachmentFormats = &format;
        info.CheckVkResultFn = checkVk;
        ImGui_ImplVulkan_Init(&info);
    }
    ~ImGuiContextGuard() {
        ImGui_ImplVulkan_Shutdown();
        if (sdl) ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
    }
};

// --- Headless self-test --------------------------------------------------------

// One frame of the editor without a window: the panels at width x height with
// the mouse at (mx, my), saved as a .ppm.
void headlessFrame(Editor& editor, ModelViewer& viewer, uint64_t& version, int width, int height, float mx, float my,
                   const std::string& path) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(float(width), float(height));
    io.DeltaTime = 1.0f / 30.0f;
    io.AddMousePosEvent(mx, my);
    // Two passes, so windows settle their sizes (ImGui lays out over a frame).
    for (int pass = 0; pass < 2; ++pass) {
        ImGui_ImplVulkan_NewFrame();
        ImGui::NewFrame();
        editor.frame(0.0f, width, height);
        ImGui::Render();
    }
    if (editor.doc().version() != version) {
        viewer.setModel(editor.doc().model());
        version = editor.doc().version();
    }
    viewer.saveFrame(path, uint32_t(width), uint32_t(height), editor.viewParams(width, height), editor.partTransforms(),
                     ImGui::GetDrawData());
    std::printf("Editor: saved %s\n", path.c_str());
}

// A part's index by name, or -1.
int partNamed(const VoxelModel& m, const char* name) {
    for (size_t i = 0; i < m.parts.size(); ++i) {
        if (m.parts[i].name == name) return int(i);
    }
    return -1;
}

// The screen position of a voxel on the front (+z) face of a part, at
// fractions fx, fy across it.
bool frontOf(const Editor& editor, const char* part, float fx, float fy, int w, int h, float out[2]) {
    const VoxelModel& m = editor.doc().model();
    const int i = partNamed(m, part);
    if (i < 0) return false;
    const ModelPart& p = m.parts[size_t(i)];
    const int x = p.origin[0] + std::min(p.size[0] - 1, int(fx * float(p.size[0])));
    const int y = p.origin[1] + std::min(p.size[1] - 1, int(fy * float(p.size[1])));
    // The front-most solid voxel in that column.
    for (int z = p.origin[2] + p.size[2] - 1; z >= p.origin[2]; --z) {
        const int mv[3] = {x, y, z};
        if (editor.doc().voxelIn(i, mv) != 0) return editor.screenOf(mv, w, h, out);
    }
    return false;
}

int fail(const char* what) {
    std::fprintf(stderr, "Editor self-test FAILED: %s\n", what);
    return 1;
}

int runSelfTest(const EditorOptions& o) {
    Gpu gpu(nullptr, o.validation);
    const float scale = std::clamp(float(o.height) / 900.0f, 1.0f, 2.5f);
    ImGuiContextGuard imgui(gpu, nullptr, scale);
    ModelViewer viewer(gpu, baseDirectory() + "shaders");
    const std::string dir = o.testDir.empty() ? std::string("editor-test") : o.testDir;
    fs::create_directories(dir);
    Editor editor((fs::path(dir) / "models").string());
    uint64_t version = 0;
    const int W = int(o.width), H = int(o.height);

    // Every template makes a model with bones.
    for (int k = 0; k < int(TemplateKind::Count); ++k) {
        for (bool blockout : {true, false}) {
            TemplateOptions t;
            t.blockout = blockout;
            const VoxelModel m = makeTemplate(TemplateKind(k), t);
            int roots = 0;
            for (const ModelPart& p : m.parts) roots += p.parent < 0 ? 1 : 0;
            std::printf("Template %-7s %-9s %2zu parts, %5zu voxels, %d root\n", templateName(TemplateKind(k)),
                        blockout ? "blockout" : "bones", m.parts.size(), m.solidCount(), roots);
            if (m.parts.empty() || m.solidCount() == 0 || roots != 1) return fail("a template has no single root");
        }
    }
    if (!makeTemplate(TemplateKind::Animal, {}).fourLegged()) return fail("the animal is not four-legged");

    // The human, from the front: paint a stroke mirrored, check both sides.
    editor.newFromTemplate(TemplateKind::Human, {});
    editor.setCamera(0.0f, 0.05f, 0.0f);
    editor.frameModel();
    headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_human.ppm").string());

    const size_t before = editor.doc().model().solidCount();
    editor.setTool(Tool::Paint);
    editor.setColour(14);
    editor.setMirror(true);
    editor.setBrush(1);
    // Paint on the chest, a little to the model's left (to the right on screen).
    float at[2];
    if (!frontOf(editor, "torso", 0.7f, 0.6f, W, H, at)) return fail("no torso");
    const int added = editor.clickAt(at[0], at[1], W, H);
    const size_t after = editor.doc().model().solidCount();
    std::printf("Paint: %d voxels changed, %zu -> %zu\n", added, before, after);
    if (added <= 0 || after != before + size_t(added)) return fail("paint added nothing");
    if (added % 2 != 0) return fail("mirrored paint is not symmetric");
    if (!editor.doc().undo() || editor.doc().model().solidCount() != before) return fail("undo");
    if (!editor.doc().redo() || editor.doc().model().solidCount() != after) return fail("redo");

    editor.setTool(Tool::Erase);
    editor.setBrush(0);
    editor.setMirror(false);
    if (!frontOf(editor, "torso", 0.2f, 0.3f, W, H, at)) return fail("no torso");
    const int erased = editor.clickAt(at[0], at[1], W, H);
    if (erased != 1) return fail("erase");
    editor.setTool(Tool::Fill);
    editor.setColour(16);
    if (!frontOf(editor, "leg.R", 0.5f, 0.5f, W, H, at)) return fail("no leg");
    const int filled = editor.clickAt(at[0], at[1], W, H);
    std::printf("Erase: %d, fill: %d\n", erased, filled);
    if (filled <= 1) return fail("fill");

    // Paint beyond a part's box: the part grows.
    {
        EditModel& d = editor.doc();
        const ModelPart& head = d.model().parts[2];
        const int mv[3] = {head.origin[0], head.origin[1] + head.size[1] + 2, head.origin[2]};
        d.beginStroke();
        if (!d.setVoxel(2, mv, 5) || d.voxelIn(2, mv) != 5) return fail("growing a part");
        d.undo();
    }

    // Save and open again.
    const std::string path = (fs::path(dir) / "models" / "self-test.fvm").string();
    if (!editor.save(path)) return fail(editor.status().c_str());
    const size_t saved = editor.doc().model().solidCount();
    if (!editor.open(path) || editor.doc().model().solidCount() != saved) return fail("save and open again");

    // Screens: the edited human with the bones and a part selected, solo.
    editor.setTool(Tool::Paint);
    editor.setColour(7);
    editor.setBrush(1);
    editor.setSelected(3);
    editor.setCamera(0.6f, 0.3f, 0.0f);
    editor.frameModel();
    if (!frontOf(editor, "torso", 0.3f, 0.75f, W, H, at)) return fail("no torso");
    headlessFrame(editor, viewer, version, W, H, at[0], at[1], (fs::path(dir) / "editor_paint.ppm").string());
    editor.setSolo(true);
    headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_solo.ppm").string());
    editor.setSolo(false);
    editor.setSelected(-1);

    // The animal walking.
    editor.newFromTemplate(TemplateKind::Animal, {});
    editor.setCamera(0.9f, 0.25f, 0.0f);
    editor.frameModel();
    editor.setPose(Editor::Pose::Walk);
    editor.advancePose(0.4f);
    for (int i = 0; i < 6; ++i) {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(W), float(H));
        ImGui_ImplVulkan_NewFrame();
        ImGui::NewFrame();
        editor.frame(0.05f, W, H);
        ImGui::Render();
    }
    headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_animal_walk.ppm").string());
    editor.setPose(Editor::Pose::Rest);

    // Bones only, and the nature and object templates.
    TemplateOptions bones;
    bones.blockout = false;
    editor.newFromTemplate(TemplateKind::Human, bones);
    editor.setCamera(0.5f, 0.2f, 0.0f);
    editor.frameModel();
    headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_bones_only.ppm").string());
    editor.newFromTemplate(TemplateKind::Tree, {});
    editor.setCamera(0.5f, 0.2f, 0.0f);
    editor.frameModel();
    headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_tree.ppm").string());
    editor.newFromTemplate(TemplateKind::Fungus, {});
    headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_fungus.ppm").string());
    editor.newFromTemplate(TemplateKind::Crate, {});
    headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_crate.ppm").string());

    // The voxeliser on a made-up mesh: a closed 1 m cube, red on top, comes
    // out solid, 15 voxels a side, in two colours.
    {
        ImportMesh cube;
        const float v[8][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
        for (const auto& p : v) {
            cube.positions.insert(cube.positions.end(), p, p + 3);
            cube.uvs.insert(cube.uvs.end(), {0.0f, 0.0f});
            const bool top = p[1] > 0.5f;
            cube.colours.insert(cube.colours.end(), {top ? 0.9f : 0.2f, 0.2f, 0.2f});
        }
        const uint32_t f[12][3] = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4},
                                   {3, 7, 6}, {3, 6, 2}, {0, 4, 7}, {0, 7, 3}, {1, 2, 6}, {1, 6, 5}};
        for (const auto& t : f) {
            cube.indices.insert(cube.indices.end(), t, t + 3);
            cube.triMaterial.push_back(-1);
        }
        VoxeliseOptions vo;
        vo.fit = TemplateKind::Count;
        vo.heightMetres = 1.0f;
        vo.colours = 2;
        VoxelModel vm;
        std::string err;
        if (!voxeliseMesh(cube, vo, vm, err)) return fail(err.c_str());
        const ModelPart& p = vm.parts[0];
        std::printf("Voxelised cube: %d x %d x %d, %zu voxels\n", p.size[0], p.size[1], p.size[2], vm.solidCount());
        if (p.size[1] != 15 || vm.solidCount() != size_t(p.size[0]) * size_t(p.size[1]) * size_t(p.size[2])) {
            return fail("the voxelised cube is not solid");
        }
        if (vm.palette[2].r == 0 && vm.palette[1].r == 0) return fail("the cube's colours");
    }
    // The cloud job's error path (only with FVE_EDITOR_CLOUD_CHECK set: it
    // sends a request with a made-up key and expects a clean failure).
    if (std::getenv("FVE_EDITOR_CLOUD_CHECK") != nullptr) {
        CloudImport job;
        const std::string pic = (fs::path(dir) / "editor_human.ppm").string();
        job.start(pic, "not-a-real-key", (fs::path(dir) / "cloud").string());
        for (int i = 0; i < 600 && job.busy(); ++i) SDL_Delay(100);
        const CloudImport::Status st = job.status();
        std::printf("Cloud check: %s: %s\n", stageName(st.stage), st.message.c_str());
        if (st.stage != CloudImport::Stage::Failed) return fail("the cloud job with a made-up key did not fail cleanly");
    }
    if (!o.testMesh.empty()) {
        const char* fits[] = {"human", "animal", "tree", "fungus", "crate", "none"};
        for (int k = 0; k < 6; ++k) {
            if (o.testMeshFit == fits[k]) editor.importOptions().fit = TemplateKind(k);
        }
        editor.importOptions().heightMetres = editor.importOptions().fit == TemplateKind::Human ? 1.8f : 0.9f;
        if (!editor.openMesh(o.testMesh)) return fail(editor.status().c_str());
        std::printf("Mesh %s: %s\n", o.testMesh.c_str(), editor.status().c_str());
        editor.setCamera(0.6f, 0.25f, 0.0f);
        editor.frameModel();
        headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_mesh.ppm").string());
        editor.setPose(Editor::Pose::Walk);
        editor.advancePose(0.5f);
        headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_mesh_walk.ppm").string());
        editor.setPose(Editor::Pose::Rest);
    }
    if (!o.open.empty()) {
        if (!editor.open(o.open)) return fail(editor.status().c_str());
        headlessFrame(editor, viewer, version, W, H, 0, 0, (fs::path(dir) / "editor_opened.ppm").string());
    }
    std::printf("Editor self-test passed\n");
    return 0;
}

// --- Windowed --------------------------------------------------------------------

int runWindow(const EditorOptions& o) {
    SDL_Window* window = SDL_CreateWindow("Flow Voxel Engine - Asset Editor", int(o.width), int(o.height),
                                          SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (window == nullptr) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return 1;
    }
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    {
        Gpu gpu(window, o.validation);
        Swapchain swapchain(gpu, uint32_t(pw), uint32_t(ph), o.vsync);
        const float scale = std::clamp(float(ph) / 900.0f, 1.0f, 2.5f);
        ImGuiContextGuard imgui(gpu, window, scale);
        ModelViewer viewer(gpu, baseDirectory() + "shaders");
        Editor editor(baseDirectory() + "my-models");
        editor.setWindow(window);
        if (!o.open.empty()) editor.dropFile(o.open);
        uint64_t version = 0;

        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = gpu.commandPool();
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(gpu.device(), &alloc, &cmd));
        VkFence fence = VK_NULL_HANDLE;
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK_CHECK(vkCreateFence(gpu.device(), &fenceInfo, nullptr, &fence));
        VkSemaphore acquired = VK_NULL_HANDLE;
        VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(gpu.device(), &semInfo, nullptr, &acquired));

        bool running = true, resize = false;
        uint64_t last = SDL_GetPerformanceCounter();
        while (running && !editor.quitRequested()) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                ImGui_ImplSDL3_ProcessEvent(&e);
                if (e.type == SDL_EVENT_QUIT) running = false;
                if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) resize = true;
                if (e.type == SDL_EVENT_DROP_FILE && e.drop.data != nullptr) editor.dropFile(e.drop.data);
            }
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
                SDL_Delay(30);
                continue;
            }
            if (resize) {
                SDL_GetWindowSizeInPixels(window, &pw, &ph);
                if (pw == 0 || ph == 0) continue;
                gpu.waitFence(fence, "editor frame");
                swapchain.recreate(uint32_t(pw), uint32_t(ph));
                resize = false;
            }
            const uint64_t now = SDL_GetPerformanceCounter();
            const float dt = std::min(0.1f, float(double(now - last) / double(SDL_GetPerformanceFrequency())));
            last = now;

            gpu.waitFence(fence, "editor frame");
            ImGui_ImplVulkan_NewFrame();
            ImGui_ImplSDL3_NewFrame();
            ImGui::NewFrame();
            const VkExtent2D ext = swapchain.extent();
            editor.frame(dt, int(ext.width), int(ext.height));
            ImGui::Render();
            if (editor.doc().version() != version) {
                viewer.setModel(editor.doc().model());
                version = editor.doc().version();
            }

            uint32_t imageIndex = 0;
            const VkResult acquire =
                vkAcquireNextImageKHR(gpu.device(), swapchain.handle(), UINT64_MAX, acquired, VK_NULL_HANDLE, &imageIndex);
            if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
                resize = true;
                continue;
            }
            if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) VK_CHECK(acquire);
            VK_CHECK(vkResetFences(gpu.device(), 1, &fence));
            VK_CHECK(vkResetCommandBuffer(cmd, 0));
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            VK_CHECK(vkBeginCommandBuffer(cmd, &begin));
            viewer.record(cmd, ext.width, ext.height, editor.viewParams(int(ext.width), int(ext.height)),
                          editor.partTransforms(), ImGui::GetDrawData());
            VkImage target = swapchain.image(imageIndex);
            imageLayoutBarrier(cmd, target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_ACCESS_TRANSFER_WRITE_BIT);
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.srcOffsets[1] = {int32_t(ext.width), int32_t(ext.height), 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.dstOffsets[1] = {int32_t(ext.width), int32_t(ext.height), 1};
            vkCmdBlitImage(cmd, viewer.output().image, VK_IMAGE_LAYOUT_GENERAL, target,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
            imageLayoutBarrier(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                               VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
            VK_CHECK(vkEndCommandBuffer(cmd));

            const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            VkSemaphore done = swapchain.renderFinished(imageIndex);
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.waitSemaphoreCount = 1;
            submit.pWaitSemaphores = &acquired;
            submit.pWaitDstStageMask = &waitStage;
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &cmd;
            submit.signalSemaphoreCount = 1;
            submit.pSignalSemaphores = &done;
            VK_CHECK(vkQueueSubmit(gpu.queue(), 1, &submit, fence));
            VkSwapchainKHR sc = swapchain.handle();
            VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            present.waitSemaphoreCount = 1;
            present.pWaitSemaphores = &done;
            present.swapchainCount = 1;
            present.pSwapchains = &sc;
            present.pImageIndices = &imageIndex;
            const VkResult presented = vkQueuePresentKHR(gpu.queue(), &present);
            if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR) {
                resize = true;
            } else if (presented != VK_SUCCESS) {
                VK_CHECK(presented);
            }
        }
        vkDeviceWaitIdle(gpu.device());
        vkDestroySemaphore(gpu.device(), acquired, nullptr);
        vkDestroyFence(gpu.device(), fence, nullptr);
        vkFreeCommandBuffers(gpu.device(), gpu.commandPool(), 1, &cmd);
    }
    SDL_DestroyWindow(window);
    return 0;
}

}  // namespace

int runEditor(const EditorOptions& options) {
    return options.headless ? runSelfTest(options) : runWindow(options);
}
