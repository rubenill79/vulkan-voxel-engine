# Adding to the game without changing the code

This folder is copied next to the game (to `build/Game/content`) every time it is built, and read when the game starts.

## A block

1. Draw its tile: a **16 x 16 pixel PNG** in `tiles/` (any name; a transparent pixel is see-through, which is what plants and glass want).
2. Add a section for it to `blocks.ini`:

```ini
[copper_block]        # the section's name is only for you (and the error messages)
id = 41               # 41 to 255, different for every block. It is what a saved world holds: never change it afterwards.
name = Copper block   # what the Build menu says
tile = copper_block   # the tile for every face; or  top = ..., side = ..., bottom = ...
```

3. Build and start the game: the block is at the end of the Build menu. Mistakes (a missing tile, a repeated id, a setting that is not
   spelled right) are printed in the console as `Content: ...`, and the rest of the file still loads.

Other settings: `tint = r g b` (numbers from 0 to 1, multiplied with the tile), `translucent`, `fluid`, `reflective`, `glossy`, `plant`,
`placeable` (all `true` or `false`; a block that is not placeable is not in the Build menu), `height = 1..16` (sixteenths of a block: 2 is a
layer of snow), `landTint = none | grass | sand | foliage | water` (take the color of the land).

A tile can also be one of the game's own: `stone`, `dirt`, `grass_top`, `glass`, `log_bark` ... (the names are in `builtInTile()` in
`Game/Src/Blocks.cpp`).

The ids 1 to 40 are the game's own blocks (the world generator uses them), so a content block never changes the terrain by itself.

## Not here yet

Models (glTF) and machines are not read from this folder yet.
