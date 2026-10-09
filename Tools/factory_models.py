"""The factory's sample models (used by make_sample_models.py): belts, junctions, machines, chests and the items on the belts.

Each is made of beveled boxes and cylinders with PBR surfaces (surfaces.py): painted and brushed metal with seams, rivets and chipped paint, rubber with tread,
brick, ore. Their ports are where models.ini and MachineSpec expect them: in the middle of the sides of the box of the model, 0.3 above its origin (a belt's surface
is at 0.3), so the boxes have to stay as they are: a belt 1 x 0.8, everything else a block wide, a chest 1 x 0.83.
"""
import math
import os

from glb import Glb, Mesh
import surfaces as sf

_cache = {}


def surface(name, make):
    if name not in _cache:
        print('surface', name)
        _cache[name] = make()
    return _cache[name]


def steel():
    return surface('steel', lambda: sf.brushed_steel(128, panels=2, seed=1))


def dark_steel():
    return surface('dark_steel', lambda: sf.brushed_steel(128, tone=(78, 82, 90), panels=2, seed=11))


def rubber():
    return surface('rubber', lambda: sf.rubber_belt(128))


def rubber_plain():
    return surface('rubber_plain', lambda: sf.rubber_belt(128, chevrons=False))


def orange():
    return surface('orange', lambda: sf.painted_metal((228, 112, 18), seed=21, name='orange paint'))


def blue():
    return surface('blue', lambda: sf.painted_metal((38, 74, 120), seed=22, name='blue paint'))


def teal():
    return surface('teal', lambda: sf.painted_metal((28, 108, 96), seed=23, name='teal paint'))


def gray():
    return surface('gray', lambda: sf.painted_metal((104, 110, 120), seed=24, name='gray paint'))


def brown():
    return surface('brown', lambda: sf.painted_metal((126, 72, 42), seed=25, name='brown paint'))


def navy():
    return surface('navy', lambda: sf.painted_metal((22, 44, 82), seed=26, name='navy paint', chipped=0.3))


def small_steel():
    return surface('small_steel', lambda: sf.brushed_steel(64, panels=1, seed=41))


def small_copper():
    return surface('small_copper', lambda: sf.brushed_metal((224, 128, 88), size=64, name='copper', seed=42, roughness=0.26))


def brass():
    return surface('brass', lambda: sf.brushed_metal((220, 172, 72), name='brass', seed=31))


def copper():
    return surface('copper', lambda: sf.brushed_metal((224, 128, 88), name='copper', seed=32, roughness=0.26))


def gold():
    return surface('gold', lambda: sf.brushed_metal((236, 190, 70), name='gold', seed=33, roughness=0.22))


def brick():
    return surface('brick', lambda: sf.brick(128, tone=(112, 54, 42)))


def dark_plastic():
    return surface('dark_plastic', lambda: sf.plastic((14, 14, 16), name='dark plastic', roughness=0.55))


def board():
    return surface('board', lambda: sf.plastic((12, 104, 58), name='circuit board', roughness=0.4, seed=8))


def chip():
    return surface('chip', lambda: sf.plastic((18, 18, 22), name='chip', roughness=0.35, seed=9))


