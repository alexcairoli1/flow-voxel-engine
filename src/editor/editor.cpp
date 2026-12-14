#include "editor/editor.h"

#include "imgui.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

constexpr float kPi = 3.14159265f;
constexpr float kTanHalfFov = 0.42f;  // about 46 degrees top to bottom

void normalize(float v[3]) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0.0f) {
        v[0] /= l;
        v[1] /= l;
        v[2] /= l;
    }
}

void cross(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

float dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

ImVec4 swatch(const PaletteEntry& e) { return ImVec4(e.r / 255.0f, e.g / 255.0f, e.b / 255.0f, 1.0f); }

// The last palette entry in use (by a voxel or by being set).
int paletteInUse(const VoxelModel& m) {
    int last = 1;
    for (int i = 255; i > last; --i) {
        const PaletteEntry& e = m.palette[size_t(i)];
        if (e.r != 0 || e.g != 0 || e.b != 0 || e.emissive != 0) {
            last = i;
            break;
        }
    }
    for (const ModelPart& p : m.parts) {
        for (uint8_t v : p.voxels) last = std::max(last, int(v));
    }
    return last;
}

}  // namespace

Editor::Editor(std::string modelDir) : modelDir_(std::move(modelDir)) {
    std::error_code ec;
    fs::create_directories(modelDir_, ec);
    // The fal.ai key: FAL_KEY, else the one remembered in the user's settings folder.
    if (char* pref = SDL_GetPrefPath("FlowVoxel", "AssetEditor")) {
        keyFile_ = std::string(pref) + "fal_key.txt";
        SDL_free(pref);
    }
    if (const char* env = std::getenv("FAL_KEY")) {
        std::snprintf(falKey_, sizeof(falKey_), "%s", env);
    } else if (!keyFile_.empty()) {
        std::ifstream f(keyFile_);
        std::string k;
        std::getline(f, k);
        std::snprintf(falKey_, sizeof(falKey_), "%s", k.c_str());
    }
    newFromTemplate(TemplateKind::Human, templateOptions_);
    refreshFileList();
}

// --- Model ---------------------------------------------------------------------

void Editor::newFromTemplate(TemplateKind kind, const TemplateOptions& options) {
    templateKind_ = kind;
    templateOptions_ = options;
    VoxelModel m = makeTemplate(kind, options);
    // Fresh from a template (nothing edited since): reshape without a new undo step.
    doc_.replace(m, !templateFresh_);
    templateFresh_ = true;
    selected_ = -1;
    std::snprintf(name_, sizeof(name_), "%s", m.name.c_str());
    std::snprintf(path_, sizeof(path_), "%s", defaultSavePath().c_str());
    frameModel();
}

bool Editor::open(const std::string& path) {
    VoxelModel m;
    std::string error;
    if (!loadModel(path, m, error)) {
        status_ = "Could not open " + path + ": " + error;
        return false;
    }
    doc_.reset(std::move(m));
    templateFresh_ = false;
    selected_ = -1;
    std::snprintf(name_, sizeof(name_), "%s", doc_.model().name.c_str());
    std::snprintf(path_, sizeof(path_), "%s", path.c_str());
    // .vox files are saved as .fvm next to the others.
    if (fs::path(path).extension() != ".fvm") std::snprintf(path_, sizeof(path_), "%s", defaultSavePath().c_str());
    status_ = "Opened " + fs::path(path).filename().string();
    frameModel();
    return true;
}

bool Editor::save(const std::string& path) {
    std::string error;
    VoxelModel& m = doc_.modelForEdit();
    m.name = name_;
    if (!saveFvm(path, m, error)) {
        status_ = "Could not save: " + error;
        return false;
    }
    status_ = "Saved " + path + ". In the game, K places it next to the test models.";
    refreshFileList();
    return true;
}

std::string Editor::defaultSavePath() const {
    std::string n = name_[0] != 0 ? std::string(name_) : doc_.model().name;
    for (char& c : n) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')) c = '_';
    }
    if (n.empty()) n = "model";
    return (fs::path(modelDir_) / (n + ".fvm")).string();
}

void Editor::refreshFileList() {
    files_.clear();
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(modelDir_, ec)) {
        const std::string ext = e.path().extension().string();
        if (ext == ".fvm" || ext == ".vox") files_.push_back(e.path().string());
    }
    std::sort(files_.begin(), files_.end());
}

// --- Camera ----------------------------------------------------------------------

void Editor::setCamera(float yaw, float pitch, float distance) {
    yaw_ = yaw;
    pitch_ = pitch;
    if (distance > 0.0f) distance_ = distance;
}

void Editor::frameModel() {
    float lo[3], hi[3];
    doc_.model().bounds(lo, hi);
    const float* a = doc_.anchor();
    const float h = hi[1] - lo[1];
    const float size = std::max({hi[0] - lo[0], h, hi[2] - lo[2], 4.0f});
    target_[0] = (lo[0] + hi[0]) * 0.5f - a[0];
    target_[1] = (lo[1] + hi[1]) * 0.5f - a[1];
    target_[2] = (lo[2] + hi[2]) * 0.5f - a[2];
    distance_ = size * 0.75f / kTanHalfFov + size * 0.5f;
}

void Editor::camera(float eye[3], float right[3], float up[3], float fwd[3]) const {
    const float cp = std::cos(pitch_);
    eye[0] = target_[0] + distance_ * std::sin(yaw_) * cp;
    eye[1] = target_[1] + distance_ * std::sin(pitch_);
    eye[2] = target_[2] + distance_ * std::cos(yaw_) * cp;
    for (int k = 0; k < 3; ++k) fwd[k] = target_[k] - eye[k];
    normalize(fwd);
    const float worldUp[3] = {0, 1, 0};
    cross(fwd, worldUp, right);
    normalize(right);
    cross(right, fwd, up);
}

