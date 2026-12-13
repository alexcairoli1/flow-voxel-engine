# Voxel models: characters, creatures and props

The engine can now draw voxel models that move with bones. This is the
engine side of the asset creator: the editor (templates plus AI image import)
will save to the same format.

![Miner, hound and glowing fungus in the spawn cave](images/voxel-models/miner-hound-fungus.jpg)

## Try it

- `fve --creatures` places the three test models (miner, hound, glowing
  fungus) in front of you. Or press **K** in the game to place them one at a
  time, 2.5 m ahead.
- `fve --model PATH[@x,y,z[,yaw]]` places any model, a MagicaVoxel `.vox` or
  an `.fvm`, at x,y,z metres facing yaw degrees, or in front of the camera.
  Repeat it for more.
- `fve --model-check PATH [--model-save OUT.fvm]` prints a model's parts and
  bones, checks it survives a save and load as `.fvm`, and can convert a
  `.vox` to `.fvm`.

Models with legs wander near where they were put: walking, stopping,
turning at walls, and turning their head towards you within 8 m. The rest
stand still as props. This is a stand-in for real creature behaviour.

## Models

- A model is a set of **parts**. Each part is a small dense grid of palette
  indices (up to 255 cells a side) that moves rigidly with one **bone**. Rigid
  parts per bone is how voxel animation usually works (Teardown, VoxEdit):
  voxels don't bend.
- A model voxel is 6.7 cm by default, a third of a world voxel, the same size
  as the micro-voxel look's sub-voxels. The test miner is 29 voxels (1.93 m)
  tall. Axes are y up, and the model faces +z.
- The palette has 256 colours, each with a glow (emissive) strength for
  eyes, lamps and status lights.

## Making models in MagicaVoxel

Until the editor exists, MagicaVoxel works:

- Make one model (shape) per part, and give each its own name in the scene
  outliner: `torso`, `head`, `arm.L`, `leg.R`, `leg.front.L`, `tail` ...
  The names choose how a part moves (legs and arms swing, heads look, tails
  wag). `.L` is the character's left, and MagicaVoxel's front (-y) becomes
  the model's front.
- **Bones are found automatically.** The root is the part named pelvis, hip,
  body, torso or chest (else the biggest). Every other part hangs from the
  part it touches most. To choose a parent yourself, name the part
  `child@parent`, e.g. `tank@torso`. Joints are where a part meets its parent.
  Limbs turn at their top end, and heads and necks at their bottom.
- Translations are kept. Rotated shapes are refused for now: reset the
  rotation in MagicaVoxel first.
- An emissive material (`Emit`) makes that palette entry glow.
- The repository keeps `.vox` files in Git LFS, so the test models are stored
  as `.fvm` in `assets/models/`. `tools/make_test_models.py` writes them as
  `.vox` to `build/test-models/` for editing; convert them back with
  `--model-check ... --model-save`.

## The .fvm format

This is the engine's own format, and the editor will write it. Everything is
little-endian: `FVM1`, version (1), name, metres per model voxel, 256 palette
entries (r, g, b, glow), then the parts. Each part has a name, parent, grid
origin, size, pivot, and run-length coded voxels. See `saveFvm` in
`src/voxel_model.cpp`. Animation clips will be added when the editor makes
them.

## How it is drawn

`shaders/models.glsl`, called from `march.comp` right after the drill vehicle:

- For every part, the CPU sends the transform from window voxels to the
  part's grid cells, plus each instance's bounding box. Palettes and voxels
  are uploaded once, at four palette indices to a word.
- Per pixel, every instance whose box the ray hits in front of the terrain
  is tested part by part. The ray goes into the part's grid space without
  being normalised, so distances along it stay world distances. A DDA of at
  most 160 steps walks the cells.
- Shading uses the same light as the vehicle: the lava light volume, the
  spot lights (helmet lamp, headlights) and the ambient floor. On top of that
  there's a groove on the cell edges and a small per-cell tint (the
  micro-voxel look), a little sheen, and glow from emissive palette entries.
- Limits: 16 models, 32 instances on screen, 512 parts, 4 MB of voxels
  (binding 30).
- Not yet: models don't cast shadows in the spot light shadow maps, don't
  block the tools' crosshair, and don't show in the sonar's thermal view.

## Animation

`animate()` in `src/voxel_model.cpp` is procedural for now. It gives a walk
whose stride follows speed: legs swing (diagonal pairs for four legs), arms
swing against the legs, lower limbs bend, and the body bobs and sways.
Standing still, the model breathes, its head turns and its tail wags.
`partTransforms()` chains each part's turn about its pivot down from the root.

## Cost

On llvmpipe (the CPU renderer, cloud test machine) at 960x540, with the three
test models filling much of the view, the march went from 114.8 to 129.6 ms
(+13%); after merging the march prepass, 116.6 to 124.0 ms (+6%). It costs nothing with no model on screen, because the instance box
test fails first. RTX 3070 numbers still to measure.

## Next

The editor (asset creator, mockup A + B): skeleton templates, palette,
painting, AI image to voxel. It saves `.fvm` with animation clips.
