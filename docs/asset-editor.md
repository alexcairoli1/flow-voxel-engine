# Asset editor

`fve --editor` opens the asset editor: make characters, animals, plants and
objects out of voxels on bones, for the game's voxel models
([voxel-models.md](voxel-models.md)). It combines the two halves of the creator
designed in the "voxel asset creator" mockups: A, a template editor, and B,
turning a picture into a voxel model with AI.

On Windows, double-click `open-editor.bat` in the repository folder (or drop a
picture, `.glb` mesh or model on it).

![The editor](images/asset-editor/paint.jpg)

## Using it

- **Start from a template** (left): Human, Animal (four legs, neck, tail),
  Tree, Fungus, Crate. Sliders for height, build, head (crown, cap, lid) and
  limbs reshape it live until you make the first edit; "Body to paint on"
  off gives only the bones as thin rods to build round.
- **Brush** (right): Paint (B) adds voxels on the face under the mouse,
  Erase (E), Recolour (R), Fill (F) recolours every touching voxel of the same
  colour in that part, Pick colour (I). Brush size 1 voxel to radius 6.
  Mirror (X) repeats every stroke on the other side, into the `.L`/`.R` twin
  part. Dragging paints along the surface (it does not pile up towards you).
  A see-through cube shows where Paint will put the next voxel.
- **Palette**: click a swatch; edit it with the colour picker; the glow
  slider makes it light up (eyes, lamps, fungus spots; the game shows glow
  too). A white dot marks glowing colours. "Add a colour" for more (255).
- **Parts and bones**: the bone tree; click a part (or Ctrl + click it in the
  view, or its joint) to select it. Rename it, change its parent, drag its
  pivot (where it turns), Solo (the rest goes grey), "Paint into this part"
  (new voxels go in the selected part wherever you paint: how to grow a
  new limb), New part, Trim (shrink its box to its voxels), Delete.
  "Find bones again" rebuilds parents and pivots from names and contact, as
  for imported `.vox` files.
- **Preview** (bottom): Rest (where you edit), Idle, Walk, Run, with the
  game's procedural animation. Space toggles Walk.
- **File**: name, Save (`Ctrl+S`), Open (`.fvm` or MagicaVoxel `.vox`), and the
  list of models in `my-models` next to the exe.
- **View**: right drag (or Alt + left drag, or the arrow keys) turns, middle
  drag (or Shift + right drag) moves, the wheel zooms; 1 front, 3 side,
  7 top, Home frames the model; G floor grid (lines every voxel and every
  world voxel), J bones, O solo. Undo `Ctrl+Z`, redo `Ctrl+Y` (100 steps).

Parts grow when painted past their box (up to 255 voxels a side). One model
voxel is 6.7 cm, a third of a world voxel; the human template is 1.93 m.

## From a picture (AI)

The "From a picture (AI)" panel on the left:

1. **Picture**: type a path, click `...` to choose one, or drop the file on the
   window. One character, animal or thing, on a plain background, seen
   from the front, works best.
2. **fal.ai key**: the image-to-3D model runs on [fal.ai](https://fal.ai)
   (TRELLIS.2, `fal-ai/trellis-2`) on your own account, and each picture is
   one paid run. Make a key under Dashboard > Keys and paste it in.
   "Remember the key" keeps it in your settings folder
   (`%APPDATA%\FlowVoxel\AssetEditor\fal_key.txt`); `FAL_KEY` in the
   environment also works.
3. **Make a 3D model**: the picture goes to fal's file store, the job waits in
   fal's queue and runs (about half a minute to a few minutes), and the mesh
   comes back as a `.glb` in `my-models/meshes`. Cancel stops it.
4. The mesh becomes voxels straight away:
   - **Bones**: which template's bones it gets (human, animal, tree,
     fungus, crate, or none for a one-part prop). Each voxel goes to the
     template part nearest the same place in the template, scaled to the
     same box, and the pivots come along. A model posed like the template
     (arms down) splits best; check the parts with Solo and fix them with
     "Paint into this part".
   - **Height** (metres), **Colours** (the palette it is reduced to,
     2 to 48, k-means), **Turn 90** (until it faces you in the Front view)
     and **Solid inside**. These rebuild the model until you edit it.
5. Edit, preview and save it like any other model.

Any `.glb` (glTF binary) mesh opens the same way, under "Mesh". Draco or
meshopt compressed meshes are not supported yet. HTTPS goes through the
`curl.exe` that Windows 10 and 11 ship, so nothing else needs installing.
The key is sent in a header file that is deleted afterwards, never on a
command line.

A local option (TripoSR on the GPU, free and offline) is planned behind the
same panel.

## In the game

Saved models go to `my-models` next to `fve.exe`. In the game, K places the
test models (miner, hound, fungus) and then every model in `my-models`, in
turn, 2.5 m in front of you; ones with legs walk about. `fve --model
my-models/NAME.fvm` places one at the start. Part names decide how a part
moves: `leg`/`shin`/`thigh`/`foot`, `arm`/`forearm`/`hand`, `head`, `neck`,
`tail`, with `.L`/`.R` for the sides and `front`/`back` for four legs (see
[voxel-models.md](voxel-models.md)).

## How it is built

- `src/editor/edit_model.*`: the model being edited (no UI): templates, the
  brush with mirror, growing parts, picking by a ray through the rest pose
  (all parts share one grid there), undo snapshots.
- `src/editor/editor.*`: the panels (Dear ImGui), camera, input, bone overlay.
- `src/editor/model_viewer.*` and `shaders/model_view.comp`: the 3D view, a
  compute pass that traces the model with the game's own model tracer
  (`shaders/models.glsl`, now split into `traceModels` and the game's
  `applyModels`) in a studio: key light with shadows, fill, rim, floor grid.
  ImGui draws over it with dynamic rendering (enabled in `gpu.cpp`; core in
  Vulkan 1.3), then it is copied to the window.
- `src/model_gpu.*`: the model buffer, shared by the game and the editor.
- `src/editor/mesh_import.*`: `.glb` loading (cgltf, stb_image) and the
  voxeliser (surface sampling with texture colours, inside fill, k-means
  palette, splitting into a template's parts).
- `src/editor/cloud_import.*`: the fal.ai job (upload, queue, poll, download)
  on a worker thread through curl.
- `src/editor/editor_app.cpp`: the window loop, and the headless self-test.
- Dear ImGui v1.91.9b is in `third_party/imgui` (MIT); the font is Roboto
  Medium (Apache 2.0, `assets/fonts`); cgltf v1.15 (MIT) and stb_image
  v2.34 (public domain / MIT) are in `third_party/cgltf` and `third_party/stb`.

## Self-test

`fve --editor --headless --editor-test DIR` checks every template (one root
bone, voxels), a mirrored paint stroke (symmetric), undo and redo, erase,
fill, a part growing, save and open again, voxelising a made-up cube (solid,
the right size), and writes screenshots of the editor (1600x900) into DIR.
Add `--edit PATH` to also open a model, and `--editor-mesh PATH[@fit]` to
also turn a `.glb` into voxels with a template's bones.

| | | |
|---|---|---|
| ![](images/asset-editor/human.jpg) | ![](images/asset-editor/animal_walk.jpg) | ![](images/asset-editor/bones_only.jpg) |
| ![](images/asset-editor/tree.jpg) | ![](images/asset-editor/fungus.jpg) | ![](images/asset-editor/crate.jpg) |
| ![](images/asset-editor/solo.jpg) | ![](images/asset-editor/opened.jpg) | |
