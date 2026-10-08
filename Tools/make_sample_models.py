"""Writes the sample glTF models in Game/Resources/Content/models/ (python Tools/make_sample_models.py).

They are here to show what the game reads and to try the renderer's materials: a crate (picture for the color, the roughness and the
bumps), a copper pipe (bare metal, no pictures) and a lamp (a glowing part). Real models are made in Blender or any other tool that
exports glTF (.glb), and need nothing from this script.
"""
import json
import math
import os
import struct
import sys
import zlib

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


# ---- Geometry (glTF's own axes: Y up, the front toward +Z) ----

class Mesh:
    def __init__(self):
        self.positions, self.normals, self.uvs, self.indices = [], [], [], []

    def quad(self, corners, normal, uvs=((0, 1), (1, 1), (1, 0), (0, 0))):
        base = len(self.positions)
        for c, uv in zip(corners, uvs):
            self.positions.append(c)
            self.normals.append(normal)
            self.uvs.append(uv)
        self.indices += [base, base + 1, base + 2, base, base + 2, base + 3]

    def box(self, lo, hi, top=True):
        (x0, y0, z0), (x1, y1, z1) = lo, hi
        self.quad([(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)], (0, 0, 1))
        self.quad([(x1, y0, z0), (x0, y0, z0), (x0, y1, z0), (x1, y1, z0)], (0, 0, -1))
        self.quad([(x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1)], (1, 0, 0))
        self.quad([(x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0)], (-1, 0, 0))
        if top:
            self.quad([(x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0)], (0, 1, 0))
        self.quad([(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)], (0, -1, 0))

    def top(self, x0, x1, z0, z1, y, uv):
        """A face looking up (for a box made without its top), its texture coordinates uv(x, z) at each corner."""
        corners = [(x0, y, z1), (x1, y, z1), (x1, y, z0), (x0, y, z0)]
        self.quad(corners, (0, 1, 0), [uv(c[0], c[2]) for c in corners])

    def cylinder_x(self, x0, x1, radius, center_y, center_z, segments=32, caps=True):
        """A cylinder along X from x0 to x1, with smooth sides."""
        base = len(self.positions)
        for i in range(segments + 1):
            angle = 2 * math.pi * i / segments
            ny, nz = math.cos(angle), math.sin(angle)
            for x in (x0, x1):
                self.positions.append((x, center_y + radius * ny, center_z + radius * nz))
                self.normals.append((0, ny, nz))
                self.uvs.append((i / segments, 0 if x == x0 else 1))
        for i in range(segments):
            a, b, c, d = base + 2 * i, base + 2 * i + 1, base + 2 * i + 2, base + 2 * i + 3
            # (seen from outside, counter-clockwise)
            self.indices += [a, c, b, b, c, d]
        if caps:
            for x, sign in ((x0, -1), (x1, 1)):
                middle = len(self.positions)
                self.positions.append((x, center_y, center_z))
                self.normals.append((sign, 0, 0))
                self.uvs.append((0.5, 0.5))
                for i in range(segments + 1):
                    angle = 2 * math.pi * i / segments
                    self.positions.append((x, center_y + radius * math.cos(angle), center_z + radius * math.sin(angle)))
                    self.normals.append((sign, 0, 0))
                    self.uvs.append((0.5 + 0.5 * math.cos(angle), 0.5 + 0.5 * math.sin(angle)))
                for i in range(segments):
                    if sign > 0:
                        self.indices += [middle, middle + 1 + i, middle + 2 + i]
                    else:
                        self.indices += [middle, middle + 2 + i, middle + 1 + i]

    def cylinder_y(self, y0, y1, radius, segments=32):
        base = len(self.positions)
        for i in range(segments + 1):
            angle = 2 * math.pi * i / segments
            nx, nz = math.cos(angle), math.sin(angle)
            for y in (y0, y1):
                self.positions.append((radius * nx, y, radius * nz))
                self.normals.append((nx, 0, nz))
                self.uvs.append((i / segments, 0 if y == y0 else 1))
        for i in range(segments):
            a, b, c, d = base + 2 * i, base + 2 * i + 1, base + 2 * i + 2, base + 2 * i + 3
            self.indices += [a, b, c, b, d, c]
        for y, sign in ((y0, -1), (y1, 1)):
            middle = len(self.positions)
            self.positions.append((0, y, 0))
            self.normals.append((0, sign, 0))
            self.uvs.append((0.5, 0.5))
            for i in range(segments + 1):
                angle = 2 * math.pi * i / segments
                self.positions.append((radius * math.cos(angle), y, radius * math.sin(angle)))
                self.normals.append((0, sign, 0))
                self.uvs.append((0.5 + 0.5 * math.cos(angle), 0.5 + 0.5 * math.sin(angle)))
            for i in range(segments):
                if sign > 0:
                    self.indices += [middle, middle + 2 + i, middle + 1 + i]
                else:
                    self.indices += [middle, middle + 1 + i, middle + 2 + i]

    def sphere(self, center, radius, rings=16, segments=32):
        base = len(self.positions)
        for r in range(rings + 1):
            theta = math.pi * r / rings
            for s in range(segments + 1):
                phi = 2 * math.pi * s / segments
                n = (math.sin(theta) * math.cos(phi), math.cos(theta), math.sin(theta) * math.sin(phi))
                self.positions.append((center[0] + radius * n[0], center[1] + radius * n[1], center[2] + radius * n[2]))
                self.normals.append(n)
                self.uvs.append((s / segments, r / rings))
        for r in range(rings):
            for s in range(segments):
                a = base + r * (segments + 1) + s
                b = a + segments + 1
                self.indices += [a, a + 1, b, a + 1, b + 1, b]


