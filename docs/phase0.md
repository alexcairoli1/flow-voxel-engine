# Phase 0: tech spike

Goal: prove the renderer and a simple flow simulation fit the frame budget before building the rest.

## Deliverables

- [x] Repository, CMake and vcpkg setup
- [x] Vulkan 1.3 device, swapchain, uncapped present mode for measuring
- [x] Tracy CPU zones (when built with vcpkg); GPU timestamps per pass in the title bar
- [x] Generate a cave on the GPU (3D simplex noise): chambers, worm tunnels, a spawn chamber, lava pools, lava veins, water springs
- [x] Occupancy for skipping: one flag per 8x8x8 brick and per 32x32x32 coarse cell
- [x] Hierarchical ray marching (skip empty coarse cells and bricks, voxel DDA inside occupied bricks)
- [x] Lava as the only light, spread by a light-propagation volume at 1/4 resolution; player head lamp
- [x] Water: cellular simulation at a fixed 30 Hz tick, only in active bricks (indirect dispatch); boils away on lava
- [x] Fly camera
- [ ] Measure on the target GPU and fill in Results below
- [ ] Decide the voxel size (5, 10 or 20 cm)

## Gate

128 m cave at 120 fps (8.3 ms), 1440p, RTX 3070-class GPU, with water flowing.

## How to measure

Build in Release (see the README), then run from the build folder:

```powershell
.\fve.exe                                     # 256 x 128 x 256 m at 20 cm, 1600x900 window (F11 fullscreen)
.\fve.exe --extent-m 128                      # the original 128 m world
.\fve.exe --render-scale 0.5                  # half-resolution rendering, upscaled
.\fve.exe --headless --frames 300             # offscreen benchmark, prints average pass times
```

The stats panel in the top-left (F1 toggles it; the title bar shows the same) has fps, frame time (average and worst in the last half second), GPU time for the
simulation, light and ray-march passes, and how many water bricks are active. Fly to a few places
(a big chamber, near a waterfall, over a lava pool) and note the numbers.

Controls: WASD move, mouse look, Space and C up and down, Shift fast, L head lamp, Q sonar, M micro-voxels,
G gas fog, Tab release the mouse, F1 stats, F11 fullscreen, Esc quit. Tools (see [digging.md](digging.md)): 1 pickaxe,
2 drill, 3 charges, left mouse use, right mouse or X detonate.

Since the flows work (see [flows.md](flows.md)) the stats show liquid (water and lava) and gas
time per tick separately, and `water_sim.comp`/`water_list.comp` are now `liquid_sim.comp`/`liquid_list.comp`.

## Frame budget (guess, to be measured)

| Work | Budget |
| --- | --- |
| Ray-marched geometry | 2.5 ms |
| Lighting, volumetrics, denoise | 3.0 ms |
| Flow simulation (async compute) | 1.5 ms |
| Edits, uploads, streaming | 0.5 ms |
| Post and UI | 0.8 ms |

## How it works

All voxel data lives in dense 3D images on the GPU for this spike. At 20 cm and 256 x 128 x 256 m
that is 1280 x 640 x 1280 voxels: material (1 byte), water A and B (1 byte each), about 3.2 GB in total. Sparse bricks,
needed for 10 cm voxels at full size, come in Phase 1.

| Pass | Shader | Runs |
| --- | --- | --- |
| Cave generation | `cave_gen.comp` | once |
| Brick and coarse occupancy | `occupancy_brick.comp`, `occupancy_coarse.comp` | once (and after edits, later) |
| Light sources | `light_init.comp` | once |
| Water active list | `water_list.comp` | each 30 Hz tick |
| Water flow (fall, then spread) | `water_sim.comp` | each tick, 2 passes, indirect |
| Light propagation | `light_propagate.comp` | 8 iterations per frame until settled (768 steps after a change), then off |
| Ray march and shade (water streaks and ripples) | `march.comp` | per frame |
| Stats text | `overlay.comp` | per frame, when shown |

Water moves as flows between pairs of cells computed from the previous state, so each pass is
conservative and needs no atomics. A brick sleeps when it did not move water last tick and no
moving neighbour can pass water across their shared face, so still pools and dry air beside a
waterfall cost nothing.

