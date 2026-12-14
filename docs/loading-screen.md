# Loading screen

Before this, the window sat black until the engine had reserved its GPU
memory, compiled every shader, generated the whole window of the world and
started the first frame. Now the window opens straight onto a loading screen:

- **Background:** a looping flyover of the jungle sinkhole, seen from 15 m
  above the jungle floor, turning once around the hole in 30 s (the waterfall
  and the garden show on each turn). The engine rendered it itself
  (`tools/make_loading_video.sh`), so it looks like the game. It is darkened
  towards the bottom and the corners so the text reads.
- **Progress bar** in lava amber, with the percentage at its right end. It
  never goes backwards.
- **What is loading now**, above the bar, and a detail line under it:

  | Step | Headline | Detail | Bar |
  |---|---|---|---|
  | GPU volumes | RESERVING GPU MEMORY | window size and voxel size | 0-4% |
  | Shader compile (on worker threads) | COMPILING SHADERS | N OF 22 GPU PASSES READY | 4-30% |
  | World generation | CARVING THE SINKHOLE / GENERATING THE CAVES / LOADING THE SAVED WORLD | N OF M COLUMNS | 30-86% |
  | Sound device | OPENING SOUND | | 86-88% |
  | Light spreading (game frames run behind the screen) | SETTLING LIGHT | | 88-100% |

- **Title** top left (FLOW VOXEL ENGINE, and THE JUNGLE SINKHOLE or THE CAVES).
- **A tip** at the bottom, a new one every 7 s (steam, sonar, the map,
  beacons, gas, charges, the vehicle, the lamp).
- When the light has settled (or after 6 s at most), READY, a 0.35 s fade to
  black, then the game. "Loaded in N s" is printed to the console.

Escape or closing the window while loading quits. Controls do nothing until
the game shows.

![Carving the sinkhole](images/loading-screen/carving.jpg)

## How it works

- `src/loading_screen.{h,cpp}`: `LoadingScreen` owns a small compute pipeline
  (`shaders/loading.comp`) that draws the video frame, the bar and the text
  (the stats overlay's 5x7 font, now with `' ! ?`) into its own image. It
  needs only the `Gpu`, so it runs before the `Engine` exists.
  `LoadingPresenter` puts that image on the window between loading steps (its
  own command buffer and fence, at most about 60 frames a second).
- `EngineConfig::onLoadProgress` (step, done, total) is called by the engine
  while it starts up and while `generateWorld` runs: after reserving memory,
  every 8 ms while shaders compile, and after each batch of chunk columns.
  `main.cpp` turns the reports into the text and pumps a frame, so the video
  keeps moving. Once the game loop starts, it keeps drawing the loading screen
  instead of the game (same frames in flight) until the light has settled.
- Shaders now compile on up to 8 worker threads at once (they used to compile
  one after another), so a cold start is also shorter.
- The video is MPEG-1 (`assets/loading/sinkhole.mpg`, 960x540, 30 fps, 7.5 MB),
  decoded on the CPU by [pl_mpeg](../third_party/pl_mpeg/README.md), a single
  C header (MIT): no new vcpkg package. One frame is decoded per loading frame
  when due (about 2-3 ms at 960x540), copied to the GPU through a staging
  buffer and sampled with linear filtering, cropped to fill the window. The
  build copies `assets/` next to `fve.exe`; if the file is missing the screen
  shows a dark background with a faint lava glow instead.

## Making the video again

```sh
tools/make_loading_video.sh build/linux-release/fve
```

It runs `fve --headless --world sinkhole --orbit 64,64,38,284,900,200
--snap-every 1 ...` (the new `--orbit x,z,radius,y,period[,start]` circles the
camera around a point, facing it; `--snap-every` now starts at the orbit's
first frame), blends the last 16 frames into the first so the loop has no
seam (`tools/loading_video_loop.py`), and encodes with ffmpeg.

## Testing

- `fve --headless --world sinkhole --loading-shot shots/l.ppm` saves the
  loading screen as the engine starts (when the bar passes 0, 20, 50 and 80%
  and while the light settles), with the real progress reports.
- Cloud (lavapipe, CPU): validation layers clean, headless and in a window
  under Xvfb; loaded in 64 s there (the CPU compiles and generates slowly).

![In a window, settling the light](images/loading-screen/settling-window.jpg)
