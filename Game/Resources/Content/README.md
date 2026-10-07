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

## A model

A model is not a block: it goes anywhere (not on the grid of blocks), at any angle and size, and is drawn with a real material: metal that
mirrors the sky, rough wood, a glow. Put a **.glb** (or a .gltf with its pictures beside it) in `models/`. That is all: it is in the Build menu
under "Models" the next time the game starts, and `models/crate.glb`, `copper_pipe.glb` and `lamp.glb` are there to look at
(`Tools/make_sample_models.py` writes them).

* **Making one.** Any tool that exports glTF: in Blender, *File > Export > glTF 2.0*, format *glTF Binary (.glb)*. Blender's own axes are the
  game's: Z up, a unit is a block (a meter), the model's front looks toward -Y. Its origin (0, 0, 0) is the point that stands on the ground, so
  put the bottom of the model there. Move the scale and the rotation in before exporting (*Apply > All Transforms*).
* **What is read:** triangles with normals and one set of texture coordinates; the metallic-roughness material with its base color, metallic-roughness,
  normal, occlusion and emissive pictures (PNG or JPEG), `KHR_materials_emissive_strength`, double sided materials, and alpha MASK and BLEND (both
  as a cut-out). **Not read, and ignored:** animations, skins (a rigged model stands still, in its rest pose), cameras, lights, vertex colors, texture
  transforms. A file that needs Draco, meshopt or KTX2 is refused, with the reason printed as `Content: ...`.
* **`models.ini`** is optional. A section named like a file (`[crate]`) can say `name = Wooden crate` (what the menu calls it), `scale = 2` (how much
  bigger than the file it is made) and `placeable = false` (not in the menu, but a saved world can still have it).
* **In the game:** choose it in the Build menu, point at a surface, and a right click puts it where you point (the Position slider rounds that to a
  fraction of a block, or leaves it free); `,` and `.` turn it by 15 degrees (shift: a quarter turn), the Size slider scales it; a left click on a
  placed model takes it away. A saved world holds the models by their file's name (not their order), so adding files never changes a world.

The materials are lit like the world: the sun with the shadows of the terrain and the clouds (and the model's own shadow falls on the ground),
the sky and the haze. A model has at most as many materials as its file does, and all the models together can have 512 (`ModelRenderer::MAX_PARTS`).

## Not here yet

Machines (a model that does something), animations, and models that stand on a grid with ports.