# ---- The .glb file ----

class Glb:
    def __init__(self):
        self.binary = bytearray()
        self.views, self.accessors, self.images, self.textures, self.materials, self.meshes = [], [], [], [], [], []

    def view(self, data, target=None):
        while len(self.binary) % 4:
            self.binary.append(0)
        entry = {'buffer': 0, 'byteOffset': len(self.binary), 'byteLength': len(data)}
        if target:
            entry['target'] = target
        self.binary += data
        self.views.append(entry)
        return len(self.views) - 1

    def accessor(self, values, component, kind, target, with_bounds=False):
        flat = [v for row in values for v in (row if isinstance(row, (tuple, list)) else (row,))]
        data = struct.pack('<%d%s' % (len(flat), 'f' if component == 5126 else 'H' if component == 5123 else 'I'), *flat)
        entry = {'bufferView': self.view(data, target), 'componentType': component, 'count': len(values), 'type': kind}
        if with_bounds:
            entry['min'] = [min(v[i] for v in values) for i in range(3)]
            entry['max'] = [max(v[i] for v in values) for i in range(3)]
        self.accessors.append(entry)
        return len(self.accessors) - 1

    def image(self, png_bytes):
        self.images.append({'bufferView': self.view(png_bytes), 'mimeType': 'image/png'})
        self.textures.append({'source': len(self.images) - 1})
        return len(self.textures) - 1

    def mesh(self, mesh, material):
        attributes = {'POSITION': self.accessor(mesh.positions, 5126, 'VEC3', 34962, True),
                      'NORMAL': self.accessor(mesh.normals, 5126, 'VEC3', 34962),
                      'TEXCOORD_0': self.accessor(mesh.uvs, 5126, 'VEC2', 34962)}
        indices = self.accessor(mesh.indices, 5123 if len(mesh.positions) < 65536 else 5125, 'SCALAR', 34963)
        return {'attributes': attributes, 'indices': indices, 'material': material}

    def save(self, path, primitives, name):
        document = {'asset': {'version': '2.0', 'generator': 'Tools/make_sample_models.py'},
                    'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': [{'mesh': 0, 'name': name}],
                    'meshes': [{'primitives': primitives}], 'materials': self.materials,
                    'buffers': [{'byteLength': len(self.binary)}], 'bufferViews': self.views, 'accessors': self.accessors}
        if self.images:
            document['images'] = self.images
            document['textures'] = self.textures
        if any('extensions' in m for m in self.materials):
            document['extensionsUsed'] = ['KHR_materials_emissive_strength']
        text = json.dumps(document, separators=(',', ':')).encode()
        text += b' ' * (-len(text) % 4)
        binary = bytes(self.binary) + b'\0' * (-len(self.binary) % 4)
        out = struct.pack('<III', 0x46546C67, 2, 12 + 8 + len(text) + 8 + len(binary))
        out += struct.pack('<II', len(text), 0x4E4F534A) + text + struct.pack('<II', len(binary), 0x004E4942) + binary
        with open(path, 'wb') as f:
            f.write(out)
        print('wrote', os.path.normpath(path), len(out), 'bytes')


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
    g.materials.append({'name': 'copper', 'pbrMetallicRoughness': {'baseColorFactor': [0.95, 0.52, 0.36, 1.0], 'metallicFactor': 1.0, 'roughnessFactor': 0.28}})
    g.materials.append({'name': 'steel', 'pbrMetallicRoughness': {'baseColorFactor': [0.62, 0.64, 0.68, 1.0], 'metallicFactor': 1.0, 'roughnessFactor': 0.5}})
    pipe, flanges = Mesh(), Mesh()
    pipe.cylinder_x(-0.5, 0.5, 0.16, 0.5, 0.0, caps=False)
    flanges.cylinder_x(-0.5, -0.4, 0.25, 0.5, 0.0)
    flanges.cylinder_x(0.4, 0.5, 0.25, 0.5, 0.0)
    flanges.cylinder_x(-0.06, 0.06, 0.2, 0.5, 0.0)
    g.save(os.path.join(OUT, 'copper_pipe.glb'), [g.mesh(pipe, 0), g.mesh(flanges, 1)], 'copper_pipe')


