#pragma once

#include "editor/edit_model.h"
#include "voxel_model.h"

#include <cstdint>
#include <string>
#include <vector>

// Turning a textured mesh (glTF binary, .glb: what image-to-3D models such as
// TRELLIS.2 and TripoSR give back) into a voxel model: the surface is sampled
// into voxels with the texture's colours, the inside filled, the colours
// reduced to a small palette, and the voxels split into the parts (bones) of
// one of the editor's templates by where they sit in the model.

struct ImportMaterial {
    float factor[4] = {1, 1, 1, 1};  // base colour factor (linear, as stored)
    int width = 0, height = 0;       // base colour texture (sRGB), if any
    std::vector<uint8_t> rgba;
};

struct ImportMesh {
    std::vector<float> positions;    // xyz per vertex (scene units, y up)
    std::vector<float> uvs;          // uv per vertex (0 0 if none)
    std::vector<float> colours;      // rgb per vertex (1 1 1 if none)
    std::vector<uint32_t> indices;   // triangles
    std::vector<int> triMaterial;    // per triangle, into materials (-1: none)
    std::vector<ImportMaterial> materials;
    size_t triangleCount() const { return indices.size() / 3; }
};

// Every mesh in the file's default scene, placed by its node transforms
// (skins and morphs ignored: the bind pose).
bool loadGlb(const std::string& path, ImportMesh& mesh, std::string& error);

struct VoxeliseOptions {
    // The template whose bones the model gets; Count: one part, no bones.
    TemplateKind fit = TemplateKind::Human;
    float heightMetres = 1.8f;
    int colours = 16;      // palette entries to reduce to (2..64)
    int quarterTurns = 0;  // turns about y, 90 degrees each (to face +z)
    bool fillInside = true;
};

// The model, or false with a message (an empty mesh, say).
bool voxeliseMesh(const ImportMesh& mesh, const VoxeliseOptions& options, VoxelModel& model, std::string& error);
