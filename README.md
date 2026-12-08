# Flow Voxel Engine

A voxel engine for an underground mining game where flow simulation is the core mechanic: lava, water, steam, toxic gas, explosive gas and light move through caverns that the player opens and closes with pickaxes, drills, explosives and, later, a drill vehicle.

Plan: [Flow-Physics Voxel Engine: Initial Plan](https://claude.ai/artifact/Gk5b7v5RAaEu7iyTNoMhKM)

## Status: Phase 0 (tech spike)

Phase 0 must show that one generated 128 m cave, lit only by lava and with water flowing, renders at 120 fps at 1440p on an RTX 3070-class GPU. Nothing else gets built until that works. See [docs/phase0.md](docs/phase0.md).

## Stack

- C++20, CMake 3.25+, vcpkg (manifest mode)
- Vulkan 1.3 (install the [LunarG Vulkan SDK](https://vulkan.lunarg.com/))
- SDL3 for windowing and input
- Tracy for profiling
- Coming later: Jolt Physics, Steam Audio, FMOD Studio, Dear ImGui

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

## Layout

| Path | Contents |
| --- | --- |
| `src/` | Engine and game code |
| `shaders/` | GLSL compute and graphics shaders, compiled to SPIR-V at build time |
| `docs/` | Design notes and phase results |
