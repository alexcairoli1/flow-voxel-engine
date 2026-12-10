# Large world: streaming, kept changes, save and load

The plan's Phase 1 voxel core. The world goes on in every direction (x and z; height stays 64 m); the GPU holds a window of it, 128 x 64 x 128 m by default (`--extent-m`, `--height-m`), that follows the camera.

## How it works

**Ring window.** The volumes (materials, liquids, occupancy, light, gas, activity flags) are rings: window cell `p` is stored at `(p + ring) mod size`. When the camera drifts more than one chunk (32 voxels, 6.4 m) from the middle, the window moves one chunk that way: the ring offset changes and only the 6.4 m slab coming into view is written. Nothing is copied. Shaders keep working in window coordinates and go through `pV / pL / pB / pC` (shaders/common.glsl) for every load and store; the light and gas samplers repeat across the seam. Looks (colours, erosion, water and gas noise) use world positions, so ground looks the same however the window lands on it.

**New ground over several frames.** The slab that comes in is first filled with plain rock (cheap, safe for the flows), then generated a box at a time: one column of chunks (10 chunks, 6.4 x 64 x 6.4 m) every frame, the move frame included, and two or three a frame only while more than a slab is waiting (flying fast). `cave_gen.comp` is a function of the world position only, so ground generated twice is the same. It works in 4 x 32 x 4 voxel blocks: the cave levels and hall footprints (2D noise per column and storey) are worked out once per column in shared memory, and whether each voxel is open once for the block plus one voxel above and below, so the floor and ceiling tests that every rock voxel makes read it back instead of evaluating the whole cave function again (formations and gour lips fall back to it where they reach outside the block). Light is propagated around new boxes for 96 steps, four a frame; the boxes of one slab share one growing light job instead of one each. Readback memory is host-cached, and packed chunks are copied out in bulk before compressing (byte reads from uncached mapped memory stalled the CPU for hundreds of ms on the 3070).

**Kept changes.** A chunk is marked changed (`dirty`, one flag per chunk) when the liquid sim moves anything in it or an edit (pickaxe, drill, charge, gas blast) changes it. When the window moves, the chunks leaving it that are marked are packed by `chunk_io.comp` into a host-visible buffer, run-length coded on the CPU and kept, keyed by world chunk. When the window comes back over a kept chunk, it is generated and then overwritten with what was kept, so holes, basalt, pools and lava stay where they were. Gas and light are not kept (they rebuild).

**Save and load.** F5 saves to `world.fvesave` (`--save-file`), F9 loads it: every kept chunk plus the changed chunks still in the window, the window position and the player's camera. `--load PATH` starts from a save; headless `--save PATH` saves at the end. A save only loads with the same voxel size and window size.

The game passes world positions to the engine (camera, edits, charges, sound); the engine turns them into window positions.

## Measuring (the Phase 1 gate: walk 1 km, no frame over 10 ms)

```
fve --headless --width 2560 --height 1440 --camera 64,28,58,90,-5 --frames 3030 \
    --waypoint 30:64,28,58 --waypoint 3030:1064,28,58
```

walks 1 km east at 10 m/s (frames are 1/30 s). Every 30 frames it prints where it is, how often the window moved and how many chunks are kept; at the end:

- `Slowest frame on the GPU` with the number of frames over 10 ms, the slowest window move (moving plus generating, the `stream` time) and the average of the frames that moved the window;
- `Slowest frame end to end`, CPU included (headless waits for every frame, so this is pessimistic).

The window overlay (F1) shows the position, window moves with their GPU time, and the kept chunks.

## Cloud results (llvmpipe, correctness only)

- 150 m out and back (45 window moves): a 2 m hole dug at the start is still there on return, and after saving and loading; a run without the dig shows flat floor in the same place.
- About 2 KB kept per metre walked (mostly water that moved near inlet shafts and lava pools that settled).
- No validation errors with moves, packing, unpacking, save and load.
