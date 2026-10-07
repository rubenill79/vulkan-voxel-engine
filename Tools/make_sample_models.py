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

    def box(self, lo, hi):
        (x0, y0, z0), (x1, y1, z1) = lo, hi
        self.quad([(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)], (0, 0, 1))
        self.quad([(x1, y0, z0), (x0, y0, z0), (x0, y1, z0), (x1, y1, z0)], (0, 0, -1))
        self.quad([(x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1)], (1, 0, 0))
        self.quad([(x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0)], (-1, 0, 0))
        self.quad([(x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0)], (0, 1, 0))
        self.quad([(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)], (0, -1, 0))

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
                        'emissiveFactor': [1.0, 0.78, 0.4], 'extensions': {'KHR_materials_emissive_strength': {'emissiveStrength': 4.0}}})
    stand, bulb = Mesh(), Mesh()
    stand.cylinder_y(0.0, 0.08, 0.28)
    stand.cylinder_y(0.08, 1.0, 0.04)
    stand.cylinder_y(1.0, 1.06, 0.2, segments=24)
    bulb.sphere((0.0, 1.22, 0.0), 0.17)
    g.save(os.path.join(OUT, 'lamp.glb'), [g.mesh(stand, 0), g.mesh(bulb, 1)], 'lamp')


if __name__ == '__main__':
    os.makedirs(OUT, exist_ok=True)
    make_crate()
    make_pipe()
    make_lamp()
    sys.exit(0)
