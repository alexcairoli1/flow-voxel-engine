# Phase 0: tech spike

Goal: prove the renderer and a simple flow simulation fit the frame budget before building the rest.

## Deliverables

- [x] Repository, CMake and vcpkg setup, a window with a frame timer
- [ ] Vulkan device, swapchain and a clear-screen pass
- [ ] Tracy CPU and GPU zones around every pass
- [ ] Generate one 128 m cave on the GPU (3D noise), stored as 8x8x8 voxel bricks
- [ ] Brick ray marching (DDA) with occupancy mips for empty-space skipping
- [ ] Lava as emissive voxels, the only light source
- [ ] Water-only cellular simulation at a fixed 30 Hz tick, sleeping bricks skipped
- [ ] Fly camera

## Gate

128 m cave at 120 fps (8.3 ms), 1440p, RTX 3070-class GPU, with water flowing.

## Frame budget (guess, to be measured)

| Work | Budget |
| --- | --- |
| Ray-marched geometry | 2.5 ms |
| Lighting, volumetrics, denoise | 3.0 ms |
| Flow simulation (async compute) | 1.5 ms |
| Edits, uploads, streaming | 0.5 ms |
| Post and UI | 0.8 ms |

## Questions this phase answers

- Voxel size: 5, 10 or 20 cm?
- Does ray marching hold 120 fps, or is greedy meshing needed for distant terrain?
- What does the water simulation cost per active brick?

## Results

_Fill in measured frame times here when the gate is tested._