void Editor::viewport(int width, int height, float out[4]) const {
    out[0] = leftW_;
    out[1] = menuH_;
    out[2] = std::max(16.0f, float(width) - leftW_ - rightW_);
    out[3] = std::max(16.0f, float(height) - menuH_ - bottomH_);
}

Editor::Ray Editor::rayAt(float x, float y, int width, int height) const {
    float eye[3], right[3], up[3], fwd[3], vp[4];
    camera(eye, right, up, fwd);
    viewport(width, height, vp);
    const float cx = vp[0] + vp[2] * 0.5f, cy = vp[1] + vp[3] * 0.5f;
    const float nx = (x - cx) / (vp[3] * 0.5f), ny = -(y - cy) / (vp[3] * 0.5f);
    Ray r;
    for (int k = 0; k < 3; ++k) {
        r.o[k] = eye[k];
        r.d[k] = fwd[k] + (right[k] * nx + up[k] * ny) * kTanHalfFov;
    }
    normalize(r.d);
    return r;
}

bool Editor::project(const float p[3], int width, int height, float out[2]) const {
    float eye[3], right[3], up[3], fwd[3], vp[4];
    camera(eye, right, up, fwd);
    viewport(width, height, vp);
    const float d[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
    const float z = dot(d, fwd);
    if (z < 0.1f) return false;
    const float nx = dot(d, right) / (z * kTanHalfFov), ny = dot(d, up) / (z * kTanHalfFov);
    out[0] = vp[0] + vp[2] * 0.5f + nx * vp[3] * 0.5f;
    out[1] = vp[1] + vp[3] * 0.5f - ny * vp[3] * 0.5f;
    return true;
}

ModelViewParams Editor::viewParams(int width, int height) const {
    ModelViewParams v;
    camera(v.eye, v.right, v.up, v.forward);
    v.tanHalfFov = kTanHalfFov;
    viewport(width, height, v.viewport);
    v.grid = grid_;
    v.time = time_;
    v.selectedPart = selected_;
    v.solo = solo_ && selected_ >= 0;
    v.brushRadius = float(brush_);
    if (hoverValid_ && pose_ == Pose::Rest) {
        int part, mv[3];
        doc_.target(tool_, hover_, paintIntoSelected_ ? selected_ : -1, part, mv);
        if (tool_ == Tool::Paint) {
            // The ghost voxel goes in the grid of the part it joins; the
            // view's part grids start at each part's origin.
            if (part >= 0) {
                const ModelPart& p = doc_.model().parts[size_t(part)];
                v.ghostPart = part;
                for (int k = 0; k < 3; ++k) v.ghostCell[k] = mv[k] - p.origin[k];
                v.ghostColour = colour_;
            }
        } else if (tool_ != Tool::Pick) {
            const ModelPart& p = doc_.model().parts[size_t(hover_.part)];
            v.hoverPart = hover_.part;
            for (int k = 0; k < 3; ++k) v.hoverCell[k] = hover_.voxel[k] - p.origin[k];
            if (tool_ == Tool::Fill) v.brushRadius = 0.0f;
        } else {
            const ModelPart& p = doc_.model().parts[size_t(hover_.part)];
            v.hoverPart = hover_.part;
            v.brushRadius = 0.0f;
            for (int k = 0; k < 3; ++k) v.hoverCell[k] = hover_.voxel[k] - p.origin[k];
        }
    }
    return v;
}

std::vector<Mat34> Editor::partTransforms() const {
    if (pose_ == Pose::Rest) return doc_.transforms(nullptr);
    const float speed = pose_ == Pose::Walk ? 1.4f : pose_ == Pose::Run ? 3.6f : 0.0f;
    const ModelPose pose = animate(doc_.model(), speed, phase_, 0.35f * std::sin(poseTime_ * 0.7f), poseTime_);
    return doc_.transforms(&pose);
}

// --- Frame -----------------------------------------------------------------------

void Editor::frame(float dt, int width, int height) {
    time_ += dt;
    if (pose_ != Pose::Rest) {
        poseTime_ += dt;
        const float speed = pose_ == Pose::Walk ? 1.4f : pose_ == Pose::Run ? 3.6f : 0.0f;
        phase_ += dt * (2.0f + speed * 2.6f) * (speed > 0.0f ? 1.0f : 0.0f);
    }
    uiScale_ = std::clamp(float(height) / 900.0f, 1.0f, 2.5f);
    leftW_ = std::round(300.0f * uiScale_);
    rightW_ = std::round(270.0f * uiScale_);
    bottomH_ = std::round(64.0f * uiScale_);

    menuBar();
    leftPanel(width, height);
    rightPanel(width, height);
    bottomBar(width, height);
    shortcuts();
    viewInput(dt, width, height);
    if (showBones_) drawBones(width, height);
}

void Editor::menuBar() {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            for (int k = 0; k < int(TemplateKind::Count); ++k) {
                const std::string label = std::string("New ") + templateName(TemplateKind(k));
                if (ImGui::MenuItem(label.c_str())) newFromTemplate(TemplateKind(k), templateOptions_);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Save", "Ctrl+S")) save(path_);
            if (ImGui::MenuItem("Quit", "Esc")) quit_ = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, doc_.canUndo())) doc_.undo();
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, doc_.canRedo())) doc_.redo();
            ImGui::Separator();
            if (ImGui::MenuItem("Find bones again")) {
                doc_.pushUndo();
                doc_.autoBones();
            }
            if (ImGui::MenuItem("Stand the model on the floor")) {
                doc_.recentre();
                frameModel();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("Floor grid", "G", &grid_);
            ImGui::MenuItem("Bones", "J", &showBones_);
            ImGui::MenuItem("Solo the selected part", "O", &solo_);
            ImGui::Separator();
            if (ImGui::MenuItem("Front", "1")) setCamera(0.0f, 0.1f, distance_);
            if (ImGui::MenuItem("Side", "3")) setCamera(kPi * 0.5f, 0.1f, distance_);
            if (ImGui::MenuItem("Top", "7")) setCamera(0.0f, 1.45f, distance_);
            if (ImGui::MenuItem("Frame the model", "Home")) frameModel();
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Help")) {
            ImGui::TextUnformatted(
                "Left mouse: use the tool      Right drag (or Alt + left): turn the view\n"
                "Middle drag (or Shift + right): move the view      Wheel: zoom\n"
                "Ctrl + click: select the part under the mouse\n"
                "B paint  E erase  R recolour  F fill  I pick a colour\n"
                "X mirror  [ ] brush size  Space play the pose  Ctrl+Z / Ctrl+Y undo, redo");
            ImGui::EndMenu();
        }
        menuH_ = ImGui::GetWindowSize().y;
        ImGui::EndMainMenuBar();
    }
}

