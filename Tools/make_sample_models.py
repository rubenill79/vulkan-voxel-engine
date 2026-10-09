"""Writes the sample glTF models in Game/Resources/Content/models/ (python Tools/make_sample_models.py).

They are here to show what the game reads and to try the renderer's materials: a crate (pictures for the color, the roughness and the bumps), a copper pipe, a
lamp (a glowing part) and the factory's models (factory_models.py: beveled metal with painted, brushed and rubber surfaces that have normal maps, roughness,
metalness and occlusion pictures: surfaces.py makes them). Real models are made in Blender or any other tool that exports glTF (.glb), and need nothing from
these scripts.
"""
import math
import os
import struct
import sys
import zlib

import factory_models
import surfaces as sf
from glb import Glb, Mesh

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'Game', 'Resources', 'Content', 'models')


# ---- Pictures ----

def png(size, pixel):
    """pixel(x, y) -> (r, g, b, a) as 0..255 numbers."""
    raw = b''.join(b'\x00' + bytes(v for x in range(size) for v in pixel(x, y)) for y in range(size))

    def chunk(kind, data):
        body = kind + data
        return struct.pack('>I', len(data)) + body + struct.pack('>I', zlib.crc32(body) & 0xFFFFFFFF)

    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')


def noise(x, y, seed):
    h = (x * 374761393 + y * 668265263 + seed * 2246822519) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 255) / 255.0


def smooth_noise(x, y, scale, seed):
    """Value noise: smooth between random numbers on a grid `scale` pixels apart (wrapping at 256 pixels)."""
    gx, gy = x / scale, y / scale
    x0, y0 = int(math.floor(gx)), int(math.floor(gy))
    fx, fy = gx - x0, gy - y0
    fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    a, b = noise(x0, y0, seed), noise(x0 + 1, y0, seed)
    c, d = noise(x0, y0 + 1, seed), noise(x0 + 1, y0 + 1, seed)
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy


SIZE = 128
PLANKS = 4


def crate_height(x, y):
    """A height for the bumps: grooves between the planks, a frame round the edge, the grain."""
    plank = SIZE // PLANKS
    inside = y % plank
    groove = min(inside, plank - 1 - inside)
    height = 0.65 + 0.35 * min(groove / 3.0, 1.0)
    edge = min(x, y, SIZE - 1 - x, SIZE - 1 - y)
    height *= 0.8 + 0.2 * min(edge / 6.0, 1.0)
    height += 0.06 * (smooth_noise(x * 0.3, y * 6.0, 1.0, 5) - 0.5)
    return height


def crate_color(x, y):
    plank = SIZE // PLANKS
    index = y // plank
    tone = 0.85 + 0.3 * noise(index, 0, 9)
    grain = smooth_noise(x, y, 1.0, 7) * 0.0 + 0.5 * smooth_noise(x * 0.5, y * 8.0, 1.0, 3) + 0.5 * smooth_noise(x * 0.12, y * 2.0, 1.0, 4)
    shade = tone * (0.75 + 0.35 * grain)
    inside = y % plank
    if min(inside, plank - 1 - inside) < 2:
        shade *= 0.55
    return (int(min(255, 0.62 * 255 * shade)), int(min(255, 0.40 * 255 * shade)), int(min(255, 0.21 * 255 * shade)), 255)


def crate_normal(x, y):
    def h(px, py):
        return crate_height(min(max(px, 0), SIZE - 1), min(max(py, 0), SIZE - 1))
    strength = 5.0
    dx = (h(x + 1, y) - h(x - 1, y)) * strength
    dy = (h(x, y + 1) - h(x, y - 1)) * strength
    length = math.sqrt(dx * dx + dy * dy + 1.0)
    # glTF normal maps: +X right, +Y up in the picture (the image's rows go down, so dy is flipped).
    return (int((-dx / length * 0.5 + 0.5) * 255), int((dy / length * 0.5 + 0.5) * 255), int((1.0 / length * 0.5 + 0.5) * 255), 255)


def crate_metal_rough(x, y):
    # Rough wood (green: roughness), no metal (blue), a little shine in the grooves' polish.
    rough = 0.72 + 0.2 * smooth_noise(x * 0.4, y * 5.0, 1.0, 12)
    return (255, int(min(1.0, rough) * 255), 0, 255)


def make_crate():
    g = Glb()
    color = g.image(png(SIZE, crate_color))
    normal = g.image(png(SIZE, crate_normal))
    rough = g.image(png(SIZE, crate_metal_rough))
    g.materials.append({'name': 'wood', 'pbrMetallicRoughness': {'baseColorTexture': {'index': color}, 'metallicFactor': 1.0, 'roughnessFactor': 1.0,
                                                                   'metallicRoughnessTexture': {'index': rough}},
                        'normalTexture': {'index': normal, 'scale': 1.0}})
    mesh = Mesh()
    mesh.box((-0.45, 0.0, -0.45), (0.45, 0.9, 0.45))
    g.save(os.path.join(OUT, 'crate.glb'), [g.mesh(mesh, 0)], 'crate')


def make_pipe():
    g = Glb()
    copper_m = g.surface(factory_models.copper())
    steel_m = g.surface(factory_models.steel())
    pipe, flanges = Mesh(), Mesh()
    pipe.cylinder_x(-0.5, 0.5, 0.16, 0.5, 0.0, caps=False)
    flanges.cylinder_x(-0.5, -0.4, 0.25, 0.5, 0.0)
    flanges.cylinder_x(0.4, 0.5, 0.25, 0.5, 0.0)
    flanges.cylinder_x(-0.06, 0.06, 0.2, 0.5, 0.0)
    # Bolts round the end flanges, on their inner faces.
    for x0, x1 in ((-0.4, -0.388), (0.388, 0.4)):
        for i in range(6):
            angle = 2 * math.pi * i / 6
            flanges.cylinder_x(x0, x1, 0.022, 0.5 + 0.2 * math.cos(angle), 0.2 * math.sin(angle), segments=8)
    g.save(os.path.join(OUT, 'copper_pipe.glb'), [g.mesh(pipe, copper_m), g.mesh(flanges, steel_m)], 'copper_pipe')


def make_lamp():
    g = Glb()
    paint = g.surface(sf.painted_metal((36, 38, 44), seed=41, name='lamp paint', chipped=0.6))
    g.materials.append({'name': 'glow', 'pbrMetallicRoughness': {'baseColorFactor': [1.0, 0.85, 0.55, 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.2},
                        'emissiveFactor': [1.0, 0.78, 0.4], 'extensions': {'KHR_materials_emissive_strength': {'emissiveStrength': 1.6}}})
    glow = len(g.materials) - 1
    stand, bulb = Mesh(), Mesh()
    stand.cylinder_y(0.0, 0.08, 0.28, uv_scale=0.6)
    stand.cylinder_y(0.08, 0.14, 0.2, uv_scale=0.6, top_radius=0.1)
    stand.cylinder_y(0.14, 1.0, 0.04, uv_scale=0.4)
    stand.cylinder_y(1.0, 1.06, 0.2, segments=24, uv_scale=0.6)
    bulb.sphere((0.0, 1.22, 0.0), 0.17)
    g.save(os.path.join(OUT, 'lamp.glb'), [g.mesh(stand, paint), g.mesh(bulb, glow)], 'lamp')


if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    make_crate()
    make_pipe()
    make_lamp()
    factory_models.make_all(OUT)
    sys.exit(0)