FIRE = {'name': 'fire', 'pbrMetallicRoughness': {'baseColorFactor': [1.0, 0.55, 0.15, 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.3},
        'emissiveFactor': [1.0, 0.45, 0.1], 'extensions': {'KHR_materials_emissive_strength': {'emissiveStrength': 2.5}}}


def bolts(mesh, points, y, radius=0.032, height=0.025):
    for x, z in points:
        mesh.cylinder_y(y, y + height, radius, segments=10, center=(x, z), top_radius=radius * 0.82, uv_scale=0.2)


# ---- Belts ----

def make_belt(out):
    g = Glb()
    s, r = g.surface(steel()), g.surface(rubber())
    frame, belt = Mesh(), Mesh()
    frame.bevel_box((-0.5, 0.0, -0.4), (0.5, 0.2, 0.4), 0.025, uv_scale=1.0)
    for z0, z1 in ((-0.4, -0.32), (0.32, 0.4)):
        frame.bevel_box((-0.5, 0.2, z0), (0.5, 0.35, z1), 0.02, uv_scale=1.0)
    belt.bevel_box((-0.5, 0.2, -0.32), (0.5, 0.3, 0.32), 0.012, uv_scale=1.0, uv_offset=(0.0, 0.5))
    bolts(frame, [(-0.4, -0.36), (-0.4, 0.36), (0.4, -0.36), (0.4, 0.36)], 0.35)
    g.save(os.path.join(out, 'belt.glb'), [g.mesh(frame, s), g.mesh(belt, r)], 'belt')


def make_turn(out, left, name):
    """A belt that comes in at the back and goes out at the left or the right."""
    g = Glb()
    s, r = g.surface(steel()), g.surface(rubber())
    k = -1 if left else 1  # the side it turns to is toward -Z for a left turn

    def z(a, b):
        return tuple(sorted((k * a, k * b)))

    frame, belt = Mesh(), Mesh()
    frame.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.2, 0.5), 0.025, uv_scale=1.0)
    for (xa, xb), (oa, ob) in (((-0.5, 0.4), (-0.4, -0.32)), ((0.32, 0.4), (-0.4, 0.5)), ((-0.5, -0.32), (0.32, 0.4)), ((-0.4, -0.32), (0.32, 0.5))):
        z0, z1 = z(oa, ob)
        frame.bevel_box((xa, 0.2, z0), (xb, 0.35, z1), 0.02, uv_scale=1.0)
    z0, z1 = z(-0.32, 0.32)
    belt.bevel_box((-0.5, 0.2, z0), (0.32, 0.3, z1), 0.012, uv_scale=1.0, uv_offset=(0.0, 0.5))
    z0, z1 = z(0.32, 0.5)
    axes = ((0, 0, -1), (1, 0, 0)) if left else ((0, 0, 1), (-1, 0, 0))  # (the picture runs along the way out: -Z for a left turn)
    belt.bevel_box((-0.32, 0.2, z0), (0.32, 0.3, z1), 0.012, uv_scale=1.0, uv_offset=(0.0, 0.5), top_axes=axes)
    bolts(frame, [(-0.42, -0.45), (-0.42, 0.45), (0.42, -0.45), (0.42, 0.45)], 0.2)
    g.save(os.path.join(out, name + '.glb'), [g.mesh(frame, s), g.mesh(belt, r)], name)


def make_junction(out, name, color):
    """A block where belts meet; the middle is colored (a splitter blue, a merger amber)."""
    g = Glb()
    s, r = g.surface(steel()), g.surface(rubber_plain())
    cap = g.surface(surface('cap_' + name, lambda: sf.plastic(color, name=name + ' cap', roughness=0.35, seed=12)))
    plate, arms, posts, middle = Mesh(), Mesh(), Mesh(), Mesh()
    plate.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.2, 0.5), 0.025, uv_scale=1.0)
    arms.bevel_box((-0.5, 0.2, -0.33), (0.5, 0.28, 0.33), 0.01, uv_scale=1.0)
    arms.bevel_box((-0.33, 0.2, -0.5), (0.33, 0.28, 0.5), 0.01, uv_scale=1.0)
    for x in (-0.5, 0.33):
        for zz in (-0.5, 0.33):
            posts.bevel_box((x, 0.2, zz), (x + 0.17, 0.34, zz + 0.17), 0.02, uv_scale=1.0)
    middle.cylinder_y(0.28, 0.35, 0.15, segments=24, uv_scale=0.3, top_radius=0.13)
    g.save(os.path.join(out, name + '.glb'), [g.mesh(plate, s), g.mesh(posts, s), g.mesh(arms, r), g.mesh(middle, cap)], name)


def make_sorter(out):
    """A belt that goes straight on and has a branch at the left, where the items its models.ini names go out (a sorter); the middle is violet."""
    g = Glb()
    s, r = g.surface(steel()), g.surface(rubber_plain())
    cap = g.surface(surface('cap_sorter', lambda: sf.plastic((150, 84, 214), name='sorter cap', roughness=0.35, seed=14)))
    plate, arms, posts, middle, arrow = Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    plate.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.2, 0.5), 0.025, uv_scale=1.0)
    arms.bevel_box((-0.5, 0.2, -0.33), (0.5, 0.28, 0.33), 0.01, uv_scale=1.0)    # straight on
    arms.bevel_box((-0.33, 0.2, -0.5), (0.33, 0.28, -0.1), 0.01, uv_scale=1.0)   # the way out at the left (toward -Z)
    for x in (-0.5, 0.33):
        for zz in (-0.5, 0.33):
            posts.bevel_box((x, 0.2, zz), (x + 0.17, 0.34, zz + 0.17), 0.02, uv_scale=1.0)
    middle.cylinder_y(0.28, 0.35, 0.15, segments=24, uv_scale=0.3, top_radius=0.13)
    # A little arrow plate on the branch that says where the named items go.
    arrow.bevel_box((-0.07, 0.28, -0.46), (0.07, 0.31, -0.22), 0.008, uv_scale=0.5)
    g.save(os.path.join(out, 'sorter.glb'), [g.mesh(plate, s), g.mesh(posts, s), g.mesh(arms, r), g.mesh(middle, cap), g.mesh(arrow, cap)], 'sorter')