void Editor::leftPanel(int, int height) {
    const ImGuiWindowFlags fixed = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings;
    ImGui::SetNextWindowPos(ImVec2(0, menuH_));
    ImGui::SetNextWindowSize(ImVec2(leftW_, float(height) - menuH_ - bottomH_));
    ImGui::Begin("Model", nullptr, fixed);

    if (ImGui::CollapsingHeader("Start from a template", ImGuiTreeNodeFlags_DefaultOpen)) {
        const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2) / 3.0f;
        for (int k = 0; k < int(TemplateKind::Count); ++k) {
            if (k % 3 != 0) ImGui::SameLine();
            const bool on = templateKind_ == TemplateKind(k);
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(templateName(TemplateKind(k)), ImVec2(bw, 0))) {
                if (templateFresh_ || templateKind_ != TemplateKind(k)) newFromTemplate(TemplateKind(k), templateOptions_);
                templateKind_ = TemplateKind(k);
            }
            if (on) ImGui::PopStyleColor();
        }
        ImGui::TextWrapped("%s", templateHint(templateKind_));
        bool remake = false;
        ImGui::PushItemWidth(-ImGui::GetFontSize() * 4.5f);
        remake |= ImGui::SliderFloat("Height", &templateOptions_.height, 0.5f, 2.0f, "%.2f");
        remake |= ImGui::SliderFloat("Build", &templateOptions_.build, 0.6f, 1.8f, "%.2f");
        remake |= ImGui::SliderFloat(templateKind_ == TemplateKind::Tree     ? "Crown"
                                     : templateKind_ == TemplateKind::Fungus ? "Cap"
                                     : templateKind_ == TemplateKind::Crate  ? "Lid"
                                                                             : "Head",
                                     &templateOptions_.head, 0.6f, 1.8f, "%.2f");
        remake |= ImGui::SliderFloat(templateKind_ == TemplateKind::Tree ? "Branches" : "Limbs", &templateOptions_.limbs,
                                     0.5f, 1.8f, "%.2f");
        ImGui::PopItemWidth();
        remake |= ImGui::Checkbox("Body to paint on (off: bones only)", &templateOptions_.blockout);
        if (remake && templateFresh_) newFromTemplate(templateKind_, templateOptions_);
        if (!templateFresh_) {
            if (ImGui::Button("Start again from this template", ImVec2(-1, 0))) {
                templateFresh_ = false;
                newFromTemplate(templateKind_, templateOptions_);
            }
            ImGui::TextDisabled("(the sliders reshape a template until you edit it)");
        }
    }

    if (ImGui::CollapsingHeader("Parts and bones", ImGuiTreeNodeFlags_DefaultOpen)) {
        const VoxelModel& m = doc_.model();
        std::vector<std::vector<int>> children(m.parts.size());
        std::vector<int> roots;
        for (size_t i = 0; i < m.parts.size(); ++i) {
            const int p = m.parts[i].parent;
            if (p >= 0 && size_t(p) < m.parts.size()) {
                children[size_t(p)].push_back(int(i));
            } else {
                roots.push_back(int(i));
            }
        }
        ImGui::BeginChild("parts", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 9.5f), ImGuiChildFlags_Borders);
        for (int r : roots) partTree(r, children);
        ImGui::EndChild();

        if (selected_ >= int(m.parts.size())) selected_ = -1;
        if (selected_ >= 0) {
            const ModelPart& p = m.parts[size_t(selected_)];
            if (partNameFor_ != selected_) {
                std::snprintf(partName_, sizeof(partName_), "%s", p.name.c_str());
                partNameFor_ = selected_;
            }
            ImGui::PushItemWidth(-ImGui::GetFontSize() * 3.5f);
            if (ImGui::InputText("Name", partName_, sizeof(partName_), ImGuiInputTextFlags_EnterReturnsTrue) ||
                ImGui::IsItemDeactivatedAfterEdit()) {
                doc_.pushUndo();
                doc_.modelForEdit().parts[size_t(selected_)].name = partName_;
                doc_.changed();
            }
            const char* parentName = p.parent >= 0 ? m.parts[size_t(p.parent)].name.c_str() : "(root)";
            if (ImGui::BeginCombo("Parent", parentName)) {
                for (int i = -1; i < int(m.parts.size()); ++i) {
                    if (i == selected_) continue;
                    // No loops: a part cannot hang from its own children.
                    bool loop = false;
                    for (int q = i; q >= 0; q = m.parts[size_t(q)].parent) {
                        if (q == selected_) {
                            loop = true;
                            break;
                        }
                    }
                    if (loop) continue;
                    if (ImGui::Selectable(i < 0 ? "(root)" : m.parts[size_t(i)].name.c_str(), i == p.parent)) {
                        doc_.pushUndo();
                        doc_.modelForEdit().parts[size_t(selected_)].parent = i;
                        doc_.changed();
                    }
                }
                ImGui::EndCombo();
            }
            float pivot[3] = {p.pivot[0], p.pivot[1], p.pivot[2]};
            if (ImGui::DragFloat3("Pivot", pivot, 0.25f, -512.0f, 512.0f, "%.1f")) {
                std::copy(pivot, pivot + 3, doc_.modelForEdit().parts[size_t(selected_)].pivot);
                doc_.changed();
            }
            if (ImGui::IsItemActivated()) doc_.pushUndo();
            ImGui::PopItemWidth();
            ImGui::TextDisabled("%zu voxels, %d x %d x %d grid", p.solidCount(), p.size[0], p.size[1], p.size[2]);
            ImGui::Checkbox("Solo", &solo_);
            ImGui::SameLine();
            ImGui::Checkbox("Paint into this part", &paintIntoSelected_);
            if (ImGui::Button("New part")) {
                const int mv[3] = {int(std::floor(p.pivot[0])), int(std::floor(p.pivot[1])), int(std::floor(p.pivot[2]))};
                doc_.pushUndo();
                char n[32];
                std::snprintf(n, sizeof(n), "part%zu", m.parts.size());
                selected_ = doc_.addPart(n, selected_, mv, uint8_t(colour_));
                paintIntoSelected_ = true;
                templateFresh_ = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Trim")) {
                doc_.pushUndo();
                doc_.trimPart(selected_);
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(m.parts.size() <= 1);
            if (ImGui::Button("Delete")) {
                doc_.pushUndo();
                doc_.deletePart(selected_);
                selected_ = -1;
                templateFresh_ = false;
            }
            ImGui::EndDisabled();
        } else {
            ImGui::TextDisabled("Select a part (or Ctrl + click it).");
        }
        if (ImGui::Button("Find bones again", ImVec2(-1, 0))) {
            doc_.pushUndo();
            doc_.autoBones();
        }
        ImGui::SetItemTooltip("Parents from the names (\"hand@arm.L\") and from which parts touch;\n"
                              "limbs turn at their top, heads at their bottom.");
    }

    imagePanel();

    if (ImGui::CollapsingHeader("File", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PushItemWidth(-ImGui::GetFontSize() * 3.5f);
        if (ImGui::InputText("Name", name_, sizeof(name_))) {
            std::snprintf(path_, sizeof(path_), "%s", defaultSavePath().c_str());
        }
        ImGui::InputText("File", path_, sizeof(path_));
        ImGui::PopItemWidth();
        if (ImGui::Button("Save")) save(path_);
        ImGui::SameLine();
        if (ImGui::Button("Open")) open(path_);
        ImGui::SameLine();
        if (ImGui::Button("Refresh list")) refreshFileList();
        ImGui::BeginChild("files", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 5.5f), ImGuiChildFlags_Borders);
        if (files_.empty()) ImGui::TextDisabled("No saved models yet");
        for (const std::string& f : files_) {
            if (ImGui::Selectable(fs::path(f).filename().string().c_str(), f == path_)) open(f);
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

// --- Picture to model ------------------------------------------------------------

namespace {

float defaultHeight(TemplateKind kind) {
    switch (kind) {
    case TemplateKind::Human: return 1.8f;
    case TemplateKind::Animal: return 0.9f;
    case TemplateKind::Tree: return 2.4f;
    case TemplateKind::Fungus: return 0.8f;
    case TemplateKind::Crate: return 0.6f;
    default: return 1.0f;
    }
}

std::string lowerExt(const std::string& path) {
    std::string e = fs::path(path).extension().string();
    for (char& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

bool isPicture(const std::string& path) {
    const std::string e = lowerExt(path);
    return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".webp";
}

}  // namespace

void Editor::dropFile(const std::string& path) {
    const std::string e = lowerExt(path);
    if (isPicture(path)) {
        std::snprintf(picture_, sizeof(picture_), "%s", path.c_str());
        status_ = "Picture: " + fs::path(path).filename().string() + ". Make a 3D model from it in the left panel.";
    } else if (e == ".glb") {
        openMesh(path);
    } else if (e == ".fvm" || e == ".vox") {
        open(path);
    } else {
        status_ = "Drop a picture (.png, .jpg), a mesh (.glb) or a model (.fvm, .vox)";
    }
}

bool Editor::openMesh(const std::string& path) {
    std::string error;
    ImportMesh m;
    if (!loadGlb(path, m, error)) {
        status_ = "Could not open the mesh: " + error;
        return false;
    }
    mesh_ = std::move(m);
    hasMesh_ = true;
    meshName_ = fs::path(path).stem().string();
    std::snprintf(meshPath_, sizeof(meshPath_), "%s", path.c_str());
    importVersion_ = 0;  // a new mesh: a new undo step
    if (!reimport()) return false;
    std::snprintf(name_, sizeof(name_), "%s", meshName_.c_str());
    std::snprintf(path_, sizeof(path_), "%s", defaultSavePath().c_str());
    frameModel();
    return true;
}

bool Editor::reimport() {
    if (!hasMesh_) return false;
    VoxelModel m;
    std::string error;
    if (!voxeliseMesh(mesh_, importOptions_, m, error)) {
        status_ = "Could not make voxels: " + error;
        return false;
    }
    m.name = meshName_;
    const bool fresh = importVersion_ != 0 && doc_.version() == importVersion_;
    doc_.replace(std::move(m), !fresh);
    importVersion_ = doc_.version();
    templateFresh_ = false;
    selected_ = -1;
    char msg[160];
    std::snprintf(msg, sizeof(msg), "%zu triangles -> %zu voxels in %zu parts", mesh_.triangleCount(),
                  doc_.model().solidCount(), doc_.model().parts.size());
    status_ = msg;
    return true;
}

void Editor::browseForPicture() {
    static const SDL_DialogFileFilter filters[] = {{"Pictures", "png;jpg;jpeg;webp"}, {"Meshes", "glb"}};
    SDL_ShowOpenFileDialog(
        [](void* self, const char* const* files, int) {
            if (files == nullptr || files[0] == nullptr) return;
            auto* ed = static_cast<Editor*>(self);
            std::lock_guard<std::mutex> lock(ed->pickedMutex_);
            ed->picked_ = files[0];
        },
        this, static_cast<SDL_Window*>(window_), filters, 2, nullptr, false);
}

void Editor::imagePanel() {
    {
        std::string picked;
        {
            std::lock_guard<std::mutex> lock(pickedMutex_);
            picked.swap(picked_);
        }
        if (!picked.empty()) dropFile(picked);
    }
    // A finished cloud job: its mesh becomes the model.
    const std::string done = cloud_.takeResult();
    if (!done.empty()) openMesh(done);

    if (!ImGui::CollapsingHeader("From a picture (AI)", ImGuiTreeNodeFlags_DefaultOpen)) return;
    ImGui::TextWrapped("A picture of one character, animal or thing, on a plain background, seen from the front.");
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 4.5f);
    ImGui::InputText("Picture", picture_, sizeof(picture_));
    ImGui::PopItemWidth();
    if (window_ != nullptr) {
        ImGui::SameLine();
        if (ImGui::Button("...")) browseForPicture();
        ImGui::SetItemTooltip("Choose a picture (or drop one on the window)");
    }

    const char* fits[] = {"Human", "Animal", "Tree", "Fungus", "Crate", "No bones (one part)"};
    int fit = int(importOptions_.fit);
    bool again = false;
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 4.5f);
    if (ImGui::Combo("Bones", &fit, fits, 6)) {
        importOptions_.fit = TemplateKind(fit);
        importOptions_.heightMetres = defaultHeight(importOptions_.fit);
        again = true;
    }
    ImGui::SetItemTooltip("Whose bones the model gets: the voxels are split into that template's parts");
    again |= ImGui::SliderFloat("Height", &importOptions_.heightMetres, 0.2f, 4.0f, "%.2f m");
    again |= ImGui::SliderInt("Colours", &importOptions_.colours, 2, 48);
    ImGui::PopItemWidth();
    if (ImGui::Button("Turn 90")) {
        importOptions_.quarterTurns = (importOptions_.quarterTurns + 1) % 4;
        again = true;
    }
    ImGui::SetItemTooltip("Turn the mesh until the model faces you in the Front view (1)");
    ImGui::SameLine();
    again |= ImGui::Checkbox("Solid inside", &importOptions_.fillInside);
    if (again && hasMesh_) reimport();

    ImGui::Spacing();
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 4.5f);
    ImGui::InputText("fal.ai key", falKey_, sizeof(falKey_), ImGuiInputTextFlags_Password);
    ImGui::PopItemWidth();
    ImGui::SetItemTooltip("Your API key from fal.ai (Dashboard > Keys). Each picture is one paid TRELLIS.2 run.");
    ImGui::Checkbox("Remember the key on this PC", &rememberKey_);

    const CloudImport::Status st = cloud_.status();
    const bool busy = cloud_.busy();
    ImGui::BeginDisabled(busy || picture_[0] == 0 || falKey_[0] == 0);
    if (ImGui::Button("Make a 3D model (fal.ai)", ImVec2(-1, 0))) {
        if (rememberKey_ && !keyFile_.empty()) {
            std::ofstream f(keyFile_, std::ios::binary | std::ios::trunc);
            f << falKey_ << "\n";
        }
        cloud_.start(picture_, falKey_, (fs::path(modelDir_) / "meshes").string());
    }
    ImGui::EndDisabled();
    if (busy) {
        char line[160];
        if (st.stage == CloudImport::Stage::Queued && st.queuePosition >= 0) {
            std::snprintf(line, sizeof(line), "%s (place %d), %.0f s", stageName(st.stage), st.queuePosition + 1, st.seconds);
        } else {
            std::snprintf(line, sizeof(line), "%s, %.0f s", stageName(st.stage), st.seconds);
        }
        const float spin = float(ImGui::GetTime() * 2.0);
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 0.6f + 0.4f * std::sin(spin)), "%s", line);
        if (ImGui::Button("Cancel", ImVec2(-1, 0))) cloud_.cancel();
    } else if (st.stage == CloudImport::Stage::Failed) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
        ImGui::TextWrapped("%s", st.message.c_str());
        ImGui::PopStyleColor();
    } else if (st.stage == CloudImport::Stage::Done) {
        ImGui::TextDisabled("Made in %.0f s", st.seconds);
    }

    ImGui::Spacing();
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 4.5f);
    ImGui::InputText("Mesh", meshPath_, sizeof(meshPath_));
    ImGui::PopItemWidth();
    ImGui::SameLine();
    if (ImGui::Button("Open")) openMesh(meshPath_);
    ImGui::SetItemTooltip("Or turn any .glb mesh into voxels (meshes the AI made are kept in my-models/meshes)");
}

