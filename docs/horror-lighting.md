# Horror lighting

The "Lights out" mood from the concept renders: most of a cave is black, the
miner's helmet lamp and the vehicle's headlights are what you see by, lava
lights the rock close to it, and the air is dusty, so beams show and motes
drift through them. Blue beacons work as before.

F3 turns horror lighting on and off (on by default); `--classic` starts with it
off. Off gives the old lighting, but the lamp and headlights keep their
shadows.

## Spot lights with shadows

`shaders/spots.glsl`, `shaders/spot_shadow.comp`, `Avatar::spots` in `src/main.cpp`.

- Up to three spot lights a frame, set by the host (`Engine::setSpots`) into
  the edit buffer (`spotInfo`, `spots`): position, direction, colour, range
  and cone angles.
- **Helmet lamp**: on foot or flying, when the lamp is on (L). It sits 14 cm
  above the eyes and 10 cm to the right, so shadows peek out from behind the
  rock that casts them, and it follows the view with a short lag (time
  constant ~70 ms), so the beam sways as you turn. Range 32 m, cone ~26
  degrees with a brighter core. Off while driving (the miner is in the cab).
- **Headlights**: two on the vehicle's nose whenever the vehicle is out
  (parked or driven), aimed 6 degrees down. Range 45 m, cone ~30 degrees.
- **Shadow maps**: `spot_shadow.comp` traces one ray per texel from each lamp,
  256 x 256 per lamp, skipping empty coarse cells and bricks like the main
  march; each texel keeps the distance to the first rock (water does not
  block). Stacked in one r32f image, binding 27. Surfaces read them with a
  2x2 filter; dust and motes with one tap.
- These replace the old camera-fixed head lamp everywhere it was used: rock,
  water, charges, the vehicle, gas fog.

## Darkness

`caveLight` in `march.comp`. With horror lighting on, light from the light
volume (lava, magma, beacons, fire) is steepened per channel, `L^2 / (L + 1)`:
bright light next to lava hardly changes, faint light far from it drops away
and reddens as it goes. The floor of light nothing reaches, and the distance
haze, are darker. The sonar's thermal view still reads the unsteepened light.

## Dust, beams and motes

- **Dust** (`applyDust`): along each view ray out to 40 m, light scattered
  toward the camera from the spot lights (shadowed, mildly forward
  scattering, so headlights pointed at you glare) and from the lava glow, in
  dust whose density drifts slowly (a few crossed sines). 8 samples, closer
  together near the camera, jittered per pixel and frame. Each 2x2 block of
  pixels shares one ray: each of its four invocations takes two samples, and
  each pixel adds up the quarters in front of its own surface.
- **Motes** (`applyMotes`): a 0.75 m grid out to 5 m; a cell holds a speck
  (70%) that sways and sinks slowly. Specks light up only where a beam or lava
  glow reaches them, at least about a pixel wide, dimmer when smaller. Rays
  with no lamp cone or lava glow 2 to 4 m out skip the grid walk.

## Costs

RTX 3070 at 1440p (PR 16 and its follow-up): the shadowed lamps and the
darkness cost nothing measurable; with dust and motes off the march matches
the old lighting. In the first version motes cost about 1 ms of march in a
hall or driving, dust about 0.6 ms; the follow-up halves the dust samples and
gates and shrinks the mote walk. `--no-dust` and `--no-motes` leave them out
for measuring.