def make_sorter(out):
    """A belt that goes straight on and has a branch at the left, where the items its models.ini names go out (a sorter); the middle is violet."""
    g = Glb()
    s, r = g.surface(steel()), g.surface(rubber_plain())
    cap = g.surface(surface('cap_sorter', lambda: sf.plastic((150, 84, 214), name='sorter cap', roughness=0.35, seed=14)))
    plate, arms, posts, middle, arrow = Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    plate.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.2, 0.5), 0.025, uv_scale=1.0)
    arms.bevel_box((-0.5, 0.2, -0.33), (0.5, 0.28, 0.33), 0.01, uv_scale=1.0)    # straight on
    arms.bevel_box((-0.33, 0.2, -0.5), (0.33, 0.28, -0.1), 0.01, uv_scale=1.0)   # the way out at the left (toward -Z)
    for x in (-0.5, 0.33):
        for zz in (-0.5, 0.33):
            posts.bevel_box((x, 0.2, zz), (x + 0.17, 0.34, zz + 0.17), 0.02, uv_scale=1.0)
    middle.cylinder_y(0.28, 0.35, 0.15, segments=24, uv_scale=0.3, top_radius=0.13)
    # A little arrow plate on the branch that says where the named items go.
    arrow.bevel_box((-0.07, 0.28, -0.46), (0.07, 0.31, -0.22), 0.008, uv_scale=0.5)
    g.save(os.path.join(out, 'sorter.glb'), [g.mesh(plate, s), g.mesh(posts, s), g.mesh(arms, r), g.mesh(middle, cap), g.mesh(arrow, cap)], 'sorter')


def make_sorter(out):
    """A belt that goes straight on and has a branch at the left, where the items its models.ini names go out (a sorter); the middle is violet."""
    g = Glb()
    s, r = g.surface(steel()), g.surface(rubber_plain())
    cap = g.surface(surface('cap_sorter', lambda: sf.plastic((150, 84, 214), name='sorter cap', roughness=0.35, seed=14)))
    plate, arms, posts, middle, arrow = Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    plate.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.2, 0.5), 0.025, uv_scale=1.0)
    arms.bevel_box((-0.5, 0.2, -0.33), (0.5, 0.28, 0.33), 0.01, uv_scale=1.0)    # straight on
    arms.bevel_box((-0.33, 0.2, -0.5), (0.33, 0.28, -0.1), 0.01, uv_scale=1.0)   # the way out at the left (toward -Z)
    for x in (-0.5, 0.33):
        for zz in (-0.5, 0.33):
            posts.bevel_box((x, 0.2, zz), (x + 0.17, 0.34, zz + 0.17), 0.02, uv_scale=1.0)
    middle.cylinder_y(0.28, 0.35, 0.15, segments=24, uv_scale=0.3, top_radius=0.13)
    # A little arrow plate on the branch that says where the named items go.
    arrow.bevel_box((-0.07, 0.28, -0.46), (0.07, 0.31, -0.22), 0.008, uv_scale=0.5)
    g.save(os.path.join(out, 'sorter.glb'), [g.mesh(plate, s), g.mesh(posts, s), g.mesh(arms, r), g.mesh(middle, cap), g.mesh(arrow, cap)], 'sorter')


def make_sorter(out):
    """A belt that goes straight on and has a branch at the left, where the items its models.ini names go out (a sorter); the middle is violet."""
    g = Glb()
    s, r = g.surface(steel()), g.surface(rubber_plain())
    cap = g.surface(surface('cap_sorter', lambda: sf.plastic((150, 84, 214), name='sorter cap', roughness=0.35, seed=14)))
    plate, arms, posts, middle, arrow = Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    plate.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.2, 0.5), 0.025, uv_scale=1.0)
    arms.bevel_box((-0.5, 0.2, -0.33), (0.5, 0.28, 0.33), 0.01, uv_scale=1.0)    # straight on
    arms.bevel_box((-0.33, 0.2, -0.5), (0.33, 0.28, -0.1), 0.01, uv_scale=1.0)   # the way out at the left (toward -Z)
    for x in (-0.5, 0.33):
        for zz in (-0.5, 0.33):
            posts.bevel_box((x, 0.2, zz), (x + 0.17, 0.34, zz + 0.17), 0.02, uv_scale=1.0)
    middle.cylinder_y(0.28, 0.35, 0.15, segments=24, uv_scale=0.3, top_radius=0.13)
    # A little arrow plate on the branch that says where the named items go.
    arrow.bevel_box((-0.07, 0.28, -0.46), (0.07, 0.31, -0.22), 0.008, uv_scale=0.5)
    g.save(os.path.join(out, 'sorter.glb'), [g.mesh(plate, s), g.mesh(posts, s), g.mesh(arms, r), g.mesh(middle, cap), g.mesh(arrow, cap)], 'sorter')