void Editor::partTree(int part, const std::vector<std::vector<int>>& children) {
    const ModelPart& p = doc_.model().parts[size_t(part)];
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen |
                               ImGuiTreeNodeFlags_SpanAvailWidth;
    if (children[size_t(part)].empty()) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (part == selected_) flags |= ImGuiTreeNodeFlags_Selected;
    const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(intptr_t(part)), flags, "%s", p.name.c_str());
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) selected_ = part == selected_ ? -1 : part;
    if (open && !children[size_t(part)].empty()) {
        for (int c : children[size_t(part)]) partTree(c, children);
        ImGui::TreePop();
    }
}

void Editor::rightPanel(int width, int height) {
    const ImGuiWindowFlags fixed = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings;
    ImGui::SetNextWindowPos(ImVec2(float(width) - rightW_, menuH_));
    ImGui::SetNextWindowSize(ImVec2(rightW_, float(height) - menuH_ - bottomH_));
    ImGui::Begin("Brush", nullptr, fixed);

    const char* keys[] = {"B", "E", "R", "F", "I"};
    const float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
    for (int t = 0; t < int(Tool::Count); ++t) {
        if (t % 2 != 0) ImGui::SameLine();
        const bool on = tool_ == Tool(t);
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        char label[48];
        std::snprintf(label, sizeof(label), "%s  (%s)", toolName(Tool(t)), keys[t]);
        if (ImGui::Button(label, ImVec2(bw, 0))) tool_ = Tool(t);
        if (on) ImGui::PopStyleColor();
    }
    ImGui::Spacing();
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 5.0f);
    ImGui::SliderInt("Brush size", &brush_, 0, 6, brush_ == 0 ? "1 voxel" : "radius %d");
    ImGui::PopItemWidth();
    ImGui::Checkbox("Mirror left and right (X)", &mirror_);

    ImGui::SeparatorText("Palette");
    VoxelModel& m = doc_.modelForEdit();
    const int shown = std::min(255, paletteInUse(m) + 1);
    const float sw = std::floor((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 7) / 8.0f);
    for (int i = 1; i <= shown; ++i) {
        if ((i - 1) % 8 != 0) ImGui::SameLine();
        ImGui::PushID(i);
        const PaletteEntry& e = m.palette[size_t(i)];
        const bool on = i == colour_;
        if (on) {
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 3.0f * uiScale_);
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.85f, 0.35f, 1.0f));
        }
        if (ImGui::ColorButton("##c", swatch(e), ImGuiColorEditFlags_NoTooltip | (on ? 0 : ImGuiColorEditFlags_NoBorder),
                               ImVec2(sw, sw))) {
            colour_ = i;
            if (tool_ == Tool::Erase || tool_ == Tool::Pick) tool_ = Tool::Paint;
        }
        if (e.emissive > 0) {
            // A dot on glowing colours.
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(b.x - sw * 0.22f, a.y + sw * 0.22f), sw * 0.12f,
                                                        IM_COL32(255, 255, 255, 220));
        }
        if (on) {
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }
        ImGui::PopID();
    }
    if (colour_ >= 1 && colour_ <= 255) {
        PaletteEntry& e = m.palette[size_t(colour_)];
        float rgb[3] = {e.r / 255.0f, e.g / 255.0f, e.b / 255.0f};
        ImGui::Spacing();
        ImGui::Text("Colour %d", colour_);
        ImGui::PushItemWidth(-1);
        if (ImGui::ColorEdit3("##edit", rgb, ImGuiColorEditFlags_DisplayHex)) {
            e.r = uint8_t(std::lround(rgb[0] * 255.0f));
            e.g = uint8_t(std::lround(rgb[1] * 255.0f));
            e.b = uint8_t(std::lround(rgb[2] * 255.0f));
            doc_.changed();
        }
        if (ImGui::IsItemActivated()) doc_.pushUndo();
        int glow = e.emissive;
        if (ImGui::SliderInt("##glow", &glow, 0, 255, glow == 0 ? "No glow" : "Glow %d")) {
            e.emissive = uint8_t(glow);
            doc_.changed();
        }
        if (ImGui::IsItemActivated()) doc_.pushUndo();
        ImGui::PopItemWidth();
        if (shown < 255 && ImGui::Button("Add a colour", ImVec2(-1, 0))) {
            doc_.pushUndo();
            m.palette[size_t(shown)] = {200, 200, 200, 0};
            colour_ = shown;
            doc_.changed();
        }
    }

    ImGui::SeparatorText("This model");
    float lo[3], hi[3];
    m.bounds(lo, hi);
    ImGui::Text("%zu voxels in %zu parts", m.solidCount(), m.parts.size());
    ImGui::Text("%.2f x %.2f x %.2f m", (hi[0] - lo[0]) * m.voxelMetres, (hi[1] - lo[1]) * m.voxelMetres,
                (hi[2] - lo[2]) * m.voxelMetres);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("One voxel = %.1f cm, a third of a world voxel", m.voxelMetres * 100.0f);
    ImGui::PopStyleColor();
    ImGui::End();
}

