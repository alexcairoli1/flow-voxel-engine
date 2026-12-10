# Real caves → map design notes

50 openly licensed photos and survey maps from Wikimedia Commons, in this folder (`NN_slug.jpg`, 1280 px wide). Author, licence and source page for each one are in `manifest.json`. Licences are CC0, public domain, CC BY or CC BY-SA. If any image ends up in something you ship (a trailer, a loading screen), credit the author and licence from the manifest. CC BY-SA images also require you to share any edits under the same licence.

I read these against how the engine works now (`flow-voxel-engine/shaders/cave_gen.comp`): noise chambers flattened vertically, rare huge caverns, worm tunnels where two noise fields cross zero, surface inlet shafts ending in plunge basins, an aquifer band that seeps, lava pools at the bottom, and gas vents and gas zones. A voxel is 0.2 m and the window is 128 m.

## Images by theme

| # | Theme | Files |
|---|---|---|
| A | Huge chambers | 01 Son Doong, 02 Carlsbad Big Room, 03 Majlis al Jinn floor, 04 Hang Én, 05 a large chamber (Sung Sot) |
| B | Shafts and dolines | 06 Xiaozhai Tiankeng, 07 Son Doong doline (look for the person for scale), 08 Gaping Gill main chamber, 09 shaft in Majska jama |
| C | Lava tubes | 10 Thurston, 11 Raufarhólshellir skylight, 12 Lava River Cave, 13 Surtshellir, 14 Kazumura collapsed floor |
| D | Flooded caves and cenotes | 15 Dos Ojos, 16 Dos Ojos with a diver, 17 Melissani, 18 Dos Ojos Bat Cave (water up to a low ceiling) |
| E | Rivers and waterfalls | 19 Škocjan (spherical panorama), 20 Puerto Princesa river mouth, 21 Smoo Cave waterfall, 22 Marble Arch river passage |
| F | Speleothems | 23 draperies, 24 gour (rimstone) pools, 25 helictites, 26 columns and stalactite forest |
| G | Passage shapes | 27 vadose canyon, 28 keyhole passage, 29 flooded crawl, 30 scallops, 31 breakdown blocks |
| H | Gas and chemistry | 32 Lechuguilla, 33 Sulphur Cave in Banff, 34 Movile Cave diagram (air bells), 35 boxwork |
| I | Ice | 36 Eisriesenwelt entrance, 37 Dobšiná ice stalagmite, 38 Vatnajökull ice cave with stream, 39 glacier melt cave |
| J | Sea caves and basalt | 40 Fingal's Cave, 41 basalt column ends in its roof, 42 sea cave with water-line bands |
| K | Survey maps | 43 Catanamatias plan (with legend), 44 Stephen Bishop's 1842 Mammoth Cave map, 45 Lechuguilla coloured by depth, 46 Mammoth Cave system over the surface map |
| L | Mines and crystals | 47 Blue Hills Mine heave, 48 Naica crystals, 49 Rammelsberg Roeder Gallery, 50 underhand stoping at East Pool Mine |

## What the images say about map design

### 1. Real caves are layered, not isotropic noise (43–46, 14, 28)
Every system map shows the same thing. Passages sit in a few horizontal levels, which are old water tables and bedding planes. Shafts and canyons join the levels. Mammoth (44, 46) is a branching network of mostly level tubes. Lechuguilla (45) is a 3D maze that gets denser in some zones. Kazumura (14) shows a floor that broke through into a tube below.

**In the generator:** keep the noise chambers, but add 3–4 **cave levels** at set heights, each about 1–2 m of jitter thick. Run the worm tunnels mostly along those levels and make them branch like a tree that drains to one side. Join levels with the existing inlet shafts plus some new **pitches** (10–40 m drops). The sonar map then reads like a real survey: tiers you can name ("the upper series") instead of a sponge. It also gives water a reason to go where it goes, because the lowest level is the active stream.

### 2. A passage's cross-section tells you its history (10, 12, 27, 28, 29, 30)
- **Phreatic tube** (round or elliptical, 12, 10): carved underwater. In the generator: a worm tunnel with a circular profile.
- **Vadose canyon** (27): tall and narrow, cut down by a stream. In the generator: a slot below the tunnel along its lowest line, 0.6–1.5 m wide and 2–10 m deep.
- **Keyhole** (28): a tube with a canyon cut into its floor. In the generator: tube plus canyon together.
- **Crawl** (29): 0.4–0.6 m high, which is 2–3 voxels. Tight passages with water in them make good horror beats, and the miner has to swim or dig.
- **Scallops** (30): small dished marks that point downstream. They work as a wall-shading detail and as a hint about which way water went.

The shape is a free signpost. A canyon floor means water will come this way. A round tube means the passage was full of water once.

### 3. Big rooms: flat roofs, boulder floors, small ways in (01–05, 07, 31, 03)
Large chambers have a broad, flat-ish roof that follows the bedding, with a floor of breakdown slabs (31) that slope to the walls. In 03 and 07 the person is a dot. Majlis al Jinn (03) is a huge room that you enter through small holes in the roof, so the first thing you see is a drop into darkness.

**In the generator:** for the rare huge caverns, cut the roof flat on a bedding plane, fill the bottom 10–20% with a rubble heap of 1–4 m slabs, and leave only 1–2 small entrances. This lines up with sound (reverb changes at the threshold), sonar (the first pulse lights up a void) and explosives (breakdown is ceiling that has already fallen, so blasting in a big room should drop more).