# ---- Machines ----

def make_miner(out):
    g = Glb()
    plate, paint, steel_m, brass_m, dark = g.surface(dark_steel()), g.surface(orange()), g.surface(steel()), g.surface(brass()), g.surface(dark_plastic())
    base, body, column, band, slot = Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    base.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.16, 0.5), 0.03, uv_scale=1.0)
    bolts(base, [(-0.43, -0.43), (-0.43, 0.43), (0.43, -0.43), (0.43, 0.43)], 0.16)
    body.bevel_box((-0.4, 0.16, -0.4), (0.4, 0.64, 0.4), 0.06, uv_scale=1.0)
    body.bevel_box((-0.3, 0.64, -0.3), (0.3, 0.8, 0.3), 0.04, uv_scale=1.0)
    body.bevel_box((-0.16, 0.8, -0.16), (0.16, 1.0, 0.16), 0.03, uv_scale=1.0)
    column.cylinder_y(0.8, 1.32, 0.075, segments=20, uv_scale=0.3)
    column.cylinder_y(1.22, 1.3, 0.12, segments=20, uv_scale=0.3)
    column.bevel_box((0.3, 0.2, -0.2), (0.5, 0.38, 0.2), 0.02, uv_scale=0.5)  # the spout the items come out of, on the +X side
    band.bevel_box((-0.41, 0.36, -0.41), (0.41, 0.42, 0.41), 0.012, uv_scale=0.5)
    slot.box((0.49, 0.24, -0.14), (0.5, 0.34, 0.14))
    g.save(os.path.join(out, 'miner.glb'), [g.mesh(base, plate), g.mesh(body, paint), g.mesh(column, steel_m), g.mesh(band, brass_m), g.mesh(slot, dark)], 'miner')


def make_smelter(out, name='smelter', tone=(112, 54, 42)):
    g = Glb()
    brick_surface = surface('brick_' + name, lambda: sf.brick(128, tone=tone, seed=5 + len(name)))
    plate, bricks, steel_m, dark, fire = g.surface(dark_steel()), g.surface(brick_surface), g.surface(steel()), g.surface(dark_plastic()), None
    g.materials.append(FIRE)
    fire = len(g.materials) - 1
    base, body, top, mouth, openings, flame = Mesh(), Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    base.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.12, 0.5), 0.03, uv_scale=1.0)
    body.bevel_box((-0.45, 0.12, -0.45), (0.45, 0.78, 0.45), 0.025, uv_scale=1.0)
    top.bevel_box((-0.5, 0.78, -0.5), (0.5, 0.86, 0.5), 0.02, uv_scale=1.0)
    bolts(top, [(-0.42, -0.42), (-0.42, 0.42), (0.42, -0.42), (0.42, 0.42)], 0.86)
    top.cylinder_y(0.86, 1.28, 0.13, segments=24, top_radius=0.105, uv_scale=0.4)
    top.cylinder_y(1.2, 1.32, 0.165, segments=24, top_radius=0.15, uv_scale=0.4)
    mouth.bevel_box((0.4, 0.12, -0.3), (0.48, 0.6, 0.3), 0.02, uv_scale=0.6)  # the door's frame, on the +X side where it comes out
    mouth.bevel_box((-0.48, 0.14, -0.26), (-0.4, 0.5, 0.26), 0.02, uv_scale=0.6)  # and the one round the slot the ore goes in at, on the -X side
    openings.box((0.48, 0.2, -0.22), (0.49, 0.52, 0.22))
    openings.box((-0.49, 0.2, -0.2), (-0.48, 0.44, 0.2))
    flame.box((0.49, 0.25, -0.17), (0.495, 0.46, 0.17))
    # A little hatch on each side that the fuel goes in at.
    for z0, z1, sign in ((0.44, 0.49, 1), (-0.49, -0.44, -1)):
        mouth.bevel_box((-0.2, 0.14, z0), (0.2, 0.46, z1), 0.015, uv_scale=0.5)
        openings.box((-0.15, 0.2, 0.49 if sign > 0 else -0.495), (0.15, 0.4, 0.495 if sign > 0 else -0.49))
    g.save(os.path.join(out, name + '.glb'), [g.mesh(base, plate), g.mesh(body, bricks), g.mesh(top, steel_m), g.mesh(mouth, steel_m), g.mesh(openings, dark), g.mesh(flame, fire)], name)