void Editor::bottomBar(int width, int height) {
    const ImGuiWindowFlags fixed = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar;
    ImGui::SetNextWindowPos(ImVec2(0, float(height) - bottomH_));
    ImGui::SetNextWindowSize(ImVec2(float(width), bottomH_));
    ImGui::Begin("Pose", nullptr, fixed);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Preview");
    const char* names[] = {"Rest (edit)", "Idle", "Walk", "Run"};
    for (int i = 0; i < 4; ++i) {
        ImGui::SameLine();
        if (ImGui::RadioButton(names[i], pose_ == Pose(i))) pose_ = Pose(i);
    }
    ImGui::SameLine(0, ImGui::GetFontSize() * 2.0f);
    ImGui::TextDisabled("|");
    ImGui::SameLine(0, ImGui::GetFontSize() * 2.0f);
    if (pose_ != Pose::Rest) {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1.0f), "Playing: the brush works in the rest pose (Space)");
    } else if (!status_.empty()) {
        ImGui::TextUnformatted(status_.c_str());
    } else {
        ImGui::TextDisabled("%s: left click. Turn the view with the right mouse button, zoom with the wheel.",
                            toolName(tool_));
    }
    ImGui::End();
}

void Editor::shortcuts() {
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
        if (io.KeyShift) {
            doc_.redo();
        } else {
            doc_.undo();
        }
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) doc_.redo();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) save(path_);
    if (io.KeyCtrl) return;
    if (ImGui::IsKeyPressed(ImGuiKey_B, false)) tool_ = Tool::Paint;
    if (ImGui::IsKeyPressed(ImGuiKey_E, false)) tool_ = Tool::Erase;
    if (ImGui::IsKeyPressed(ImGuiKey_R, false)) tool_ = Tool::Recolour;
    if (ImGui::IsKeyPressed(ImGuiKey_F, false)) tool_ = Tool::Fill;
    if (ImGui::IsKeyPressed(ImGuiKey_I, false)) tool_ = Tool::Pick;
    if (ImGui::IsKeyPressed(ImGuiKey_X, false)) mirror_ = !mirror_;
    if (ImGui::IsKeyPressed(ImGuiKey_G, false)) grid_ = !grid_;
    if (ImGui::IsKeyPressed(ImGuiKey_J, false)) showBones_ = !showBones_;
    if (ImGui::IsKeyPressed(ImGuiKey_O, false)) solo_ = !solo_;
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) brush_ = std::max(0, brush_ - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) brush_ = std::min(6, brush_ + 1);
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) pose_ = pose_ == Pose::Rest ? Pose::Walk : Pose::Rest;
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) frameModel();
    if (ImGui::IsKeyPressed(ImGuiKey_1, false) || ImGui::IsKeyPressed(ImGuiKey_Keypad1, false)) setCamera(0.0f, 0.1f, distance_);
    if (ImGui::IsKeyPressed(ImGuiKey_3, false) || ImGui::IsKeyPressed(ImGuiKey_Keypad3, false)) setCamera(kPi * 0.5f, 0.1f, distance_);
    if (ImGui::IsKeyPressed(ImGuiKey_7, false) || ImGui::IsKeyPressed(ImGuiKey_Keypad7, false)) setCamera(0.0f, 1.45f, distance_);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) quit_ = true;
}

