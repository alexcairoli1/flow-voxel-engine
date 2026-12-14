#pragma once

#include <cstdint>
#include <string>

struct EditorOptions {
    bool headless = false;   // run the self-test instead of opening a window
    bool validation = false;
    bool vsync = true;
    uint32_t width = 1600, height = 900;
    std::string open;        // a model to open at the start (.fvm or .vox)
    std::string testDir;     // headless: where the self-test writes its screenshots
    std::string testMesh;    // headless: also turn this .glb into voxels (fitted to testMeshFit)
    std::string testMeshFit = "animal";
};

// fve --editor: the asset editor (src/editor/editor.h). Headless, a
// self-test: every template, brush strokes, undo, save and open, and
// screenshots of the editor into testDir.
int runEditor(const EditorOptions& options);
