# Miner and drill vehicle

You start on foot. The free-fly camera of the earlier builds is still there
(F), and a tracked drill vehicle waits a few metres ahead.

## Controls

| Mode | Keys |
| --- | --- |
| On foot | WASD walk, Shift sprint, Space jump (swim up in water), C dive, mouse look, 1-4 tools (4 places a blue light beacon), LMB use, RMB/X detonate |
| Any (not driving) | F fly/walk, E get in when within ~4.5 m, V call the vehicle to the open floor ahead |
| Driving | W/S throttle, A/D steer, mouse X looks around the vehicle, mouse Y aims the drill (-34 to +26 degrees), LMB drill, E get out |

Tools are put away while driving. Loading a save (F9) puts you back on foot
and calls the vehicle again.

## How it works

- **Collision data.** `shaders/nearby.comp` copies a 48 x 40 x 48 voxel box
  (9.6 x 8 x 9.6 m) around the player, or the vehicle, into a host-visible
  buffer every frame (binding 26): material in bits 0-3, bit 4 some water,
  bit 5 deep water. `Engine::nearby()` returns the last copy (one or two frames
  old). Outside the box, and before the first copy arrives, reads as rock;
  physics holds still until the first copy.
- **Bodies** (`src/physics.*`). An axis-aligned box swept one axis at a time
  (y, then x, then z) in sub-steps of at most 0.4 voxel, so nothing tunnels
  through a voxel. Air and lava are not solid; everything else is. A sideways
  hit climbs ledges up to `stepUp` if the body was on the ground or in water.
  A body that finds itself in rock (spawned there, or rock appeared) is lifted
  out by up to 20 voxels.
- **Miner**: 0.6 m wide, 1.8 m tall, eyes at 1.65 m. Walk 4.2 m/s, sprint
  7.5, swim 2.6, jump 6.2 m/s against gravity 20 m/s². In water deeper than
  40% of the body it is buoyant: sinks slowly, Space swims up, C dives. Lava
  slows to 40% (no damage yet).
- **Eye height on foot**: the camera follows the feet through a critically
  damped spring (`Avatar::placeCamera`, smoothing time 0.12 s, never more
  than 0.45 m behind), so climbing or dropping a 20 cm step glides instead of
  snapping up or down a whole voxel in one frame.
- **Vehicle**: collision box 1.5 m square, 1.6 m tall, steps of 0.65 m.
  5 m/s top speed, 1.4 m/s while drilling, 2 m/s in reverse, steers at
  1.1 rad/s. Blocked by rock, the tracks slip and the speed drops.
- **Drill**: while LMB is held, a bore edit (`EDIT_BORE`) 30 times a second,
  1.75 m ahead of the vehicle and 1.2 m up, along the drill's aim, radius 1.5 m
  with 35% of the voxels taken each bite. The bites overlap, so the tunnel
  comes out round, about 3 m across, with its floor a little below the tracks
  (the vehicle neither climbs nor sinks driving straight). Rock and basalt go;
  magma becomes lava, so a vein the drill opens pours into the tunnel. Sources
  (vents, inlets, seeps) stay.
- **Camera** while driving: 5.5 m behind and slightly above, pulled in where
  rock is in the way, low enough to stay under a drilled tunnel's roof.
- **Drawing** (`march.comp`, `applyVehicle`): the vehicle is boxes (tracks,
  hull, cab) and a fluted cone for the drill head, ray-traced in the march
  after charges; headlamps light the cave. The pose sits in the edits buffer
  (`vehiclePose`, `vehicleInfo`).
- **Sound**: the vehicle's drill uses the drill tool's sound, at the bite.

## Headless tests

- `--walk` / `--drive` start on foot or in the vehicle at the camera.
- `--input F:N:a,b,c,d` holds an input for N frames from frame F. Walking:
  forward, strafe, jump, unused. Driving: throttle, steer, drill (1 = on),
  drill aim rate in degrees per second.
- Every 30 frames the run prints the body's position and whether it is on the
  ground, in water and drilling.

Example: `fve --headless --drive --frames 400 --input 10:390:1,0,1,0`
drives forward from the default start, boring about 13 m of tunnel and
breaching a magma vein near 69,26,72 m.