void Editor::viewInput(float dt, int width, int height) {
    ImGuiIO& io = ImGui::GetIO();
    float vp[4];
    viewport(width, height, vp);
    const ImVec2 mp = io.MousePos;
    const bool inView = mp.x >= vp[0] && mp.x < vp[0] + vp[2] && mp.y >= vp[1] && mp.y < vp[1] + vp[3] &&
                        !io.WantCaptureMouse;

    // Arrow keys turn the view too (for touchpads).
    if (!io.WantTextInput) {
        const float turn = 1.6f * dt;
        if (ImGui::IsKeyDown(ImGuiKey_LeftArrow)) yaw_ -= turn;
        if (ImGui::IsKeyDown(ImGuiKey_RightArrow)) yaw_ += turn;
        if (ImGui::IsKeyDown(ImGuiKey_UpArrow)) pitch_ += turn;
        if (ImGui::IsKeyDown(ImGuiKey_DownArrow)) pitch_ -= turn;
    }
    const bool orbit = ImGui::IsMouseDown(ImGuiMouseButton_Right) && !io.KeyShift;
    const bool altOrbit = ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyAlt;
    const bool pan = ImGui::IsMouseDown(ImGuiMouseButton_Middle) || (ImGui::IsMouseDown(ImGuiMouseButton_Right) && io.KeyShift);
    static bool dragging = false;
    if ((orbit || altOrbit || pan) && (inView || dragging)) {
        dragging = true;
        if (orbit || altOrbit) {
            yaw_ -= io.MouseDelta.x * 0.008f;
            pitch_ += io.MouseDelta.y * 0.008f;
        } else {
            float eye[3], right[3], up[3], fwd[3];
            camera(eye, right, up, fwd);
            const float s = distance_ * kTanHalfFov * 2.0f / vp[3];
            for (int k = 0; k < 3; ++k) target_[k] += (-right[k] * io.MouseDelta.x + up[k] * io.MouseDelta.y) * s;
        }
    } else if (!orbit && !altOrbit && !pan) {
        dragging = false;
    }
    pitch_ = std::clamp(pitch_, -1.5f, 1.5f);
    if (inView && io.MouseWheel != 0.0f) distance_ = std::clamp(distance_ * std::pow(0.88f, io.MouseWheel), 4.0f, 2000.0f);

    // The brush.
    hoverValid_ = false;
    if (inView && pose_ == Pose::Rest && !dragging) {
        const Ray r = rayAt(mp.x, mp.y, width, height);
        hoverValid_ = doc_.raycast(r.o, r.d, hover_);
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        stroking_ = false;
        strokeDone_.clear();
    }
    if (!inView || dragging || io.KeyAlt || pose_ != Pose::Rest) return;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.KeyCtrl) {
        selected_ = hoverValid_ ? hover_.part : -1;
        return;
    }
    if (io.KeyCtrl) return;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        status_.clear();
        if (!hoverValid_) return;
        if (tool_ == Tool::Pick) {
            uint8_t picked = 0;
            doc_.apply(Tool::Pick, hover_, 0, 0, false, -1, &picked);
            if (picked != 0) {
                colour_ = picked;
                tool_ = Tool::Paint;
            }
            return;
        }
        doc_.beginStroke();
        stroking_ = true;
        strokeDone_.clear();
    }
    if (stroking_ && ImGui::IsMouseDown(ImGuiMouseButton_Left) && hoverValid_) {
        // Each voxel once a stroke; a paint stroke does not build on what it
        // has just added (dragging paints along the surface, not towards you).
        const auto key = std::make_tuple(hover_.voxel[0], hover_.voxel[1], hover_.voxel[2]);
        if (strokeDone_.count(key) != 0) return;
        if (tool_ == Tool::Fill && !strokeDone_.empty()) return;
        int part, mv[3];
        doc_.target(tool_, hover_, paintIntoSelected_ ? selected_ : -1, part, mv);
        const int n = doc_.apply(tool_, hover_, uint8_t(colour_), brush_, mirror_, paintIntoSelected_ ? selected_ : -1);
        strokeDone_.insert(key);
        if (tool_ == Tool::Paint) strokeDone_.insert(std::make_tuple(mv[0], mv[1], mv[2]));
        if (n > 0) templateFresh_ = false;
    }
}

