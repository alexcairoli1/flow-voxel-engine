#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Voxel models for characters, creatures and props: a set of parts, each a
// small dense grid of palette indices that moves rigidly with one bone.
//
// Units: model voxels. By default a model voxel is a third of a world voxel
// (6.7 cm at 20 cm), the size of the micro-voxel look's sub-voxels, so a
// 1.8 m miner is 27 model voxels tall. Axes as in the world: y up, the model
// faces +z.
//
// Bones: every part has one bone. A part turns about its pivot (the joint
// with its parent part), so a pose is one rotation per part, applied down the
// chain from the root.

struct Mat34 {
    // Rows of a 3x4 matrix: p' = R p + t, with R the left 3x3 and t column 3.
    float m[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};

    static Mat34 identity() { return {}; }
    static Mat34 translation(float x, float y, float z);
    static Mat34 rotationY(float radians);
    static Mat34 rotationX(float radians);
    static Mat34 rotationZ(float radians);
    static Mat34 scale(float s);
    Mat34 operator*(const Mat34& b) const;
    void apply(const float p[3], float out[3]) const;
    // General inverse (the 3x3 part need not be a pure rotation).
    Mat34 inverse() const;
};

struct PaletteEntry {
    uint8_t r = 0, g = 0, b = 0;
    uint8_t emissive = 0;  // 0..255: glow strength (eyes, lamps, status lights)
};

struct ModelPart {
    std::string name;
    int parent = -1;          // index of the parent part; -1 for the root
    int origin[3] = {};       // model voxel of the grid's first cell
    int size[3] = {};         // cells along x, y, z (each at most 255)
    float pivot[3] = {};      // joint with the parent, model voxels
    std::vector<uint8_t> voxels;  // x fastest, then y, then z; 0 = empty

    uint8_t at(int x, int y, int z) const {
        return voxels[(size_t(z) * size_t(size[1]) + size_t(y)) * size_t(size[0]) + size_t(x)];
    }
    size_t solidCount() const;
};

// How a part moves in the procedural animations, found from its name.
enum class PartRole : uint8_t { Body, Head, Neck, Tail, ArmL, ArmR, LegL, LegR, LegFrontL, LegFrontR, LegBackL, LegBackR, Other };
PartRole roleFromName(const std::string& name);

struct VoxelModel {
    std::string name;
    std::array<PaletteEntry, 256> palette{};  // entry 0 unused (empty)
    std::vector<ModelPart> parts;
    float voxelMetres = 0.2f / 3.0f;  // size of one model voxel

    // Bounds of all parts in model voxels (rest pose).
    void bounds(float lo[3], float hi[3]) const;
    size_t solidCount() const;
    bool fourLegged() const;  // has front and back legs: animate as a quadruped
};

// MagicaVoxel .vox (version 150 / 200). Every shape in the scene becomes a
// part, named after its transform node ("head", "leg.L", ...); translations
// are applied, rotations other than none are refused. Axes are converted from
// MagicaVoxel's z-up to y-up, with MagicaVoxel's front (-y) facing +z.
// Emissive materials (MATL _type _emit) set the palette's glow.
// Skeleton: see buildSkeleton.
bool loadVox(const std::string& path, VoxelModel& model, std::string& error);

// Parents and pivots for parts that do not have them. A part named
// "child@parent" takes that parent; the others hang from the part they touch
// that is nearest the root (the part named body, torso, pelvis or hip, else
// the biggest). A pivot is the middle of where a part meets its parent.
void buildSkeleton(VoxelModel& model);

// The engine's own format (.fvm): palette, parts with bones, voxels
// run-length coded. Little-endian.
bool saveFvm(const std::string& path, const VoxelModel& model, std::string& error);
bool loadFvm(const std::string& path, VoxelModel& model, std::string& error);
// Either format, by extension.
bool loadModel(const std::string& path, VoxelModel& model, std::string& error);

// A pose: the turn of each part about its pivot, relative to the rest pose.
struct ModelPose {
    std::vector<Mat34> local;  // one per part (identity: rest)
};

// Procedural motion until the editor makes clips: a walk cycle whose stride
// follows speed (metres per second; 0 stands idle, breathing), at phase
// (radians, advanced by the caller), with the head turned by look (radians).
ModelPose animate(const VoxelModel& model, float speed, float phase, float look, float time);

// Each part's model-voxel to world-voxel transform, for a model standing with
// the middle of its underside at position (world voxels) turned by yaw, in a
// world of worldVoxelMetres voxels.
std::vector<Mat34> partTransforms(const VoxelModel& model, const ModelPose& pose, const float position[3],
                                  float yaw, float worldVoxelMetres);