def make_chest(out, name='chest', paint=None, lid_paint=None, slot_front=False):
    g = Glb()
    body_surface = paint or blue
    lid_surface = lid_paint or navy
    body_m, lid_m, brass_m, steel_m, dark = g.surface(body_surface()), g.surface(lid_surface()), g.surface(brass()), g.surface(steel()), g.surface(dark_plastic())
    body, lid, bands, guards, slots = Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    body.bevel_box((-0.5, 0.0, -0.4), (0.5, 0.52, 0.4), 0.03, uv_scale=1.0)
    lid.bevel_box((-0.5, 0.52, -0.4), (0.5, 0.68, 0.4), 0.05, uv_scale=1.0)
    for x in (-0.36, 0.24):
        bands.bevel_box((x, 0.0, -0.415), (x + 0.12, 0.68, 0.415), 0.015, uv_scale=0.5)
    for x in (-0.5, 0.38):
        for zz in (-0.4, 0.28):
            guards.bevel_box((x, 0.0, zz), (x + 0.12, 0.14, zz + 0.12), 0.015, uv_scale=0.5)
    slots.box((-0.5, 0.2, -0.18), (-0.485, 0.4, 0.18))  # where the belt comes in, on the -X side
    if slot_front:
        slots.box((0.485, 0.2, -0.18), (0.5, 0.4, 0.18))  # where it puts things out, on the +X side
        bands.bevel_box((0.46, 0.42, -0.2), (0.5, 0.47, 0.2), 0.01, uv_scale=0.3)
    g.save(os.path.join(out, name + '.glb'), [g.mesh(body, body_m), g.mesh(lid, lid_m), g.mesh(bands, brass_m), g.mesh(guards, steel_m), g.mesh(slots, dark)], name)


def make_machine(out, name, paint_surface, accent_surface, top):
    """A block-sized machine with a slot at the back and the front (its ports) and something on top that says what it does."""
    g = Glb()
    plate, paint, steel_m, accent, dark = g.surface(dark_steel()), g.surface(paint_surface()), g.surface(steel()), g.surface(accent_surface()), g.surface(dark_plastic())
    base, shell, trim, rods, openings = Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    base.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.12, 0.5), 0.03, uv_scale=1.0)
    bolts(base, [(-0.43, -0.43), (-0.43, 0.43), (0.43, -0.43), (0.43, 0.43)], 0.12)
    shell.bevel_box((-0.45, 0.12, -0.45), (0.45, 0.7, 0.45), 0.05, uv_scale=1.0)
    openings.box((-0.5, 0.2, -0.18), (-0.485, 0.4, 0.18))  # where the items come in, on the -X side
    openings.box((0.485, 0.2, -0.18), (0.5, 0.4, 0.18))    # where they go out, on the +X side
    trim.bevel_box((-0.47, 0.14, -0.22), (-0.44, 0.44, 0.22), 0.008, uv_scale=0.5)
    trim.bevel_box((0.44, 0.14, -0.22), (0.47, 0.44, 0.22), 0.008, uv_scale=0.5)
    if top == 'piston':
        rods.cylinder_y(0.7, 1.0, 0.075, segments=20, uv_scale=0.3)
        trim.cylinder_y(1.0, 1.13, 0.22, segments=28, top_radius=0.2, uv_scale=0.5)
        for x in (-0.3, 0.3):
            rods.cylinder_y(0.7, 1.08, 0.03, segments=12, center=(x, 0.0), uv_scale=0.3)
    elif top == 'spool':
        trim.cylinder_y(0.7, 0.76, 0.32, segments=28, uv_scale=0.5)
        trim.cylinder_y(0.76, 0.98, 0.2, segments=28, uv_scale=0.4)
        trim.cylinder_y(0.98, 1.04, 0.32, segments=28, uv_scale=0.5)
    else:  # an arm: a column and a beam over the middle, with a head
        trim.bevel_box((-0.38, 0.7, -0.1), (-0.22, 1.1, 0.1), 0.02, uv_scale=0.5)
        trim.bevel_box((-0.38, 0.96, -0.1), (0.2, 1.1, 0.1), 0.02, uv_scale=0.5)
        rods.bevel_box((0.12, 0.8, -0.06), (0.2, 0.96, 0.06), 0.015, uv_scale=0.5)
        rods.cylinder_y(0.72, 0.8, 0.07, segments=16, center=(0.16, 0.0), uv_scale=0.3)
    g.save(os.path.join(out, name + '.glb'), g.primitives([(base, plate), (shell, paint), (trim, accent), (rods, steel_m), (openings, dark)]), name)


