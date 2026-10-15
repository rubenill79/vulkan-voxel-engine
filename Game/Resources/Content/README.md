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

How the light plays on it: `roughness = 0..1` (0 a mirror, 1 chalk; 0.85 if left out), `metallic = 0..1` (0) and `relief = 0..3` (how much of the tile's picture is
made into bumps that the sun catches: its brighter pixels are higher; 1). They are about the tile, so they hold for every block that uses it (two blocks that say
different things about one tile are a mistake; the second is left as the first made it), and they cannot be set for one of the game's own tiles.

Other settings: `tint = r g b` (numbers from 0 to 1, multiplied with the tile), `translucent`, `fluid`, `reflective`, `glossy`, `plant`,
`sways` (foliage that moves in the wind, like leaves: its corners that are not next to another kind of block are moved by the wind), `placeable` (all `true` or `false`; a block that is not placeable is not in the Build menu), `height = 1..16` (sixteenths of a block: 2 is a
layer of snow), `landTint = none | grass | sand | foliage | water` (take the color of the land).

A tile can also be one of the game's own: `stone`, `dirt`, `grass_top`, `glass`, `log_bark` ... (the names are in `builtInTile()` in
`Game/Src/Blocks.cpp`).

The world's surfaces are lit as materials (`Graphics > PBR materials`): each tile of the content folder gets a normal map made from its own picture (its brighter pixels
are higher, so the pixel art has relief that the sun catches) and the defaults of a rough rock (roughness 0.85, not metal) unless its block says otherwise (`roughness`, `metallic` and `relief`, above); the game's own tiles
have theirs in `Game/Src/Blocks.cpp`.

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
* **A lamp.** `light = 1 0.82 0.55` (the color of the light, three numbers from 0 to 1) makes a model give light to the world and the models round it: `light_intensity = 6` (how
  bright; 5), `light_radius = 14` (how far it reaches, in blocks, as big as the model is made; 12) and `light_offset = 0 0 1.22` (where the light is in the model's own space, Z up:
  the middle of the bulb, outside the parts that should not shadow it; `0 0 1`). `models/lamp.glb` is one. The light fades smoothly to nothing at the radius, the 32 lamps that reach
  farthest toward the camera shine (nearest first), and the glow of the model itself is its emissive material (`KHR_materials_emissive_strength`). With ray tracing on, `Graphics >
  Settings > Ray tracing > Ray traced lamp shadows` makes the nearest four cast shadows; without it the light goes through walls and under things.
* **In the game:** choose it in the Build menu, point at a surface, and a right click puts it where you point (the Position slider rounds that to a
  fraction of a block, or leaves it free); `,` and `.` turn it by 15 degrees (shift: a quarter turn), the Size slider scales it; a left click on a
  placed model takes it away. A saved world holds the models by their file's name (not their order), so adding files never changes a world.