int Editor::clickAt(float x, float y, int width, int height) {
    const Ray r = rayAt(x, y, width, height);
    VoxelHit hit;
    if (!doc_.raycast(r.o, r.d, hit)) return 0;
    hover_ = hit;
    hoverValid_ = true;
    doc_.beginStroke();
    const int n = doc_.apply(tool_, hit, uint8_t(colour_), brush_, mirror_, paintIntoSelected_ ? selected_ : -1);
    if (n > 0) templateFresh_ = false;
    return n;
}

bool Editor::screenOf(const int mv[3], int width, int height, float out[2]) const {
    const float* a = doc_.anchor();
    const float p[3] = {float(mv[0]) + 0.5f - a[0], float(mv[1]) + 0.5f - a[1], float(mv[2]) + 0.5f - a[2]};
    return project(p, width, height, out);
}

void Editor::drawBones(int width, int height) {
    const VoxelModel& m = doc_.model();
    const std::vector<Mat34> xf = partTransforms();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float s = uiScale_;
    std::vector<ImVec2> at(m.parts.size());
    std::vector<bool> ok(m.parts.size(), false);
    for (size_t i = 0; i < m.parts.size(); ++i) {
        float w[3], p2[2];
        xf[i].apply(m.parts[i].pivot, w);
        if (project(w, width, height, p2)) {
            at[i] = ImVec2(p2[0], p2[1]);
            ok[i] = true;
        }
    }
    for (size_t i = 0; i < m.parts.size(); ++i) {
        const int p = m.parts[i].parent;
        if (p < 0 || !ok[i] || !ok[size_t(p)]) continue;
        const bool sel = int(i) == selected_ || p == selected_;
        dl->AddLine(at[size_t(p)], at[i], sel ? IM_COL32(255, 210, 90, 230) : IM_COL32(120, 220, 255, 150),
                    (sel ? 3.0f : 2.0f) * s);
    }
    ImGuiIO& io = ImGui::GetIO();
    int nearest = -1;
    float best = 9.0f * s;
    for (size_t i = 0; i < m.parts.size(); ++i) {
        if (!ok[i]) continue;
        const bool sel = int(i) == selected_;
        dl->AddCircleFilled(at[i], (sel ? 6.0f : 4.0f) * s, sel ? IM_COL32(255, 210, 90, 255) : IM_COL32(120, 220, 255, 220));
        dl->AddCircle(at[i], (sel ? 6.0f : 4.0f) * s, IM_COL32(10, 20, 30, 200), 0, 1.5f * s);
        const float dx = io.MousePos.x - at[i].x, dy = io.MousePos.y - at[i].y;
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d < best) {
            best = d;
            nearest = int(i);
        }
    }
    // Clicking a joint selects its part.
    if (nearest >= 0 && !io.WantCaptureMouse) {
        dl->AddText(ImVec2(at[size_t(nearest)].x + 8 * s, at[size_t(nearest)].y - 18 * s), IM_COL32(255, 240, 200, 255),
                    m.parts[size_t(nearest)].name.c_str());
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && io.KeyCtrl) selected_ = nearest;
    }
    if (selected_ >= 0 && selected_ < int(m.parts.size()) && ok[size_t(selected_)] && nearest != selected_) {
        dl->AddText(ImVec2(at[size_t(selected_)].x + 8 * s, at[size_t(selected_)].y - 18 * s),
                    IM_COL32(255, 210, 90, 255), m.parts[size_t(selected_)].name.c_str());
    }
}