Two rules keep the water cost bounded however long the world runs. Springs pause while more
bricks are awake than `--spring-budget` (default 24000; 12000 since the flows, see flows.md), so flowing water settles, bricks sleep and
the springs resume. A thin film that no neighbour can spread into dries out by one unit a tick, so it
stops holding its brick awake. Light only depends on lava, which is static, so propagation stops
once it has converged; `Engine::invalidateLight()` restarts it after terrain edits.

## Known limits (accepted for the spike)

- One queue: simulation and rendering do not overlap yet (async compute is planned).
- Two frames in flight share one queue; the stats overlay text buffer is written while a frame may still read it (harmless, at worst one frame of mixed text).
- Water crossing into a sleeping brick in the same tick that a neighbour wakes can lose a little water.
- No temporal denoise or upscaler yet; `--render-scale` uses a plain bilinear blit.

## Results

First headless run, 2026-12-09: `fve.exe --headless --frames 300` (one 30 Hz water tick every frame, from the spawn chamber).

| GPU | Voxel size | Extent | Resolution | Sim ms | Light ms | March ms | GPU total ms |
| --- | --- | --- | --- | --- | --- | --- | --- |
| RTX 3070 Laptop | 20 cm | 128 m | 2560x1440 | 4.94 avg (2.2 to 7.0) | 1.41 | 0.98 | 7.33 |
| RTX 3070 Laptop, after water changes (7dee4ba) | 20 cm | 128 m | 2560x1440 | 0.88 avg (0.48 to 1.20) | 1.36 | 0.92 | 3.17 |

After the water changes, active bricks at frame 300 fell from 69,648 to 23,564 and the cost per
1,000 active bricks halved (0.10 to 0.05 ms). Every pass is now inside its budget on the GPU. Still
to check: frame times in a live window while flying around, and water cost over a longer run.

- Rendering is well inside budget: light plus ray march is about 2.4 ms at 1440p.
- Water is over its 1.5 ms budget and still rising at frame 300: active bricks grew from 23k to 70k,
  roughly 0.1 ms per 1,000 active bricks. Flowing water from the springs keeps whole rivers awake.
- In a live window at 120 fps the tick runs on every 4th frame, so the average cost is lower but the
  tick frame spikes. Next: cut the active set (settle rule, spread ticks across frames) before the gate.

Water changes after that run (measured on the software driver at 64 m, 300 frames; same picture):

| Change | Active bricks at frame 300 | Sim time (software) |
| --- | --- | --- |
| First version | 8,276 | 98 ms |
| Thin water (under 12/255) stops spreading; springs capped at 48 per tick | 6,441 | 53 ms |
| Brick plus border loaded into shared memory once | 6,441 | 54 ms (gain expected on a real GPU only) |
| Neighbours wake only if water can cross the shared face | 2,680 | 28 ms |

### Optimisation round (4261756), RTX 3070 Laptop, clean GPU

Light stops once settled, springs pause above 24000 awake bricks, two frames in flight.
Headless runs one water tick every frame; windowed runs ticks at 30 Hz.

| World | Mode | Water ms/tick | Light ms | March ms | GPU total ms | FPS (worst frame) |
| --- | --- | --- | --- | --- | --- | --- |
| 256 m (default) | headless 1440p, settled | 1.68 | 0.01 | 1.59 | 3.28 | |
| 128 m (gate) | headless 1440p, settled | 0.75 | 0.00 | 1.50 | 2.25 | |
| 256 m, budget 48000 | headless 1440p, settled | 2.89 | 0.01 | 1.84 | 4.73 | |
| 256 m (default) | windowed 2560x1440 | ~1.6 | 0.00 | ~1.5 | | 470-566 (worst 4.79 ms) |
| 128 m (gate) | windowed 2560x1440 | ~1.2 | 0.00 | ~0.3 | | 1885-2016 (worst 3.16 ms) |

Before this round (2f3021f, 256 m): about 69 fps windowed, worst frame 37 ms, light 5-6 ms, water
3.3 ms and rising with 194k awake bricks. **Gate passed:** the 128 m world runs far above 120 fps at
1440p with water flowing.
