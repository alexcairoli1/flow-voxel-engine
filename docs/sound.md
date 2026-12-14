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

Every positioned sound is louder the closer it is, panned to where it is (stereo, or 5.1
when the sound device has six channels: see below), delayed by its distance (sound travels
343 m/s, so a blast 30 m away arrives 0.09 s after the flash), and muffled by what lies
between it and you. What muffles follows the mass law: each voxel on the straight line
counts by its density (rock 1, basalt 1.15, moss 0.8, water by how full the cell is,
vines and fungi almost nothing), and the more mass, the quieter and the lower the cutoff
(it falls as 1 / mass, so the highs go first).

### Round corners

A sound behind rock is also heard the way round through the air: from where that way
reaches you (a tunnel mouth, a gap in the wall), later by its extra length, quieter and
duller for each corner it turns (one corner keeps 80% and highs to about 8 kHz; each more
keeps 60% of that and 45% of the highs). A blast round a bend in a tunnel now comes from
down the tunnel, not through the wall. Both ways are mixed by their energy, so a thin wall
still lets some through.

### 5.1 surround

With `--speakers auto` (the default) the game asks the sound device how many channels it
runs. Six or more: it mixes 5.1 (front left and right at 30 degrees, centre, surrounds at
110 degrees, and the LFE channel from everything below 90 Hz: blasts, lava, the drone).
Sounds pan between the two speakers either side of them; close sounds and sounds right
above or below spread over all of them. On Windows the device runs 5.1 when Sound settings
> the speakers > Configure is set to 5.1 Surround. `--speakers stereo` or `--speakers 5.1`
forces one. Sounds in your head or hands (drill, detonator, sonar) sit on the centre and
front pair. Stereo works as before (left/right, darker behind you).

A charge going off within 12 m with nothing in between makes your ears ring: everything
is muffled and ducked for a few seconds under a high whine.

## The reverb follows the space

Every frame, 128 rays go out from the listener in all directions (up to 60 m a leg) and
bounce off up to four surfaces each, losing a share of their energy to each by its
material (rough rock keeps 85%, basalt 90%, water 97%, lava 75%, moss 55%; a ray that finds
nothing within 60 m, or leaves the loaded window, goes off into more cave). Rough surfaces
scatter most of it, water and smooth basalt mirror more. From that:

- **Decay time**: how the rays' energy dies away with the distance travelled (after the
  fourth surface each ray goes on losing its average share per average leg), plus air
  absorption; the slope between -5 and -25 dB gives the decay time, 0.25 to 7 s (the
  old formula sat at its 4 s cap in every big chamber).
- **Echoes**: every surface a ray reached that you can see from where you stand sends an
  echo, after the path there and straight back, from its direction; the 12 strongest are
  the early reflections, each panned to its own direction.
- **Late tail**: comes more from the directions the returning energy came from (a chamber
  opening to your left fills the left speakers more).
- **Tone**: bigger spaces get a darker tail, open spaces less of it, mossy ones darker.

Moving from a tunnel into a chamber glides the reverb over about a third of a second.

## How it works

- `shaders/audio.glsl`: the audio grid, one entry per 6.4 m coarse cell (the gas tile grid),
  cleared each flow tick. The liquid and gas passes add, once per workgroup, how much water
  flowed or fell, lava moved, water boiled, vents emitted and gas burned, and where.
- `shaders/audio_probe.comp`, once a frame:
  - the sound field (two runs over 80 x 80 x 80 light cells, 64 m, round the listener):
    each open cell (30% air or more, so rock with a few holes stays shut)
    takes its lowest neighbour plus one, so it holds how far sound travels through the air
    to the listener; it follows you and any tunnel you dig or blast, 1.6 m a frame;
  - the 128 reverb rays and their bounces, and which bounces you can see;
  - the 13 x 13 x 13 cells (83 m) around the listener that made sound last tick, with the
    mass on the straight line, and up to 16 point queries for one-shots;
  - for each of those behind rock, a walk downhill on the field from the sound to you:
    the way's length, its corners (where it swings round more than 60 degrees) and the
    direction it reaches you from.
  Read back with the frame's other readbacks (about 43 KB).
- `src/soundscape.*`: turns that into sound parameters: beds per kind of flow (gain per
  speaker, muffling, reverb send, density), the room (decay, echoes, late tail direction),
  and one-shots from the tools, blasts,
  lit charges, drips and creaks. Loudness, reach and pacing are in `Soundscape::Tuning`.
- `src/audio.*`: the mixer on SDL's audio thread at 48 kHz, stereo or 5.1: the synthesised
  beds and one-shot voices, a tapped delay line for the 12 early reflections, an 8-line
  feedback delay network for the tail (decorrelated per speaker: even/odd lines in stereo,
  Hadamard rows in 5.1), the LFE low-pass, the ear-ringing effect and a soft limiter.

## Testing

- `--audio-wav PATH` (headless) renders the sound of the run (30 frames a second) into a
  .wav and prints the room and the loudest beds at the end.
- `--snap-every N` saves every Nth frame, to make videos with the sound
  (`ffmpeg -framerate 30 -i shot_f%d.ppm -i sound.wav ...`).
- `--mute` starts silent; F2 toggles the sound in the window.
- `--speakers auto|stereo|5.1`; headless runs are stereo unless `--speakers 5.1`, which writes
  a 6-channel .wav (FL FR FC LFE SL SR). The headless summary prints the room, the echoes,
  where the tail comes from, each bed's gain per speaker, how many sounding cells lie behind
  rock and have a way round, and the probe's GPU time.

## Known limits

- Sources are grouped per 6.4 m cell (at most 512 around the listener), so two streams in one
  cell sound as one, from between them.
- Ways round corners are found on 80 cm cells, a 64 m cube round you: a crack narrower
  than about a third of a cell does not count as open, and sounds beyond the cube use the
  field as it was when they were inside it.
- No height speakers and no HRTF: in stereo, front and back differ only by tone.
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

### Bouncing reverb, mass law, round corners, 5.1 (2026-12-13)

Measured in the cloud on llvmpipe (a CPU Vulkan driver, about 70 times slower than the
3070 on these passes: its light pass takes 26.6 ms where the 3070 takes 0.39 ms), 64 m
world, default view. The probe now has its own timestamp ("Sound probe" in the headless
summary; it used to sit inside "light").

| Run (llvmpipe) | Probe average | Probe worst | Estimate on the 3070 |
| --- | --- | --- | --- |
| Rays and bounces only (no field) | 0.59 ms | 0.88 ms | under 0.01 ms |
| Everything (field 2 runs, paths) | 4.64 ms | 6.74 ms | about 0.07 ms |

Default view, stereo: decay 2.68 s (was 4.00 s, the cap), mean free path 8.8 m (was 25 m,
the cap); 101 of 104 sounding cells lie behind rock and 100 of them have a way round
(2.9 corners on average), so lava in the walls round the chamber is now heard from the
openings: the mix is about 3.5 dB louder than before (rms 0.028, peak 0.10). 5.1 writes the
same scene with about the same total power over the five speakers.

Dug test tunnels (headless `--dig`, a blast in the cave, the listener at the far end):
one bend: the blast arrives from down the tunnel, 13.9 m, one corner, cutoff 5.9 kHz,
0.041 s late, on the surround speakers when the tunnel is behind you; two bends: 20.9 m,
two corners, cutoff 2.5 kHz.