The materials are lit like the world: the sun with the shadows of the terrain and the clouds (and the model's own shadow falls on the ground),
the sky and the haze. A model has at most as many materials as its file does, and all the models together can have 512 (`ModelRenderer::MAX_PARTS`).

## A machine

A model with a `role` in `models.ini` does something in the factory. There are four roles, and the samples use all of them:

```ini
[belt]
role = belt
speed = 1.2          # blocks a second
port_height = 0.3    # how high above the model's origin its ports are

[smelter]
role = machine
recipe = 2 ore_chunk -> ingot   # what it takes, an arrow, what it makes (a count before a name when it is not 1; + between items)
time = 3                        # seconds from taking the items to having the new ones

[chest]
role = chest

[ore_chunk]
role = item          # what rides on the belts; it is not placed by hand
```

* **Ports.** A model has them in the middle of the sides of its box, `port_height` above its origin: **back** is the lowest X, **front** the highest, **left** the
  highest Y and **right** the lowest. An input takes items in and an output lets them out, the way the side faces. Which sides have one is `in` and `out`
  (`out = front left right`); when they are left out a belt has an input at the back and an output at the front, a chest an input at the back, and a machine
  an input at the back if its recipe takes items and an output at the front if it makes some. A model that turns or joins belts (`belt_left`, `splitter`,
  `merger` are the samples) is a whole block, so that its ports are in the middle of its sides.
* **Joined.** An output and an input that are at the same place (within 0.3 of a block) and that the items go the same way through (within about 25 degrees) are
  joined. When you place a machine near a free port of another, it is moved onto it and turned to face the same way, so a line of belts is a line of clicks; the
  turn keys (`,` and `.`) choose which of its ports is the one that is joined.
* **Belts.** A belt carries its items, 0.4 of a block apart at the least, from the input they came in at to an output, and hands them to what is joined there when
  that has room. With several outputs (a splitter) the items go to the ones that are joined and have room, in turn; with several inputs (a merger) the items of all
  of them go on one after the other. An item that cannot go on waits, so a full belt backs up to what feeds it.
* **Machines.** A machine takes the items of its recipe that come to its inputs (up to two rounds' worth), works for `time` seconds, and puts what it made on what is
  joined to its outputs, in turn if there are several. A recipe with nothing before the arrow (`recipe = -> ore_chunk`) needs nothing. The items of
  a recipe have to be models with `role = item`. When what it made has nowhere to go it stops after one more round. Point at it to read what it is doing.
* **Machines with several ingredients.** A machine whose recipe needs different items (`recipe = gear + 2 wire -> circuit`) takes them at any input, which on one belt that
  carries both can jam it: when the item at the front of the belt is one the machine has enough of, the other, behind it, never arrives. Give each ingredient a belt and an
  input of its own, and say what each input takes: `in = back right`, `takes_back = gear`, `takes_right = wire` (the item names, several if you like; a belt that brings
  something the input does not take stops at its end, and the right one is not affected). An input with no `takes_` line takes whatever the machine can use. By hand
  (the machine's window) any ingredient can be put in.
* **Digging.** A machine can dig instead of working by a recipe, which makes it a miner:

  ```ini
  [miner]
  role = machine
  mines = iron_ore -> ore_chunk, copper_ore -> copper_chunk   # a block, an arrow, the item it gives (the block's name in the Build menu, in lower case, _ for spaces)
  yield = 6          # items from one block
  time = 2           # seconds for each item
  dig_depth = 8      # how many blocks down it reaches, from the one it stands on
  dig_radius = 1     # and how many to each side
  ```

  It takes the nearest of those blocks under it, one item for each round, and when a block has given `yield` items it is gone (it becomes air; two miners that reach
  one block share what is left of it). With none in reach it says so ("no ore in reach") and looks again every second, so ore that is found or placed later is
  dug. The patches of iron, copper and coal that the world has on the ground are what the sample miner digs: while a miner is being placed, the blocks it would dig
  are outlined and counted in the status line. The items it gives have to be models with `role = item`; the blocks of the content folder can be dug too.
* **Fuel.** A machine with a `fuel` (`fuel = coal_chunk`, `burn = 12`: seconds of work one lasts) burns one for each `burn` seconds it works, keeps up to four, takes fuel at
  any of its inputs and from the hand, and stops where it is when it has none (point at it: "needs fuel", or "out of fuel" half way through a round); it burns nothing while idle.
  The samples' smelters burn coal and have a hatch for it on each side (`in = back left right`, `takes_back = ore_chunk`, `takes_left = coal_chunk`, so that a belt of coal cannot
  block a belt of ore).
* **Sorters.** `gives_left = ingot gear` (also `gives_front`, `gives_back`, `gives_right`) says what an output lets out: an item goes out at an output that names it, and if
  none does, at the outputs that name nothing. The `sorter` (`out = front left`, `gives_left` the made things) sends what was made to the left and everything else straight on. An
  item whose output is blocked, or leads nowhere, waits for it and holds the belt back; it is never sent the other way.
* **Slopes.** `out_height` (against `port_height`, both in blocks above the model's origin) puts the outputs higher or lower than the inputs: `belt_up` has `port_height = 0.3` and
  `out_height = 1.3`, a belt that climbs a block over a block; `belt_down` the other way round (its origin is at its low end, so it stands on the lower ground and its input is a block
  up). The items go in a straight line between the ports (leaning with them), and the belt that is joined to the output is a block higher or lower. Ports at different heights are
  not joined, and a model that is placed is not moved onto a port a block above it.
* **Power.** A machine with `power = 25` (kilowatts) works only while it is joined to a network whose generators give enough, and as fast as the power it gets: when the machines in a
  network ask for more than the generators can give, each works at that share. A **generator** is a machine with `generates = 120`, a `fuel` and no recipe: it gives its power while it
  has fuel, burning it as fast as the load needs (half the load, half as fast; idle, none). A model with `role = pole` and `reach = 8` joins what is near it. Things take part
  in power by wires: one is joined to every other within its `reach` or the other's (a pole's 8 blocks, a generator's 3, a machine's 0, so that a pole or a generator has to reach
  it; `reach = 5` says another), and what is joined, one to another, is a network. Point at one (or place a pole) to see its wires (yellow lines), and what it says: "no power: not
  joined to a generator", "low power: 75%", a generator's "gives 75 of 120 power", a pole's "3 things joined, 75 of 120 power used". The samples' miners, press, wire drawer and
  assembler draw power; the factory demo has a coal generator and two poles.
* **Moving parts.** `animate = spin gear_part 0 0 1 90 at 0 0 0.7; slide piston 0 0 1 0.1 1 at 0 0 0.6` makes a machine draw other models with it, which move while it works:
  `spin <model> <axis x y z> <degrees a second>` turns one about its origin, `slide <model> <axis> <blocks each way> <times a second>` moves one back and forth, and `at x y z` is
  where the part's origin is in the machine's own space (before its size and turn; the part's own file is drawn from there, so it stands on its origin, which is where it
  turns). The part is a model like any other (its file in `models/`, `placeable = false` in `models.ini` so that the Build menu does not offer it); the clock is the seconds the machine
  has worked (a generator's, at full load), so a machine that stops stops where it is, and one that works slower for lack of power moves slower. The samples have a spinning rotor on
  the miner, a piston on the press, a spool on the wire drawer and an arm on the assembler, and a fan on the generator (`Tools/factory_models.py` makes them).
* **Smoke, steam and sparks.** `emit = smoke 0 0 1.3 rate 7 size 0.25; steam 0.3 0 0.9; sparks 0 0 0.8` makes a machine let particles out while it works: `smoke` (dark puffs that rise,
  lean with the wind and thin out), `steam` (white, faster, gone sooner) or `sparks` (small, hot, thrown up and falling), from `x y z` in the machine's own space (before its size and
  turn), and optionally `rate` (how many a second, 0.5 to 40; the kind has its own) and `size` (the radius a particle starts with, in blocks, up to 2). A machine lets them out while
  it works (one that burns fuel only while it has some, one that draws power only while it has some), and what is in the air goes on after it stops. A generator's are the
  stronger the more load it has. Settings > Graphics > "Smoke and steam" says how much of them is drawn. The samples: the smelters' chimneys, the generator's stack, the press's
  steam and the assembler's sparks.
* **Chests** keep everything that comes to them (point at one to read what it holds). A chest with an output (`out = front`, and `rate`, the items a second) also puts what it
  holds out on what is joined to it, one kind after the other: the sample `unloader`. One in the middle of a line is a buffer, and one at the start feeds a line from what you
  put in it.
* **Costs.** Any model can have a `cost` (`cost = 6 ingot + 2 copper_ingot`, items like a recipe's). While `Build > Free building` is on (it is to begin with) nothing is
  taken. Off, placing a model takes its cost from your inventory (the status line says what it costs, or what you lack, and a right click without enough places nothing),
  and a left click on it gives the cost back, with what it held. The costs of the samples are in iron and copper ingots; the inventory's "Give myself" is where the
  first ones come from.
* **By hand.** `I` (or Build > Inventory) shows what you carry. A right click on a chest or a machine opens its window: what is inside (for a machine, the items it
  took and has not used and the ones it made and could not put anywhere), with buttons to take them out, and what you carry that fits, to put in (a chest takes
  anything, a machine the items of its recipe, up to two rounds' worth). A left click takes the model away, and whatever it held (a chest's items, what a machine
  took or made, what was on a belt) comes to your inventory. The inventory window has a "Give myself" section with a button for every item, to try a machine
  without mining for it. What you carry is saved with the world (the `INVT` section).
* **Depots and objectives.** A chest with `depot = true` (the sample `depot`) uses up what comes to its inputs, or is put into it by hand, and counts it: it keeps nothing and never fills.
  `goals.ini` in this folder lists the objectives, done one after the other (the Objectives window: `O`, or World > Objectives): a section each with `title`, `text`, `deliver = 10 ingot + 5 gear`
  (what has to have come to depots, in total since the world began) and `reward = 4 ingot` (what is added to what you carry when it is done). The items are models with `role = item`.
* **Saving.** The items on the belts, what the machines hold and are doing and what the chests keep are saved with the world (the `FACT` section), by the id each
  placed model has.

`World > Factory demo here` builds an example on flat ground where the camera looks (`Game/Src/FactoryDemo.cpp` lists its models, which are the samples): three miners
(each on a patch of iron ore that it digs, and uses up) that feed a merger, a splitter that shares the ore between a smelter on each side and a chest, and a last merger that joins what comes out; apart from it, a chest that unloads
ore onto a belt to a smelter and a chest, to try by hand, and a line of circuits (a press, a wire drawer and an assembler). Doing it again in the same place gives one demo, not two.

## Not here yet

Choosing a recipe for a machine, belts that go up and down more than a block, and animations that are more than turning and sliding.
