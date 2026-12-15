# Flow Voxel Engine

A voxel engine for an underground mining game where flow simulation is the core mechanic: lava, water, steam, toxic gas, explosive gas and light move through caverns that the player opens and closes with pickaxes, drills, explosives and, a drill vehicle.

Plan: [Flow-Physics Voxel Engine: Initial Plan](https://claude.ai/artifact/Gk5b7v5RAaEu7iyTNoMhKM)

## Status: large world

Phase 0 passed: a generated cave lit only by lava, with water flowing, renders far above 120 fps at 1440p on an RTX 3070 laptop. See [docs/phase0.md](docs/phase0.md) for how it is built, how to measure it, and the controls, and [docs/micro-voxel-sonar.md](docs/micro-voxel-sonar.md) for the look and the sonar.

Flows: lava flows and cools to basalt, water boils to steam on lava, toxic gas sinks, explosive gas rises and burns. See [docs/flows.md](docs/flows.md). (The plan calls this Phase 2; it was brought ahead of Phase 1's streaming and edits.)

Digging and explosives: a pickaxe, a drill and charges change the cave, and the flows follow the new space; burning gas blows out rock and sets off charges. See [docs/digging.md](docs/digging.md).

Sound: Every sound is synthesised from the simulation: you hear water, lava, steam, vents and fire where they are, muffled by the rock in between, with reverb worked out from the shape of the space around you; tools, blasts, lit charges, drips and the rock settling as one-shots. F2 mutes. See [docs/sound.md](docs/sound.md).

Now: a large world. The world goes on in every direction; the GPU keeps a 128 m window of it that follows the camera, new ground is generated as you go, and what you (and the flows) changed is kept when you leave and comes back when you return. F5 saves the world, F9 loads it. See [docs/streaming.md](docs/streaming.md).

Sonar map: every Q pulse maps the caves around you, through rock; N opens a rotatable 3D map of everything found so far, in the thermal and cyan sonar look. See [docs/sonar-map.md](docs/sonar-map.md).

Miner and drill vehicle: you start on foot with physics (walking, jumping, swimming, steps); E gets into the drill vehicle parked nearby, which bores a tunnel as it drives and breaches magma veins as lava. F switches to the old free-fly camera. See [docs/miner-vehicle.md](docs/miner-vehicle.md).

First map: `fve --world sinkhole` is the jungle sinkhole, a sunlit garden at the bottom of a 64 m hole with a waterfall, then drowned galleries, dry caves and halls, a hot zone and a lava floor to dig down through, inside an unbreakable granite edge. The window now also moves up and down, so the world can be deeper than the window. See [docs/first-map.md](docs/first-map.md).

March prepass: rays at the corners of each 8x8 pixel block find how far the view is open, and every pixel's ray starts there; the image is unchanged. Off by default (slower on the RTX 3070); F6 or `--prepass` turns it on. On foot, the eye height glides over voxel steps. See [docs/march-prepass.md](docs/march-prepass.md).

Voxel models: characters, creatures and props made of voxels on bones, from MagicaVoxel `.vox` files or the engine's own `.fvm`, walking with a procedural gait. `fve --creatures` (or K in game) places a test miner, hound and glowing fungus. See [docs/voxel-models.md](docs/voxel-models.md).

Asset editor: `fve --editor` makes voxel models from templates (human, animal, tree, fungus, crate) with proportion sliders, a paint/erase/recolour/fill brush with mirror, a palette with glow, a bone tree and walk/run previews; saved models go in `my-models` and K places them in the game. See [docs/asset-editor.md](docs/asset-editor.md).

Loading screen: the window opens straight onto a looping flyover of the sinkhole (rendered by the engine itself) with a progress bar, what is loading now (memory, shaders, world, light) and a tip, then fades into the game once the light has settled. See [docs/loading-screen.md](docs/loading-screen.md).

Living cave: grazers come out of the dark to eat the moss that beacon light grows, and breed while it lasts; once a herd has gathered, a pale stalker comes for them, then for you, creeping closer while the lamp is off it and bolting when the beam finds it; beacons keep it at bay. Tool 6, the scraper, scrubs moss off the rock. See [docs/ecology.md](docs/ecology.md).

Bounce light: lava, beacon, fire and sky light bounces off the rock and lights big caverns, through a hierarchical irradiance cache (one ray per sample, coarser levels fill in while fine ones gather samples). F8 or `--no-bounce` to compare. See [docs/bounce-light.md](docs/bounce-light.md).

## Stack

- C++20, CMake 3.25+, vcpkg (manifest mode)
- Vulkan 1.3, compute shaders only (install the [LunarG Vulkan SDK](https://vulkan.lunarg.com/), which also provides `glslc`)
- SDL3 for windowing and input
- Tracy for profiling (optional, off by default: configure with `-DFVE_PROFILE=ON` and run with the Tracy server connected; without one, the client froze the program after a few seconds)
- Sound: SDL3 audio output, our own synthesis, spatialisation and reverb (no middleware)
- Coming later: Jolt Physics, Dear ImGui

## Build (Windows)

```powershell
# One-time: install Visual Studio 2022 (Desktop C++), the Vulkan SDK, and vcpkg
git clone https://github.com/microsoft/vcpkg $env:USERPROFILE\vcpkg
& $env:USERPROFILE\vcpkg\bootstrap-vcpkg.bat
$env:VCPKG_ROOT = "$env:USERPROFILE\vcpkg"

cmake --preset windows-release
cmake --build --preset windows-release
.\build\windows-release\Release\fve.exe
```

## Build (Linux)

Needs the Vulkan headers and loader, `glslc`, Ninja, and SDL3 (from your distro or built from source).

```bash
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release   # add -DCMAKE_PREFIX_PATH=... if SDL3 is not system-wide
cmake --build build/linux
./build/linux/fve --headless --extent-m 32 --frames 60 --screenshot shot.ppm
```

## Layout

| Path | Contents |
| --- | --- |
| `src/` | Engine and game code |
| `shaders/` | GLSL compute and graphics shaders, compiled to SPIR-V at build time |
| `docs/` | Design notes and phase results |