def make_lamp():
    g = Glb()
    g.materials.append({'name': 'iron', 'pbrMetallicRoughness': {'baseColorFactor': [0.12, 0.12, 0.13, 1.0], 'metallicFactor': 0.9, 'roughnessFactor': 0.45}})
    g.materials.append({'name': 'glow', 'pbrMetallicRoughness': {'baseColorFactor': [1.0, 0.85, 0.55, 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.2},
                        'emissiveFactor': [1.0, 0.78, 0.4], 'extensions': {'KHR_materials_emissive_strength': {'emissiveStrength': 1.6}}})
    stand, bulb = Mesh(), Mesh()
    stand.cylinder_y(0.0, 0.08, 0.28)
    stand.cylinder_y(0.08, 1.0, 0.04)
    stand.cylinder_y(1.0, 1.06, 0.2, segments=24)
    bulb.sphere((0.0, 1.22, 0.0), 0.17)
    g.save(os.path.join(OUT, 'lamp.glb'), [g.mesh(stand, 0), g.mesh(bulb, 1)], 'lamp')


# ---- The factory samples: a belt, a miner, a chest and the ore chunk the miner makes. The ports are on the ends along X (the belt's from -0.5 to 0.5),
# 0.3 above the origin, which is where models.ini says they are (see MachineSpec in Game/Src). ----

def belt_color(x, y):
    """Dark rubber with amber chevrons that point along +x, the way items go."""
    size = 64
    u, v = x / size, y / size
    t = (u * 2.0) % 1.0
    line = 0.72 - 0.9 * abs(v - 0.5)
    if abs(t - line) < 0.07 and 0.1 < v < 0.9:
        return (230, 175, 30, 255)
    if v < 0.07 or v > 0.93:
        return (30, 30, 34, 255)
    n = noise(x, y, 11) * 8
    return (int(24 + n), int(24 + n), int(27 + n), 255)


def make_belt():
    g = Glb()
    image = g.image(png(64, belt_color))
    g.materials.append({'name': 'steel', 'pbrMetallicRoughness': {'baseColorFactor': [0.55, 0.57, 0.6, 1.0], 'metallicFactor': 0.9, 'roughnessFactor': 0.45}})
    g.materials.append({'name': 'rubber', 'pbrMetallicRoughness': {'baseColorTexture': {'index': image}, 'metallicFactor': 0.0, 'roughnessFactor': 0.85}})
    frame, surface = Mesh(), Mesh()
    frame.box((-0.5, 0.0, -0.4), (0.5, 0.22, 0.4))
    frame.box((-0.5, 0.22, -0.4), (0.5, 0.34, -0.33))
    frame.box((-0.5, 0.22, 0.33), (0.5, 0.34, 0.4))
    surface.box((-0.5, 0.22, -0.33), (0.5, 0.30, 0.33))
    g.save(os.path.join(OUT, 'belt.glb'), [g.mesh(frame, 0), g.mesh(surface, 1)], 'belt')


def make_miner():
    g = Glb()
    g.materials.append({'name': 'iron', 'pbrMetallicRoughness': {'baseColorFactor': [0.16, 0.17, 0.19, 1.0], 'metallicFactor': 0.85, 'roughnessFactor': 0.5}})
    g.materials.append({'name': 'paint', 'pbrMetallicRoughness': {'baseColorFactor': [0.9, 0.42, 0.08, 1.0], 'metallicFactor': 0.3, 'roughnessFactor': 0.45}})
    g.materials.append({'name': 'steel', 'pbrMetallicRoughness': {'baseColorFactor': [0.7, 0.72, 0.75, 1.0], 'metallicFactor': 1.0, 'roughnessFactor': 0.3}})
    base, body, steel = Mesh(), Mesh(), Mesh()
    base.box((-0.5, 0.0, -0.5), (0.5, 0.45, 0.5))
    body.cylinder_y(0.45, 0.9, 0.3)
    body.box((0.25, 0.22, -0.2), (0.5, 0.38, 0.2))  # the spout the items come out of, on the +X side
    steel.cylinder_y(0.9, 1.15, 0.11, segments=24)
    g.save(os.path.join(OUT, 'miner.glb'), [g.mesh(base, 0), g.mesh(body, 1), g.mesh(steel, 2)], 'miner')


def make_chest(name='chest', body=(0.25, 0.32, 0.42), lid_color=(0.18, 0.22, 0.3), spout=False):
    g = Glb()
    g.materials.append({'name': 'body', 'pbrMetallicRoughness': {'baseColorFactor': [body[0], body[1], body[2], 1.0], 'metallicFactor': 0.7, 'roughnessFactor': 0.5}})
    g.materials.append({'name': 'lid', 'pbrMetallicRoughness': {'baseColorFactor': [lid_color[0], lid_color[1], lid_color[2], 1.0], 'metallicFactor': 0.7, 'roughnessFactor': 0.4}})
    g.materials.append({'name': 'brass', 'pbrMetallicRoughness': {'baseColorFactor': [0.85, 0.65, 0.25, 1.0], 'metallicFactor': 1.0, 'roughnessFactor': 0.35}})
    g.materials.append({'name': 'slot', 'pbrMetallicRoughness': {'baseColorFactor': [0.02, 0.02, 0.02, 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.9}})
    body, lid, brass, slot = Mesh(), Mesh(), Mesh(), Mesh()
    body.box((-0.5, 0.0, -0.4), (0.5, 0.55, 0.4))
    lid.box((-0.5, 0.55, -0.4), (0.5, 0.68, 0.4))
    for x in (-0.36, 0.24):
        brass.box((x, 0.0, -0.41), (x + 0.12, 0.68, 0.41))
    slot.box((-0.5, 0.2, -0.18), (-0.485, 0.4, 0.18))  # where the belt comes in, on the -X side
    if spout:
        slot.box((0.485, 0.2, -0.18), (0.5, 0.4, 0.18))  # where it puts things out, on the +X side
        brass.box((0.46, 0.42, -0.2), (0.5, 0.47, 0.2))
    g.save(os.path.join(OUT, name + '.glb'), [g.mesh(body, 0), g.mesh(lid, 1), g.mesh(brass, 2), g.mesh(slot, 3)], name)


def make_ore(name='ore_chunk', color=(0.52, 0.34, 0.26), metallic=0.35, seed=21):
    g = Glb()
    g.materials.append({'name': 'ore', 'pbrMetallicRoughness': {'baseColorFactor': [color[0], color[1], color[2], 1.0], 'metallicFactor': metallic, 'roughnessFactor': 0.55}})
    rock = Mesh()
    rock.sphere((0.0, 0.0, 0.0), 0.11, rings=6, segments=9)
    # Lumpy, a little flat, and standing on its origin.
    for i, (px, py, pz) in enumerate(rock.positions):
        ring, seg = divmod(i, 10)
        lump = 1.0 if ring in (0, 6) else 0.82 + 0.36 * noise(ring, seg % 9, seed)
        rock.positions[i] = (px * lump, 0.09 + py * 0.8 * lump, pz * lump)
    g.save(os.path.join(OUT, name + '.glb'), [g.mesh(rock, 0)], name)


# ---- Belts that turn, split and merge, a smelter, and the ingot it makes. A belt that turns or joins is a block by a block, with its ports in the middle of
# its sides; the smelter's are at the back (where the ore comes in) and the front. In glTF's axes the model's left is -Z. ----

STEEL = {'name': 'steel', 'pbrMetallicRoughness': {'baseColorFactor': [0.55, 0.57, 0.6, 1.0], 'metallicFactor': 0.9, 'roughnessFactor': 0.45}}
RUBBER = {'name': 'rubber', 'pbrMetallicRoughness': {'baseColorFactor': [0.1, 0.1, 0.11, 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.85}}


def accent(color):
    return {'name': 'accent', 'pbrMetallicRoughness': {'baseColorFactor': color, 'metallicFactor': 0.5, 'roughnessFactor': 0.4}}


def make_turn(left, name):
    """A belt that comes in at the back and goes out at the left or the right. `o` is how far toward the side it turns to."""
    g = Glb()
    image = g.image(png(64, belt_color))
    g.materials.append(STEEL)
    g.materials.append({'name': 'rubber', 'pbrMetallicRoughness': {'baseColorTexture': {'index': image}, 'metallicFactor': 0.0, 'roughnessFactor': 0.85}})
    k = -1 if left else 1

    def z(a, b):
        return tuple(sorted((k * a, k * b)))

    frame, surface = Mesh(), Mesh()
    frame.box((-0.5, 0.0, -0.5), (0.5, 0.22, 0.5))  # (a whole block, so that the ports are in the middle of its sides)
    for (xa, xb), (oa, ob) in (((-0.5, 0.4), (-0.4, -0.33)),   # the rail on the outside of the way in
                               ((0.33, 0.4), (-0.4, 0.5)),     # the rail on the outside of the way out
                               ((-0.5, -0.33), (0.33, 0.4)),   # and the two on the inside of the turn
                               ((-0.4, -0.33), (0.33, 0.5))):
        z0, z1 = z(oa, ob)
        frame.box((xa, 0.22, z0), (xb, 0.34, z1))
    z0, z1 = z(-0.33, 0.33)
    surface.box((-0.5, 0.22, z0), (0.33, 0.30, z1), top=False)
    surface.top(-0.5, 0.33, z0, z1, 0.30, lambda x, zz: (x + 0.5, (zz + 0.33) / 0.66))
    z0, z1 = z(0.33, 0.5)
    surface.box((-0.33, 0.22, z0), (0.33, 0.30, z1), top=False)
    surface.top(-0.33, 0.33, z0, z1, 0.30, lambda x, zz: (0.5 + k * zz, (x + 0.33) / 0.66))
    g.save(os.path.join(OUT, name + '.glb'), [g.mesh(frame, 0), g.mesh(surface, 1)], name)


def make_junction(name, color):
    """A block where belts meet: it comes in and goes out on all four sides (which of them do is for models.ini to say); the middle is colored."""
    g = Glb()
    g.materials += [STEEL, RUBBER, accent(color)]
    plate, arms, posts, middle = Mesh(), Mesh(), Mesh(), Mesh()
    plate.box((-0.5, 0.0, -0.5), (0.5, 0.2, 0.5))
    arms.box((-0.5, 0.2, -0.33), (0.5, 0.28, 0.33))
    arms.box((-0.33, 0.2, -0.5), (0.33, 0.28, 0.5))
    for x in (-0.5, 0.33):
        for zz in (-0.5, 0.33):
            posts.box((x, 0.2, zz), (x + 0.17, 0.34, zz + 0.17))
    middle.box((-0.15, 0.28, -0.15), (0.15, 0.35, 0.15))
    g.save(os.path.join(OUT, name + '.glb'), [g.mesh(plate, 0), g.mesh(arms, 1), g.mesh(posts, 0), g.mesh(middle, 2)], name)


def make_smelter(name='smelter', brick=(0.36, 0.17, 0.13)):
    g = Glb()
    g.materials.append(STEEL)
    g.materials.append({'name': 'brick', 'pbrMetallicRoughness': {'baseColorFactor': [brick[0], brick[1], brick[2], 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.9}})
    g.materials.append({'name': 'dark', 'pbrMetallicRoughness': {'baseColorFactor': [0.02, 0.02, 0.02, 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.9}})
    g.materials.append({'name': 'fire', 'pbrMetallicRoughness': {'baseColorFactor': [1.0, 0.55, 0.15, 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.3},
                        'emissiveFactor': [1.0, 0.45, 0.1], 'extensions': {'KHR_materials_emissive_strength': {'emissiveStrength': 2.5}}})
    steel, brick, dark, fire = Mesh(), Mesh(), Mesh(), Mesh()
    steel.box((-0.5, 0.0, -0.5), (0.5, 0.12, 0.5))
    steel.box((-0.5, 0.8, -0.5), (0.5, 0.88, 0.5))
    steel.cylinder_y(0.88, 1.35, 0.13, segments=24)
    steel.cylinder_y(1.3, 1.4, 0.18, segments=24)
    brick.box((-0.46, 0.12, -0.46), (0.46, 0.8, 0.46))
    dark.box((0.455, 0.14, -0.26), (0.47, 0.56, 0.26))  # the mouth, on the +X side where it comes out
    dark.box((-0.5, 0.2, -0.18), (-0.485, 0.4, 0.18))   # and the slot the ore goes in at, on the -X side
    fire.box((0.47, 0.18, -0.2), (0.48, 0.5, 0.2))
    g.save(os.path.join(OUT, name + '.glb'), [g.mesh(steel, 0), g.mesh(brick, 1), g.mesh(dark, 2), g.mesh(fire, 3)], name)


def make_ingot(name='ingot', color=(0.86, 0.82, 0.74)):
    g = Glb()
    g.materials.append({'name': 'metal', 'pbrMetallicRoughness': {'baseColorFactor': [color[0], color[1], color[2], 1.0], 'metallicFactor': 1.0, 'roughnessFactor': 0.3}})
    bar = Mesh()
    # A bar a little narrower at the top than at the bottom, along X, standing on its origin.
    x0, x1, h, wide, narrow = -0.1, 0.1, 0.06, 0.06, 0.04
    slope = (0.0, wide - narrow, h)
    length = math.hypot(slope[1], slope[2])
    bar.quad([(x0, h, narrow), (x1, h, narrow), (x1, h, -narrow), (x0, h, -narrow)], (0, 1, 0))
    bar.quad([(x0, 0, -wide), (x1, 0, -wide), (x1, 0, wide), (x0, 0, wide)], (0, -1, 0))
    bar.quad([(x0, 0, wide), (x1, 0, wide), (x1, h, narrow), (x0, h, narrow)], (0, slope[1] / length, slope[2] / length))
    bar.quad([(x1, 0, -wide), (x0, 0, -wide), (x0, h, -narrow), (x1, h, -narrow)], (0, slope[1] / length, -slope[2] / length))
    bar.quad([(x1, 0, wide), (x1, 0, -wide), (x1, h, -narrow), (x1, h, narrow)], (1, 0, 0))
    bar.quad([(x0, 0, -wide), (x0, 0, wide), (x0, h, narrow), (x0, h, -narrow)], (-1, 0, 0))
    g.save(os.path.join(OUT, name + '.glb'), [g.mesh(bar, 0)], name)


# ---- A second chain: a press makes gears out of ingots, a wire drawer makes wire out of copper ingots, and an assembler makes circuits out of both (a gear in at its
# back, wire in at its right: the two inputs take only their own item, see `takes_back` in models.ini). ----

def make_gear():
    g = Glb()
    g.materials.append({'name': 'steel', 'pbrMetallicRoughness': {'baseColorFactor': [0.62, 0.64, 0.68, 1.0], 'metallicFactor': 1.0, 'roughnessFactor': 0.35}})
    cog = Mesh()
    cog.cylinder_y(0.0, 0.04, 0.095, segments=10)  # (ten sides: it reads as teeth at this size)
    cog.cylinder_y(0.04, 0.065, 0.035, segments=12)
    g.save(os.path.join(OUT, 'gear.glb'), [g.mesh(cog, 0)], 'gear')


def make_wire():
    g = Glb()
    g.materials.append({'name': 'copper', 'pbrMetallicRoughness': {'baseColorFactor': [0.95, 0.52, 0.36, 1.0], 'metallicFactor': 1.0, 'roughnessFactor': 0.3}})
    g.materials.append({'name': 'reel', 'pbrMetallicRoughness': {'baseColorFactor': [0.2, 0.2, 0.22, 1.0], 'metallicFactor': 0.2, 'roughnessFactor': 0.7}})
    coil, reel = Mesh(), Mesh()
    coil.cylinder_y(0.012, 0.062, 0.05, segments=20)
    reel.cylinder_y(0.0, 0.012, 0.075, segments=20)
    reel.cylinder_y(0.062, 0.074, 0.075, segments=20)
    g.save(os.path.join(OUT, 'wire.glb'), [g.mesh(coil, 0), g.mesh(reel, 1)], 'wire')


def make_circuit():
    g = Glb()
    g.materials.append({'name': 'board', 'pbrMetallicRoughness': {'baseColorFactor': [0.04, 0.34, 0.16, 1.0], 'metallicFactor': 0.1, 'roughnessFactor': 0.6}})
    g.materials.append({'name': 'chip', 'pbrMetallicRoughness': {'baseColorFactor': [0.03, 0.03, 0.035, 1.0], 'metallicFactor': 0.3, 'roughnessFactor': 0.4}})
    g.materials.append({'name': 'gold', 'pbrMetallicRoughness': {'baseColorFactor': [0.95, 0.75, 0.25, 1.0], 'metallicFactor': 1.0, 'roughnessFactor': 0.3}})
    board, chip, gold = Mesh(), Mesh(), Mesh()
    board.box((-0.1, 0.0, -0.07), (0.1, 0.014, 0.07))
    chip.box((-0.045, 0.014, -0.03), (0.02, 0.03, 0.03))
    chip.box((0.045, 0.014, -0.045), (0.08, 0.024, -0.015))
    for z in (-0.05, -0.025, 0.0, 0.025, 0.05):
        gold.box((-0.095, 0.014, z - 0.004), (-0.05, 0.016, z + 0.004))
    g.save(os.path.join(OUT, 'circuit.glb'), [g.mesh(board, 0), g.mesh(chip, 1), g.mesh(gold, 2)], 'circuit')


def make_machine(name, body, accent, top):
    """A block-sized machine with a slot at the back and at the front (its ports) and something on top that says what it does."""
    g = Glb()
    g.materials.append(STEEL)
    g.materials.append({'name': 'body', 'pbrMetallicRoughness': {'baseColorFactor': [body[0], body[1], body[2], 1.0], 'metallicFactor': 0.4, 'roughnessFactor': 0.5}})
    g.materials.append({'name': 'accent', 'pbrMetallicRoughness': {'baseColorFactor': [accent[0], accent[1], accent[2], 1.0], 'metallicFactor': 0.8, 'roughnessFactor': 0.3}})
    g.materials.append({'name': 'dark', 'pbrMetallicRoughness': {'baseColorFactor': [0.02, 0.02, 0.02, 1.0], 'metallicFactor': 0.0, 'roughnessFactor': 0.9}})
    steel, shell, trim, dark = Mesh(), Mesh(), Mesh(), Mesh()
    steel.box((-0.5, 0.0, -0.5), (0.5, 0.12, 0.5))
    shell.box((-0.46, 0.12, -0.46), (0.46, 0.7, 0.46))
    dark.box((-0.5, 0.2, -0.18), (-0.485, 0.4, 0.18))  # where the items come in, on the -X side
    dark.box((0.485, 0.2, -0.18), (0.5, 0.4, 0.18))    # where they go out, on the +X side
    if top == 'piston':
        steel.cylinder_y(0.7, 1.0, 0.09, segments=20)
        trim.cylinder_y(1.0, 1.12, 0.22, segments=24)
    elif top == 'spool':
        trim.cylinder_y(0.7, 0.76, 0.32, segments=28)
        trim.cylinder_y(0.76, 0.98, 0.2, segments=28)
        trim.cylinder_y(0.98, 1.04, 0.32, segments=28)
    else:  # an arm: a column and a beam over the middle
        trim.box((-0.38, 0.7, -0.1), (-0.22, 1.1, 0.1))
        trim.box((-0.38, 0.96, -0.1), (0.2, 1.1, 0.1))
        steel.box((0.12, 0.8, -0.06), (0.2, 0.96, 0.06))
    g.save(os.path.join(OUT, name + '.glb'), [g.mesh(steel, 0), g.mesh(shell, 1), g.mesh(trim, 2), g.mesh(dark, 3)], name)


if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    make_crate()
    make_pipe()
    make_lamp()
    make_belt()
    make_miner()
    make_chest()
    make_ore()
    make_turn(True, 'belt_left')
    make_turn(False, 'belt_right')
    make_junction('splitter', [0.2, 0.45, 0.85, 1.0])
    make_junction('merger', [0.9, 0.62, 0.12, 1.0])
    make_smelter()
    make_ingot()
    # The other ores of the ground: copper (smelted into copper ingots in its own smelter) and coal (a thing to collect, for now).
    make_ore('copper_chunk', (0.80, 0.42, 0.25), 0.8, 22)
    make_ore('coal_chunk', (0.07, 0.07, 0.08), 0.1, 23)
    make_ingot('copper_ingot', (0.95, 0.52, 0.36))
    make_smelter('copper_smelter', (0.30, 0.20, 0.14))
    # A chest that puts out what it holds (a slot on its +X end: its output).
    make_chest('unloader', (0.16, 0.38, 0.34), (0.1, 0.26, 0.24), spout=True)
    make_gear()
    make_wire()
    make_circuit()
    make_machine('press', (0.3, 0.33, 0.38), (0.75, 0.78, 0.82), 'piston')
    make_machine('wire_drawer', (0.42, 0.26, 0.16), (0.95, 0.52, 0.36), 'spool')
    make_machine('assembler', (0.12, 0.3, 0.5), (0.95, 0.75, 0.25), 'arm')
    sys.exit(0)
