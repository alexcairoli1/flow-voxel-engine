# Sonar map

A rotatable 3D map of the caves, built only from what your sonar pulses have found. Press **Q** to send a pulse, **N** to open the map.

## Using it

- **Q** sends a pulse as before (the cyan shell and thermal view in the world). As the shell sweeps out to its range (40 m, `--sonar-range-m`) it maps everything it passes, **through rock**, like ground-penetrating radar: caves behind walls, lava lakes below, shafts above.
- **N** opens and closes the map. The mouse turns it around you, the wheel zooms, **[** and **]** move the cut height (everything higher than that above you is left out, so you can look down into the caves; default 6 m). You stop moving while it is open; the world carries on.
- The map stays as you walk away and come back, and it is saved with the world (F5 / F9).

## Look

The map is drawn from an orbit camera, see-through: every cave wall the ray passes adds a little, front to back, so near walls sit over the caves behind them. Walls take the thermal palette by heat (purple cold rock, red to orange near lava and warm magma veins) with cyan cell edges; water is deep blue; lava surfaces and lava falls are white-hot. You are the pulsing cyan dot with a line down to show your height.

## How it works

- `sonar_scan.comp`: while a pulse grows, each frame classifies the light cells (4^3 voxels, 80 cm) between last frame's radius and this frame's: open, solid, cave wall (rock and space), water, lava surface; plus heat from the lava light volume. One byte per cell in the map image (binding 25), on the same ring as the light grid, so it moves with the window for free.
- Chunks with map data are flagged (`DIRTY_MAP`); when they leave the window `chunk_io.comp` packs their 512 map bytes alongside (or without) the terrain, the CPU keeps them run-length coded, and they are put back when the window returns. Saves are version 2 (version 1 saves still load, without a map).
- `map_view.comp` replaces the march while the map is open: a DDA through the map, compositing wall cells, up to 640 cells per ray.

Headless: `--ping F` sends a pulse at frame F, `--map yaw,pitch,distance,cut` draws the map (degrees, metres) instead of the view.