def make_ramp(out, name, up):
    """A belt that climbs a block over a block (its output is a block higher than its input: port_height 0.3, out_height 1.3), or goes down one (the other way round);
    its origin is where its low end stands on the ground."""
    g = Glb()
    s, r, dark = g.surface(steel()), g.surface(rubber()), g.surface(dark_steel())

    def height(x):
        return 0.3 + (x + 0.5 if up else 0.5 - x)

    x0, x1 = -0.5, 0.5
    body, rails, belt, cleats = Mesh(), Mesh(), Mesh(), Mesh()
    # What the belt runs on: a wedge under it, and a rail along each side that stands above it.
    body.profile_z([(x0, 0.0), (x1, 0.0), (x1, height(x1) - 0.1), (x0, height(x0) - 0.1)], -0.32, 0.32, uv_scale=1.0)
    for z0, z1 in ((-0.4, -0.32), (0.32, 0.4)):
        rails.profile_z([(x0, 0.0), (x1, 0.0), (x1, height(x1) + 0.05), (x0, height(x0) + 0.05)], z0, z1, uv_scale=1.0)
    belt.profile_z([(x0, height(x0) - 0.1), (x1, height(x1) - 0.1), (x1, height(x1)), (x0, height(x0))], -0.32, 0.32, uv_scale=1.0)
    # Cleats across it, a third of a block apart, that say which way it goes.
    for k in range(3):
        x = -0.34 + 0.34 * k
        cleats.profile_z([(x, height(x)), (x + 0.04, height(x + 0.04)), (x + 0.04, height(x + 0.04) + 0.035), (x, height(x) + 0.035)], -0.3, 0.3, uv_scale=0.5)
    g.save(os.path.join(out, name + '.glb'), [g.mesh(body, dark), g.mesh(rails, s), g.mesh(belt, r), g.mesh(cleats, s)], name)


def make_ramp(out, name, up):
    """A belt that climbs a block over a block (its output is a block higher than its input: port_height 0.3, out_height 1.3), or goes down one (the other way round);
    its origin is where its low end stands on the ground."""
    g = Glb()
    s, r, dark = g.surface(steel()), g.surface(rubber()), g.surface(dark_steel())

    def height(x):
        return 0.3 + (x + 0.5 if up else 0.5 - x)

    x0, x1 = -0.5, 0.5
    body, rails, belt, cleats = Mesh(), Mesh(), Mesh(), Mesh()
    # What the belt runs on: a wedge under it, and a rail along each side that stands above it.
    body.profile_z([(x0, 0.0), (x1, 0.0), (x1, height(x1) - 0.1), (x0, height(x0) - 0.1)], -0.32, 0.32, uv_scale=1.0)
    for z0, z1 in ((-0.4, -0.32), (0.32, 0.4)):
        rails.profile_z([(x0, 0.0), (x1, 0.0), (x1, height(x1) + 0.05), (x0, height(x0) + 0.05)], z0, z1, uv_scale=1.0)
    belt.profile_z([(x0, height(x0) - 0.1), (x1, height(x1) - 0.1), (x1, height(x1)), (x0, height(x0))], -0.32, 0.32, uv_scale=1.0)
    # Cleats across it, a third of a block apart, that say which way it goes.
    for k in range(3):
        x = -0.34 + 0.34 * k
        cleats.profile_z([(x, height(x)), (x + 0.04, height(x + 0.04)), (x + 0.04, height(x + 0.04) + 0.035), (x, height(x) + 0.035)], -0.3, 0.3, uv_scale=0.5)
    g.save(os.path.join(out, name + '.glb'), [g.mesh(body, dark), g.mesh(rails, s), g.mesh(belt, r), g.mesh(cleats, s)], name)