### 4. Shafts, dolines and skylights (06–09, 11, 21)
- **Tiankeng or doline** (06, 07): a chamber whose roof fell in, open to the sky, with plants growing at the bottom. If the world has a surface, this is the most dramatic way to get light into a cave and the easiest landmark to read on a map.
- **Shaft with a waterfall into a chamber** (08 Gaping Gill, 21 Smoo): your surface inlets already do this. Let some inlets end in the roof of a big chamber instead of in their own basin, so the water falls through open air and makes spray and noise.
- **Lava-tube skylight** (11): a round hole in the roof with a cone of snow or rubble under it. The same shape works for an inlet in lava areas.

### 5. Water: sumps, air bells, water tables, gours (15–18, 22, 24, 34, 42)
- **Sumps** (16, 18): passages that dip under the water level. With the liquid sim this happens without extra code wherever a tunnel dips below a pool. Leave a few on purpose, where the only way on is to swim or to drain the pool by digging lower.
- **Air bells** (34, Movile Cave): pockets of air trapped under the roof above flooded passage. In Movile that air is low in oxygen and full of H₂S and CO₂. This is your gas sim exactly: a toxic air bell that the player surfaces into.
- **Water table** (15, 17, 20): below a certain height everything is flooded, and cenotes are where the roof broke through to it. One world-wide level (or one per region) below which open space starts full of water would make lower levels flooded, and that is also a gate the player can drain.
- **Gours / rimstone dams** (24): steps of shallow pools held back by rims a few centimetres high. These are 1–2 voxel lips on sloping floors. They hold water in the liquid sim, and blasting one empties the terrace below.
- **Water-line bands** (42): stains at the levels water used to reach. Darkening the walls up to the highest level water reached in a chamber (generated flood level, or tracked) warns the player that the room floods.

### 6. Speleothems as signs of where water and air are (23–26, 37)
Formations grow where water drips and the air is still:
- stalactites, curtains and columns (23, 26) grow under your **aquifer seep** zones. Generating them there means that a forest of stalactites tells the player water is overhead.
- **helictites** (25) grow only in completely still air. Use them as a quiet warning that there is no airflow here and gas collects.
- **columns** (26) work as pillars that block a straight line of sight, which is useful for horror, and they cast strong shadows under lava light.
- At 0.2 m per voxel a stalactite is 1–3 voxels thick, so these are mostly geometry made by voxel rules (drip points on ceilings, tapering downward) and do not need meshes.

### 7. Gas and chemistry zones get their own geology (32–35)
Your gas zones would read better if the rock looked different there:
- **Toxic (sinking) gas zones**: sulfur caves (33 Banff, Villa Luz) have yellow-white crusts, warm pools and soft, crumbly walls. Lechuguilla (32) was carved by sulfuric acid, which leaves spongy, irregular rooms and gypsum. Give toxic zones pale yellow tints, spongier noise and low basins where gas pools. CO₂ caves like Grotta del Cane kill at floor height first, which matches your sinking toxic gas.
- **Explosive (rising) gas zones**: methane comes from coal and shale. Dark, layered, flat-bedded rock with gas collecting under the ceiling, the way it does in mines, matches your ceiling vents.
- **Boxwork** (35): thin blade-like ribs standing out from the walls. It is cheap to make with voxel noise (thin walls at the cells of a Voronoi pattern), it looks distinctive on sonar, and it could mark one zone type.

### 8. Lava, basalt and ice (10–14, 40–41, 36–39)
- **Lava tubes** (10, 12, 14): round, with a smooth floor, **benches** along the walls at old lava levels, and drips on the ceiling. Lava that flows and cools in your sim already makes channels. Generating some old dry tubes in lava regions tells the player where lava used to run and where it might run again.
- **Columnar basalt** (40, 41): hexagonal columns form when lava cools slowly. Your lava cools to basalt, so giving basalt a hex-column pattern (Voronoi in the plane of the cooling surface) would make player-made basalt look like it formed there.
- **Ice caves** (36, 37): these form near entrances that slope down, where cold air sinks and stays. Glacier caves (38, 39) are carved by meltwater streams. A cold zone where water freezes into ice voxels and steam condenses would be the opposite of lava: ice blocks a flow until lava or steam melts it.

### 9. Mines: what player-dug tunnels and old works should look like (47–50, 48)
- **Drifts** (49): arched, about 2 m wide, straight, with rails and lamps. Your drill vehicle's bore could get this profile, and it would contrast with natural passage.
- **Stopes** (47, 50): big irregular hollows where ore was taken out, with pillars left to hold the roof. This is the shape a player leaves after mining out a vein. Old stopes found in the world, with timber props and rubble, give lore and dread (who dug this, and why did they stop).
- **Naica crystals** (48): metre-long gypsum beams in a hot, flooded chamber. That makes a rare reward room: hot, full of water you have to pump or boil off, with crystals that block movement until you mine them.

### 10. The sonar map can borrow survey conventions (43–46)
- **43**: a plan view with a legend (drops, slopes, water, flowstone, "?" for unexplored leads) and a scale bar. The "?" ends are the hook: mark sonar edges that lead on, and the map turns into a list of goals.
- **45**: the whole system coloured by depth. That is close to your thermal and cyan sonar look already, and it suggests colouring the 3D map by height as one display option.
- **44, 46**: a plan over the surface map. If there is a surface, showing inlets and dolines over it ties the two together.

## Changes I'd try first in `cave_gen.comp`, ranked by impact for the work

1. Cave levels at set heights, with worm tunnels mostly kept to them and branching like a drainage tree (section 1).
2. Cross-section profiles on tunnels: tube, canyon, keyhole, crawl (section 2).
3. Big caverns with a flat roof, a breakdown floor and 1–2 small entrances (section 3).
4. A water table, plus gour lips on sloping wet floors (section 5).
5. Speleothems under seeps and helictites in still air, as warning signs (section 6).
6. Colours and textures per gas zone, plus boxwork (section 7).
7. Hex-column basalt where lava cools (section 8).

I haven't changed the engine. These are notes only.
