#pragma once

#include "editor/cloud_import.h"
#include "editor/edit_model.h"
#include "editor/mesh_import.h"
#include "editor/model_viewer.h"

#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <vector>

// The asset editor (fve --editor): a template to start from (human, animal,
// tree, fungus, crate) with sliders for its proportions, a brush that paints,
// erases, recolours and fills voxels on the parts (mirrored across x if
// wanted), a palette with glow, the bones as a tree with pivots, preview
// poses (idle, walk, run), and saving to .fvm for the game. Its panels are
// Dear ImGui windows round a 3D view (ModelViewer). Call frame() between
// ImGui::NewFrame and ImGui::Render.
class Editor {
public:
    enum class Pose { Rest, Idle, Walk, Run };

    // modelDir: where models are saved and listed (made if missing).
    explicit Editor(std::string modelDir);

    // The panels, camera and brush for one frame; width x height: the
    // window in pixels.
    void frame(float dt, int width, int height);
    bool quitRequested() const { return quit_; }

    // What the 3D view needs this frame.
    ModelViewParams viewParams(int width, int height) const;
    std::vector<Mat34> partTransforms() const;
    const EditModel& doc() const { return doc_; }
    EditModel& doc() { return doc_; }

    // Also used by the headless self-test.
    void newFromTemplate(TemplateKind kind, const TemplateOptions& options);
    bool open(const std::string& path);
    bool save(const std::string& path);
    std::string defaultSavePath() const;
    void setTool(Tool tool) { tool_ = tool; }
    void setColour(int index) { colour_ = index; }
    void setBrush(int radius) { brush_ = radius; }
    void setMirror(bool on) { mirror_ = on; }
    void setPose(Pose pose) { pose_ = pose; }
    void setSolo(bool on) { solo_ = on; }
    void setSelected(int part) { selected_ = part; }
    void setShowBones(bool on) { showBones_ = on; }
    void setCamera(float yaw, float pitch, float distance);  // distance 0: keep
    void frameModel();
    void advancePose(float seconds) { poseTime_ += seconds; }
    // A click of the current tool at a pixel of the window (as frame() would
    // do for a mouse click); the count of voxels changed.
    int clickAt(float x, float y, int width, int height);
    // Where a model voxel's middle is on screen (false: behind the camera).
    bool screenOf(const int mv[3], int width, int height, float out[2]) const;
    const std::string& status() const { return status_; }

    // Picture to model. window: the SDL_Window (for the file dialog), or null.
    void setWindow(void* window) { window_ = window; }
    // A file dropped on the window: a picture, a mesh (.glb) or a model.
    void dropFile(const std::string& path);
    // Loads a .glb and turns it into the model (with importOptions()).
    bool openMesh(const std::string& path);
    VoxeliseOptions& importOptions() { return importOptions_; }
    bool reimport();  // again from the same mesh with the current options

private:
    struct Ray {
        float o[3], d[3];
    };
    void camera(float eye[3], float right[3], float up[3], float fwd[3]) const;
    void viewport(int width, int height, float out[4]) const;
    Ray rayAt(float x, float y, int width, int height) const;
    bool project(const float p[3], int width, int height, float out[2]) const;

    void menuBar();
    void leftPanel(int width, int height);
    void rightPanel(int width, int height);
    void bottomBar(int width, int height);
    void viewInput(float dt, int width, int height);
    void drawBones(int width, int height);
    void partTree(int part, const std::vector<std::vector<int>>& children);
    void refreshFileList();
    void shortcuts();
    void imagePanel();
    void browseForPicture();

    EditModel doc_;
    std::string modelDir_;
    std::vector<std::string> files_;
    char path_[512] = {};
    char name_[64] = {};
    std::string status_;
    bool quit_ = false;

    // Template.
    TemplateKind templateKind_ = TemplateKind::Human;
    TemplateOptions templateOptions_;
    bool templateFresh_ = true;  // no edits since the template was made: sliders remake it

    // Brush.
    Tool tool_ = Tool::Paint;
    int colour_ = 7;
    int brush_ = 0;
    bool mirror_ = true;
    bool paintIntoSelected_ = false;
    bool stroking_ = false;
    std::set<std::tuple<int, int, int>> strokeDone_;  // voxels this stroke already changed
    VoxelHit hover_;
    bool hoverValid_ = false;

    // Parts.
    int selected_ = -1;
    bool solo_ = false;
    bool showBones_ = true;
    char partName_[64] = {};
    int partNameFor_ = -2;

    // View.
    float yaw_ = 0.55f, pitch_ = 0.28f, distance_ = 60.0f;
    float target_[3] = {0, 14, 0};
    bool grid_ = true;
    float time_ = 0.0f;
    float uiScale_ = 1.0f;
    float leftW_ = 0, rightW_ = 0, menuH_ = 0, bottomH_ = 0;

    // Picture to model.
    CloudImport cloud_;
    ImportMesh mesh_;
    bool hasMesh_ = false;
    std::string meshName_;
    VoxeliseOptions importOptions_;
    uint64_t importVersion_ = 0;  // the model's version right after an import (unchanged: still fresh)
    char picture_[512] = {};
    char meshPath_[512] = {};
    char falKey_[128] = {};
    bool rememberKey_ = true;
    std::string keyFile_;
    void* window_ = nullptr;
    std::mutex pickedMutex_;
    std::string picked_;  // from the file dialog (another thread)

    // Preview pose.
    Pose pose_ = Pose::Rest;
    float poseTime_ = 0.0f, phase_ = 0.0f;
};