def make_generator(out):
    """A machine that burns fuel (it comes in at the slot on the back) and gives power."""
    g = Glb()
    plate, paint, steel_m, brass_m, dark = g.surface(dark_steel()), g.surface(teal()), g.surface(steel()), g.surface(brass()), g.surface(dark_plastic())
    base, shell, trim, stack, openings, lamps = Mesh(), Mesh(), Mesh(), Mesh(), Mesh(), Mesh()
    base.bevel_box((-0.5, 0.0, -0.5), (0.5, 0.12, 0.5), 0.03, uv_scale=1.0)
    bolts(base, [(-0.43, -0.43), (-0.43, 0.43), (0.43, -0.43), (0.43, 0.43)], 0.12)
    shell.bevel_box((-0.45, 0.12, -0.45), (0.45, 0.62, 0.45), 0.05, uv_scale=1.0)
    openings.box((-0.5, 0.2, -0.18), (-0.485, 0.4, 0.18))  # where the fuel comes in, on the -X side
    trim.bevel_box((-0.47, 0.14, -0.22), (-0.44, 0.44, 0.22), 0.008, uv_scale=0.5)
    for z in (-0.45, 0.45):
        trim.bevel_box((-0.3, 0.18, z - 0.015), (0.3, 0.3, z + 0.015), 0.006, uv_scale=0.5)  # (the vents)
    trim.cylinder_y(0.62, 0.7, 0.34, segments=28, top_radius=0.3, uv_scale=0.5)  # the housing the fan turns in
    stack.cylinder_y(0.62, 1.15, 0.055, segments=14, center=(0.3, -0.3), uv_scale=0.3)
    stack.cylinder_y(1.1, 1.17, 0.085, segments=14, center=(0.3, -0.3), uv_scale=0.3)
    lamps.cylinder_y(0.5, 0.54, 0.035, segments=10, center=(0.4, 0.36), uv_scale=0.2)
    g.save(os.path.join(out, 'generator.glb'), g.primitives([(base, plate), (shell, paint), (trim, steel_m), (stack, steel_m), (openings, dark), (lamps, brass_m)]), 'generator')


def make_pole(out):
    """A power pole: a tall post with a cross arm and two insulators; its wire reaches the generators and machines near it."""
    g = Glb()
    plate, steel_m, brass_m, gray_m = g.surface(dark_steel()), g.surface(steel()), g.surface(brass()), g.surface(gray())
    base, post, arm, insulators = Mesh(), Mesh(), Mesh(), Mesh()
    base.cylinder_y(0.0, 0.1, 0.18, segments=20, top_radius=0.14, uv_scale=0.5)
    post.cylinder_y(0.1, 1.9, 0.05, segments=14, uv_scale=0.3)
    arm.bevel_box((-0.04, 1.72, -0.34), (0.04, 1.8, 0.34), 0.012, uv_scale=0.5)
    for z in (-0.28, 0.28):
        insulators.cylinder_y(1.8, 1.92, 0.035, segments=10, center=(0.0, z), top_radius=0.025, uv_scale=0.3)
    post.cylinder_y(1.88, 1.94, 0.065, segments=14, uv_scale=0.3)
    g.save(os.path.join(out, 'pole.glb'), [g.mesh(base, plate), g.mesh(post, steel_m), g.mesh(arm, brass_m), g.mesh(insulators, gray_m)], 'pole')


# ---- Items ----

def make_ore(out, name, surface_function, seed):
    g = Glb()
    rock = g.surface(surface_function())
    mesh = Mesh()
    mesh.sphere((0.0, 0.0, 0.0), 0.11, rings=8, segments=12, uv_repeat=2.0)
    # Lumpy, a little flat, and standing on its origin.
    for i, (px, py, pz) in enumerate(mesh.positions):
        ring, seg = divmod(i, 13)
        lump = 1.0 if ring in (0, 8) else 0.8 + 0.4 * sf.hash_noise(ring, seg % 12, seed)
        mesh.positions[i] = (px * lump, 0.09 + py * 0.8 * lump, pz * lump)
    g.save(os.path.join(out, name + '.glb'), [g.mesh(mesh, rock)], name)


def make_ingot(out, name, surface_function):
    g = Glb()
    metal = g.surface(surface_function())
    bar = Mesh()
    x0, x1, h, wide, narrow = -0.1, 0.1, 0.06, 0.06, 0.04
    scale = 0.2
    # A bar a little narrower at the top than at the bottom, along X, standing on its origin.
    bar._polygon([(x0, h, narrow), (x1, h, narrow), (x1, h, -narrow), (x0, h, -narrow)], (0, 1, 0), scale, (0, 0))
    bar._polygon([(x0, 0, -wide), (x1, 0, -wide), (x1, 0, wide), (x0, 0, wide)], (0, -1, 0), scale, (0, 0))
    slope = math.hypot(wide - narrow, h)
    bar._polygon([(x0, 0, wide), (x1, 0, wide), (x1, h, narrow), (x0, h, narrow)], (0, (wide - narrow) / slope, h / slope), scale, (0, 0))
    bar._polygon([(x1, 0, -wide), (x0, 0, -wide), (x0, h, -narrow), (x1, h, -narrow)], (0, (wide - narrow) / slope, -h / slope), scale, (0, 0))
    bar._polygon([(x1, 0, wide), (x1, 0, -wide), (x1, h, -narrow), (x1, h, narrow)], (1, 0, 0), scale, (0, 0))
    bar._polygon([(x0, 0, -wide), (x0, 0, wide), (x0, h, narrow), (x0, h, -narrow)], (-1, 0, 0), scale, (0, 0))
    g.save(os.path.join(out, name + '.glb'), [g.mesh(bar, metal)], name)


