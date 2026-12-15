# A living cave: grazers, the stalker and the scraper

Beacon light grows moss ([plants.md](plants.md)). Now the moss feeds
something, and that something is food too.

![Grazers on beacon moss](images/ecology/grazers.jpg)

## What happens

- **Grazers** are pale, eyeless crawlers about half a metre long, with faint
  glowing specks on their shells from the moss they eat. Once a patch of
  floor moss has lived for a while (20 s), they come out of the dark next to
  it, where you are not looking, and the more moss there is, the more come
  (one for every 30 floor moss voxels near you, at most 12). They walk to the
  moss, put their heads down and bite it back to bare rock, a voxel at a
  time. A well-fed grazer (9 bites) has young while the moss can feed them.
  When they find no moss for 40 s they drift off into the dark and are gone.
- They are skittish: they scatter from you when you come within 2 m (4 m
  with the lamp on them), from the pickaxe and drill close by, and from
  blasts far off, then wander back to the moss they were eating.
- **The stalker** comes once a herd has gathered: three or more grazers
  about for a minute. First you hear it, a train of sharp clicks from beyond
  the farthest grazer, from wherever you are not looking. Then it is there:
  a lean, pale thing a metre high at the shoulder on long thin limbs, with a
  long eyeless head and two small pits that catch the light. It runs a grazer
  down, kills it with a crunch and a squeal, and feeds for a few seconds
  while the rest scatter (some freeze flat instead).
![The stalker feeding in beacon light](images/ecology/stalker-feeding.jpg)

- Then it hunts **you**. It keeps out of the lamp: it creeps closer while
  you look away, clicking now and then so you can tell where it is, and when
  the lamp's beam finds it, it freezes for half a second and bolts back into
  the dark. Three times caught and it gives up. If it reaches you unseen, it
  strikes: a shriek, the lamp dies for a moment and you are thrown back. Then
  it is gone, and no other comes for a few minutes.
![Caught in the lamp beam, it bolts back into the dark](images/ecology/stalker-in-the-beam.jpg)

- **Beacons are safe.** It will not come within about 4 m of one, and it
  never strikes within 5 m: it waits at the edge of the light. But the light
  grows moss, the moss brings grazers, and the grazers bring it back.
- Your helmet lamp stutters while it is near (and while it is on its way).
- In the vehicle you are left alone.

## The scraper (tool 6)

A wire brush on a pole: hold the use button on mossy rock to scrub moss
back to bare rock and knock fungi and vines off, in a 45 cm patch about 8
strokes a second, each stroke a little off the last. Nothing else is
touched. Every stroke raises a puff of spores (dust in the air) that drifts
through the lamp beam, and it sounds like bristles dragged over rock.
Moss creeps back in from the edges of a scraped patch (and seeds again) while
the beacon still shines on it, so clear the whole patch, or take the beacon
away, to starve the grazers there and so keep the stalker away; or leave a
patch to lure the herd somewhere else.

![Before and after scraping](images/ecology/scrape.jpg)

## How it works

- **Moss feed** (`shaders/plants.comp`, `reportMoss`): every time the plant
  growth tick looks at a living moss voxel it counts it, and floor moss
  (open air two voxels up) goes into a ring of 256 world positions at the
  start of the nearby buffer (binding 26). `Engine::ecologyFeed()` hands the
  new entries to the CPU each frame (an entry being written by a frame still
  in flight fails its check word and is skipped). Each voxel is looked at
  about once a second, so the samples a 4 m cell got over the last 12 s
  tell how much floor moss it holds.
- **Beacons near the camera**: the list `beacon_list.comp` already makes for
  the traced shadows is copied to the readback buffer too.
- **Walking anywhere**: the player's collision box is only 9.6 m across, so
  each creature outside it gets its own 6.4 x 4.8 x 6.4 m box of voxels read
  back every frame (`Engine::setCreatureBoxes`, at most 16, `nearby.comp`
  run once per box). They walk with the same `moveBody` as the player and
  steer round walls, drops, lava and deep water by testing a few headings
  ahead.
- **Eating**: a grazer's bite and the scraper are a new edit, `EDIT_SCRUB`
  (`edit.comp`): moss becomes rock, fungi and vines become air, nothing
  else changes.
- **Models**: built in code (`src/ecology.cpp`) with the voxel model system
  ([voxel-models.md](voxel-models.md)) and its procedural walk; the grazer
  has six legs (the middle pair moves with the back pair), voxels of 5 cm.
  Heads go down to graze and feed; the stalker hunches while it stalks.
- **Sounds** (`src/audio.cpp`, all synthesised): grazer chitter, nibbling,
  scurrying, the stalker's clicks, its shriek, the kill, and the scraper.
  They are heard through rock and round corners like the blasts, so in 5.1
  the clicks come from where it really is.
- Creatures are not saved, and they go when they are 70 m from you.

## Tuning

All in `Ecology::Tuning` (`src/ecology.h`): moss per grazer, how long moss
must live before grazers come, bites to breed, how long a herd must gather
before the stalker comes, its cooldown, how long it stalks, how close to a
beacon is safe.

## Tests

- `--no-ecology` turns it all off; `--eco-speed N` runs the creatures'
  timers N times faster (arrivals, bites, breeding; not walking);
  `--eco-stats` prints the ecology and every creature each second (headless).
- `--grazer F:x,y,z` / `--stalker F:x,y,z` put one at x,y,z metres (feet) at
  frame F; the stalker starts hunting. `--scrape F:x,y,z` scrapes there, and
  `--use F:scraper,N` uses the tool at the crosshair.

Cloud runs (lavapipe, 48 m window, hall beacons from
[traced-shadows.md](traced-shadows.md), `--plant-speed 30`):

```
fve --headless --extent-m 48 --camera 33,29.6,47,300,-25 --frames 400 \
    --beacon 1:34,28.7,46 --beacon 1:40,28.5,44 --beacon 1:36,28.7,40 \
    --plant-speed 30 --eco-speed 10 --eco-stats
```

- Looking away from the beacons: the first grazer came out at frame 240 as
  the moss reached ~85 floor voxels; by frame 390, six grazers, 55 bites,
  3 births.
- A stalker put down 9 m away hunted, caught a grazer in 3 s and fed.
- On foot, no beacons: facing away, it crept from 7.5 m to 2 m in 6 s and
  struck (the player was thrown 1.9 m). Facing it with the lamp on, it froze
  and bolted, came back and was caught again.
