# Sound: flows you can hear, reverb that fits the cave

The plan asks for dynamic sound with reverb for each space. Everything here is
synthesised from what the simulation is doing; there are no sample files and no audio
middleware, only SDL3's audio output. The game builds and runs exactly as before; with no
audio device it stays silent.

## What you hear

| Sound | From | What it is |
| --- | --- | --- |
| Water flowing | water cells moving sideways | small bubbles chirping upward over a soft band of noise |
| Waterfall | water cells falling | broadband rush that surges slowly |
| Lava | lava cells moving, pouring or crusting | deep rumble, slow viscous blorps, the crackle of cooling crust |
| Boiling | water boiling to steam on lava | sputtering sizzle with little pops |
| Gas vents | toxic and explosive vents emitting | a steady hiss |
| Burning gas | explosive gas burning | turbulent roar with a fast flutter and crackle |
| Drill | holding the drill | motor that spins up and down; grinding while it bites rock |
| Pickaxe | each swing that hits | metallic tink, then crumbling rock |
| Charges | placing, the detonator, lit fuses | thunk and click; two beeps; a fast beep while the fuse burns |
| Charge blast | each charge that goes off | crack, a falling boom, a long rumble, debris trickling down |
| Gas blast | burning gas blowing out rock | a dull whump |
| Drips | the ceiling above you | a drop now and then, about every 1.6 s |
| The rock settling | a wall somewhere near | a low groan every 20 s or so |
| The cave | always | a quiet low drone that swells slowly |
| Sonar (Q) | the pulse | a ping into the reverb |

Every positioned sound is louder the closer it is, placed left or right, darker when it is
behind you, delayed by its distance (sound travels 343 m/s, so a blast 30 m away arrives
0.09 s after the flash), and muffled and quieter when rock lies between it and you. Sound
round a corner still reaches the reverb, so a hidden waterfall is heard as a wash from the
chamber rather than not at all.

A charge going off within 12 m with nothing in between makes your ears ring: everything
is muffled and ducked for a few seconds under a high whine.

## The reverb follows the space

Every frame, 128 rays go out from the listener in all directions (up to 60 m) and report
how far the nearest surface is and what it is (rock, basalt, water, lava). From those:

- **Decay time**: the volume and surface of the space seen from the listener give its mean
  free path; the surfaces' absorption (water reflects most, lava least, rays that find
  nothing count as sound escaping into more cave) gives the decay time
  (Sabine, about 0.3 s in a tight tunnel up to 4 s in a big chamber).
- **Early reflections**: the nearest walls on your left and your right become the first
  echoes, at their real delay, on that side.
- **Tone**: bigger spaces get a darker tail; open spaces get less of it.

Moving from a tunnel into a chamber glides the reverb over about a third of a second.

## How it works

- `shaders/audio.glsl`: the audio grid, one entry per 6.4 m coarse cell (the gas tile grid),
  cleared each flow tick. The liquid and gas passes add, once per workgroup, how much water
  flowed or fell, lava moved, water boiled, vents emitted and gas burned, and where.
- `shaders/audio_probe.comp`: once a frame, one dispatch of about 2,300 threads: the 128
  reverb rays, up to 16 point queries (how much rock lies between the listener and a
  one-shot sound), and the 13 x 13 x 13 cells (83 m) around the listener that made sound
  last tick, each with how much rock is in between. Read back with the frame's other
  readbacks (15 to 27 KB).
- `src/soundscape.*`: turns that into sound parameters: beds per kind of flow (left/right
  gain, muffling, reverb send, density), the room, and one-shots from the tools, blasts,
  lit charges, drips and creaks. Loudness, reach and pacing are in `Soundscape::Tuning`.
- `src/audio.*`: the mixer on SDL's audio thread at 48 kHz: the synthesised beds and
  one-shot voices, a tapped delay line for early reflections, an 8-line feedback delay
  network for the tail, the ear-ringing effect and a soft limiter.

## Testing

- `--audio-wav PATH` (headless) renders the sound of the run (30 frames a second) into a
  .wav and prints the room and the loudest beds at the end.
- `--snap-every N` saves every Nth frame, to make videos with the sound
  (`ffmpeg -framerate 30 -i shot_f%d.ppm -i sound.wav ...`).
- `--mute` starts silent; F2 toggles the sound in the window.

## Known limits

- Sources are grouped per 6.4 m cell (at most 512 around the listener), so two streams in one
  cell sound as one, from between them.
- Occlusion counts the rock on the straight line only; there is no path finding round
  corners (the reverb send stands in for it).
- Stereo only (no HRTF); headphones give the best sense of direction.
- Footsteps and the player's own body make no sound yet (the camera flies).

## Results (RTX 3070 Laptop, 2560x1440 headless, 6bfeafc, no snapshots)

Flow tick = liquid + gas, now including the sound counting; ms.

| Run | Liquid | Gas | Light | March | GPU total (settled) | Slowest tick |
| --- | --- | --- | --- | --- | --- | --- |
| 128 m gate, sound off | 0.89 | 0.17 | 0.39 | 2.63 | 4.08 | 2.11 |
| 128 m gate, sound rendered | 0.88 | 0.16 | 0.39 | 2.54 | 3.96 | 1.99 |
| 128 x 64 m, ceiling blast, sound | 0.77 | 0.13 | 0.30 | 1.99 | 3.19 | 1.05 |
| 256 m, sound | 1.23 | 0.09 | 0.33 | 2.14 | 3.80 | 2.68 |

**Gate kept:** 1.04 ms per tick at 128 m with sound (1.06 without); the probe and the
counting cost nothing measurable. The windowed game opens the audio device and runs.
All three worlds' starting views are big chambers, so their decay time sits at the 4 s cap.