def make_gear(out):
    g = Glb()
    metal = g.surface(small_steel())
    cog = Mesh()
    teeth, r_in, r_out = 10, 0.072, 0.095
    points = []
    for i in range(teeth):
        a = 2 * math.pi * i / teeth
        step = 2 * math.pi / teeth
        for offset, radius in ((0.0, r_in), (0.18, r_out), (0.42, r_out), (0.6, r_in)):
            angle = a + offset * step
            points.append((radius * math.cos(angle), radius * math.sin(angle)))
    cog.prism(points, 0.0, 0.04, uv_scale=0.2)
    cog.cylinder_y(0.04, 0.062, 0.032, segments=14, uv_scale=0.2)
    g.save(os.path.join(out, 'gear.glb'), [g.mesh(cog, metal)], 'gear')


def make_wire(out):
    g = Glb()
    copper_m, reel_m = g.surface(small_copper()), g.surface(dark_plastic())
    coil, reel = Mesh(), Mesh()
    coil.cylinder_y(0.012, 0.062, 0.05, segments=20, uv_scale=0.15)
    reel.cylinder_y(0.0, 0.012, 0.075, segments=20, uv_scale=0.15)
    reel.cylinder_y(0.062, 0.074, 0.075, segments=20, uv_scale=0.15)
    g.save(os.path.join(out, 'wire.glb'), [g.mesh(coil, copper_m), g.mesh(reel, reel_m)], 'wire')


def make_circuit(out):
    g = Glb()
    board_m, chip_m, gold_m = g.surface(board()), g.surface(chip()), g.surface(gold())
    base, chips, pads = Mesh(), Mesh(), Mesh()
    base.bevel_box((-0.1, 0.0, -0.07), (0.1, 0.014, 0.07), 0.003, uv_scale=0.2)
    chips.bevel_box((-0.045, 0.014, -0.03), (0.02, 0.03, 0.03), 0.003, uv_scale=0.1)
    chips.bevel_box((0.045, 0.014, -0.045), (0.08, 0.024, -0.015), 0.002, uv_scale=0.1)
    for z in (-0.05, -0.025, 0.0, 0.025, 0.05):
        pads.bevel_box((-0.095, 0.014, z - 0.004), (-0.05, 0.017, z + 0.004), 0.001, uv_scale=0.1)
    g.save(os.path.join(out, 'circuit.glb'), [g.mesh(base, board_m), g.mesh(chips, chip_m), g.mesh(pads, gold_m)], 'circuit')


def make_all(out):
    make_belt(out)
    make_turn(out, True, 'belt_left')
    make_turn(out, False, 'belt_right')
    make_junction(out, 'splitter', (50, 115, 220))
    make_junction(out, 'merger', (232, 160, 30))
    make_sorter(out)
    make_sorter(out)
    make_sorter(out)
    make_sorter(out)
    make_miner(out)
    make_ramp(out, 'belt_up', True)
    make_ramp(out, 'belt_down', False)
    make_generator(out)
    make_pole(out)
    make_ramp(out, 'belt_up', True)
    make_ramp(out, 'belt_down', False)
    make_generator(out)
    make_pole(out)
    make_smelter(out)
    make_smelter(out, 'copper_smelter', (76, 52, 38))
    make_chest(out)
    make_chest(out, 'unloader', teal, teal, slot_front=True)
    make_machine(out, 'press', gray, steel, 'piston')
    make_machine(out, 'wire_drawer', brown, copper, 'spool')
    make_machine(out, 'assembler', blue, gold, 'arm')
    make_ore(out, 'ore_chunk', lambda: surface('rock_iron', lambda: sf.rock(size=64, tone=(96, 66, 54), fleck=(214, 176, 150), fleck_metal=0.55, seed=6)), 21)
    make_ore(out, 'copper_chunk', lambda: surface('rock_copper', lambda: sf.rock(size=64, tone=(74, 80, 66), fleck=(226, 128, 78), fleck_metal=0.85, seed=7)), 22)
    make_ore(out, 'coal_chunk', lambda: surface('rock_coal', lambda: sf.rock(size=64, tone=(26, 26, 30), fleck=(96, 98, 110), fleck_metal=0.0, seed=8)), 23)
    make_ingot(out, 'ingot', small_steel)
    make_ingot(out, 'copper_ingot', small_copper)
    make_gear(out)
    make_wire(out)
    make_circuit(out)
