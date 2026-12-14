#pragma once

#include "voxel_model.h"

#include <cstdint>
#include <string>
#include <vector>

// The asset editor's model and its edits, without any UI: templates, the
// brush (paint, erase, recolour, fill) with mirror X, growing parts as they
// are painted past their box, picking with a ray, and undo. Edits happen in
// the rest pose, where every part sits on the same grid of model voxels, so
// a "model voxel" (mv) below is a whole-number position in the model.

enum class TemplateKind { Human, Animal, Tree, Fungus, Crate, Count };
const char* templateName(TemplateKind kind);
const char* templateHint(TemplateKind kind);

struct TemplateOptions {
    float height = 1.0f;  // overall size
    float build = 1.0f;   // widths: slim .. heavy
    float head = 1.0f;    // head (or crown, cap) size
    float limbs = 1.0f;   // arm and leg length
    bool blockout = true; // a body to paint on; off: only the bones, as thin rods
};

// A model from a template: named parts with bones (parents and pivots), the
// default palette, symmetric about x = -0.5 (mirror x -> -1 - x).
VoxelModel makeTemplate(TemplateKind kind, const TemplateOptions& options);
// The editor's starting palette: skin, hair, cloth, metal, fur, bark, leaves,
// fungus, wood, stone and a few glowing colours. Entries past it are black.
void defaultPalette(VoxelModel& model);
int defaultPaletteSize();

struct VoxelHit {
    int part = -1;
    int voxel[3] = {};   // the model voxel hit
    int normal[3] = {};  // the face it was entered through (0 0 0: the ray started inside)
    float t = 0.0f;
};

enum class Tool { Paint, Erase, Recolour, Fill, Pick, Count };
const char* toolName(Tool tool);

class EditModel {
public:
    EditModel();

    // A new model to edit: centres the view on it, finds the mirror plane,
    // clears the undo history.
    void reset(VoxelModel model);
    // The same, but as an edit: the undo history stays (with a step for this
    // change if pushUndo).
    void replace(VoxelModel model, bool pushUndo);
    const VoxelModel& model() const { return model_; }
    VoxelModel& modelForEdit() { return model_; }  // call changed() after
    void changed() { ++version_; }
    uint64_t version() const { return version_; }

    // View space (the editor's 3D view, floor at y = 0) = model voxels - anchor.
    const float* anchor() const { return anchor_; }
    void recentre();
    // Each part's model voxel to view transform in a pose (null: rest).
    std::vector<Mat34> transforms(const ModelPose* pose) const;

    // The part with a solid voxel at mv (the first, if parts overlap), or -1.
    int partAt(const int mv[3], uint8_t* colour = nullptr) const;
    uint8_t voxelIn(int part, const int mv[3]) const;
    // The nearest solid voxel along a ray in view space (rest pose).
    bool raycast(const float ro[3], const float rd[3], VoxelHit& hit) const;

    // The part a stroke would change, and the voxel: paint adds next to the
    // hit face (into intoPart if >= 0, else the part hit), the other tools
    // change the voxel hit.
    void target(Tool tool, const VoxelHit& hit, int intoPart, int& part, int mv[3]) const;

    // One stroke = one undo step: beginStroke, then any number of applies.
    void beginStroke();
    // Applies a tool at hit with a brush of `radius` voxels (0: one voxel).
    // Pick returns the colour under the brush in `picked` and changes nothing.
    // The count of voxels changed.
    int apply(Tool tool, const VoxelHit& hit, uint8_t colour, int radius, bool mirror, int intoPart,
              uint8_t* picked = nullptr);
    bool setVoxel(int part, const int mv[3], uint8_t colour);  // grows the part when needed

    // Parts.
    int addPart(const std::string& name, int parent, const int mv[3], uint8_t colour);
    void deletePart(int part);  // its children go to its parent
    void autoBones();           // parents and pivots found again from contact and names
    void trimPart(int part);    // shrinks the grid to its voxels
    int mirrorPart(int part) const;  // the .L/.R twin, else the part itself
    int mirrorSum() const { return mirrorSum_; }  // mirror: x -> mirrorSum - x

    bool undo();
    bool redo();
    bool canUndo() const { return !undo_.empty(); }
    bool canRedo() const { return !redo_.empty(); }
    void pushUndo();  // a snapshot before a change made outside apply (palette, bones)

private:
    struct Snapshot {
        std::vector<ModelPart> parts;
        std::array<PaletteEntry, 256> palette;
        std::string name;
    };
    Snapshot snapshot() const;
    void restore(const Snapshot& s);

    VoxelModel model_;
    float anchor_[3] = {};
    int mirrorSum_ = -1;
    uint64_t version_ = 1;
    std::vector<Snapshot> undo_, redo_;
};
