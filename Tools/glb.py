"""Triangles and the .glb file, for the sample models (used by make_sample_models.py and factory_models.py).

The axes are glTF's own: Y up, the front toward +Z. (In the game a model's +X stays +X, glTF's -Z is the game's +Y, which is a block's left side.)
"""
import json
import math
import os
import struct


def _normalize(v):
    length = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    return (v[0] / length, v[1] / length, v[2] / length)


# For each direction a face looks in, the way the picture's right (u) and its down (v) go over the surface, so that a normal map (+X right, +Y up the picture) keeps its
# meaning on every face: up the picture is normal x u direction.
_FACE_AXES = {
    (0, 0, 1): ((1, 0, 0), (0, -1, 0)),
    (0, 0, -1): ((-1, 0, 0), (0, -1, 0)),
    (1, 0, 0): ((0, 0, -1), (0, -1, 0)),
    (-1, 0, 0): ((0, 0, 1), (0, -1, 0)),
    (0, 1, 0): ((1, 0, 0), (0, 0, 1)),
    (0, -1, 0): ((1, 0, 0), (0, 0, -1)),
}


def _dominant_axis(normal):
    ax, ay, az = abs(normal[0]), abs(normal[1]), abs(normal[2])
    if az >= ax and az >= ay:
        return (0, 0, 1 if normal[2] > 0 else -1)
    if ax >= ay:
        return (1 if normal[0] > 0 else -1, 0, 0)
    return (0, 1 if normal[1] > 0 else -1, 0)


class Mesh:
    def __init__(self):
        self.positions, self.normals, self.uvs, self.indices = [], [], [], []

    # ---- Moving a mesh about ----

    def append(self, other):
        """Puts the triangles of another mesh in this one."""
        base = len(self.positions)
        self.positions += other.positions
        self.normals += other.normals
        self.uvs += other.uvs
        self.indices += [i + base for i in other.indices]

    def transformed(self, rotation=None, translation=(0.0, 0.0, 0.0)):
        """A copy turned by a 3 x 3 matrix (rows of three numbers; it has to be a rotation, so that the normals turn the same way) and then moved."""
        copy = Mesh()
        r = rotation or ((1, 0, 0), (0, 1, 0), (0, 0, 1))

        def turn(v):
            return tuple(r[i][0] * v[0] + r[i][1] * v[1] + r[i][2] * v[2] for i in range(3))

        copy.positions = [tuple(a + b for a, b in zip(turn(p), translation)) for p in self.positions]
        copy.normals = [turn(n) for n in self.normals]
        copy.uvs = list(self.uvs)
        copy.indices = list(self.indices)
        return copy

    def shift(self, dx, dy, dz):
        """Moves the mesh in place."""
        self.positions = [(p[0] + dx, p[1] + dy, p[2] + dz) for p in self.positions]

    def profile_z(self, points, z0, z1, uv_scale=None):
        """A polygon in the x, y plane (x right, y up, round the shape in order) pulled along z from z0 to z1: a wedge, a ramp."""
        pulled = Mesh()
        pulled.prism([(x, -y) for x, y in points], z0, z1, uv_scale=uv_scale)
        # (prism pulls a polygon of the x, z plane up y: turn a quarter about X, which takes (x, y, z) to (x, -z, y), to have the polygon in x, y and the pull along z.)
        self.append(pulled.transformed(((1, 0, 0), (0, 0, -1), (0, 1, 0))))

    # ---- The basic pieces ----

    def quad(self, corners, normal, uvs=((0, 1), (1, 1), (1, 0), (0, 0))):
        base = len(self.positions)
        for c, uv in zip(corners, uvs):
            self.positions.append(c)
            self.normals.append(normal)
            self.uvs.append(uv)
        self.indices += [base, base + 1, base + 2, base, base + 2, base + 3]

    def _projected(self, point, normal, scale, offset, axes=None):
        """The texture coordinates of a point on a surface that looks along `normal`, `scale` units to a picture, as the box has them."""
        u_dir, v_dir = axes if axes else _FACE_AXES[_dominant_axis(normal)]
        return ((point[0] * u_dir[0] + point[1] * u_dir[1] + point[2] * u_dir[2]) / scale + offset[0],
                (point[0] * v_dir[0] + point[1] * v_dir[1] + point[2] * v_dir[2]) / scale + offset[1])

    def _polygon(self, points, normal, uv_scale, uv_offset, axes=None):
        """A flat polygon (counter-clockwise seen from outside, or the other way: the normal says) as a fan of triangles, with texture coordinates from the surface."""
        base = len(self.positions)
        # Turn it round if it is the wrong way: the triangle's own normal has to agree with the normal given.
        a, b, c = points[0], points[1], points[2]
        e1 = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
        e2 = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
        cross = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        if cross[0] * normal[0] + cross[1] * normal[1] + cross[2] * normal[2] < 0:
            points = [points[0]] + list(reversed(points[1:]))  # (the first point stays: it is the middle of a fan)
        for p in points:
            self.positions.append(p)
            self.normals.append(normal)
            self.uvs.append(self._projected(p, normal, uv_scale, uv_offset, axes) if uv_scale else (0.0, 0.0))
        for i in range(1, len(points) - 1):
            self.indices += [base, base + i, base + i + 1]

    def box(self, lo, hi, top=True, uv_scale=None, uv_offset=(0.0, 0.0), top_axes=None):
        """A box. With uv_scale the texture coordinates follow the surface (that many units to a picture), so that a repeating surface has the same size on every
        face; without, each face has the whole picture. top_axes is (u direction, v direction) to turn the picture on the top face."""
        (x0, y0, z0), (x1, y1, z1) = lo, hi
        faces = [
            ([(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)], (0, 0, 1)),
            ([(x1, y0, z0), (x0, y0, z0), (x0, y1, z0), (x1, y1, z0)], (0, 0, -1)),
            ([(x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1)], (1, 0, 0)),
            ([(x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0)], (-1, 0, 0)),
            ([(x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0)], (0, 1, 0)),
            ([(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)], (0, -1, 0)),
        ]
        for corners, normal in faces:
            if normal == (0, 1, 0) and not top:
                continue
            if uv_scale:
                axes = top_axes if normal == (0, 1, 0) else None
                self.quad(corners, normal, [self._projected(c, normal, uv_scale, uv_offset, axes) for c in corners])
            else:
                self.quad(corners, normal)

    def top(self, x0, x1, z0, z1, y, uv):
        """A face looking up (for a box made without its top), its texture coordinates uv(x, z) at each corner."""
        corners = [(x0, y, z1), (x1, y, z1), (x1, y, z0), (x0, y, z0)]
        self.quad(corners, (0, 1, 0), [uv(c[0], c[2]) for c in corners])

    def bevel_box(self, lo, hi, r, top=True, uv_scale=None, uv_offset=(0.0, 0.0), top_axes=None):
        """A box whose edges and corners are cut off flat, r wide: the light catches them, which is what makes a hard thing look hard."""
        (x0, y0, z0), (x1, y1, z1) = lo, hi
        r = min(r, (x1 - x0) / 2 - 1e-4, (y1 - y0) / 2 - 1e-4, (z1 - z0) / 2 - 1e-4)
        lows = (x0 + r, y0 + r, z0 + r)
        highs = (x1 - r, y1 - r, z1 - r)

        outer = ((x0, x1), (y0, y1), (z0, z1))

        def emit(points, normal):
            if not top and normal == (0, 1, 0):
                return
            self._polygon(points, normal, uv_scale, uv_offset, top_axes if normal == (0, 1, 0) else None)

        # The six faces, each inset by r on its four sides.
        for axis in range(3):
            for sign in (-1, 1):
                signs = [0, 0, 0]
                signs[axis] = sign
                other = [i for i in range(3) if i != axis]
                pts = []
                for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    p = [0.0, 0.0, 0.0]
                    p[axis] = outer[axis][1] if sign > 0 else outer[axis][0]
                    p[other[0]] = highs[other[0]] if a > 0 else lows[other[0]]
                    p[other[1]] = highs[other[1]] if b > 0 else lows[other[1]]
                    pts.append(tuple(p))
                normal = [0, 0, 0]
                normal[axis] = sign
                emit(pts, tuple(normal))
        # The twelve edges: a strip between two faces, facing between them.
        for axis_a, axis_b in ((0, 1), (0, 2), (1, 2)):
            axis_c = 3 - axis_a - axis_b
            for sa in (-1, 1):
                for sb in (-1, 1):
                    pts = []
                    for c_end in (-1, 1):
                        for face_axis, face_sign in ((axis_a, sa), (axis_b, sb)):
                            p = [0.0, 0.0, 0.0]
                            # On the face of axis `face_axis`, r in from the other face.
                            p[face_axis] = outer[face_axis][1] if face_sign > 0 else outer[face_axis][0]
                            other_axis = axis_b if face_axis == axis_a else axis_a
                            other_sign = sb if face_axis == axis_a else sa
                            p[other_axis] = highs[other_axis] if other_sign > 0 else lows[other_axis]
                            p[axis_c] = highs[axis_c] if c_end > 0 else lows[axis_c]
                            pts.append(tuple(p))
                    # pts: (a-face, b-face) at one end then the other: order them round the strip.
                    quad = [pts[0], pts[1], pts[3], pts[2]]
                    normal = [0.0, 0.0, 0.0]
                    normal[axis_a] = float(sa)
                    normal[axis_b] = float(sb)
                    emit(quad, _normalize(normal))
        # The eight corners: a triangle between three faces.
        for sx in (-1, 1):
            for sy in (-1, 1):
                for sz in (-1, 1):
                    pts = []
                    for axis in range(3):
                        p = [highs[i] if (i != axis and (sx, sy, sz)[i] > 0) else lows[i] if i != axis else 0.0 for i in range(3)]
                        p[axis] = outer[axis][1] if (sx, sy, sz)[axis] > 0 else outer[axis][0]
                        pts.append(tuple(p))
                    emit(pts, _normalize((sx, sy, sz)))

    def prism(self, points, y0, y1, uv_scale=None, smooth=False):
        """A polygon (x, z points, round the star in order) pulled up from y0 to y1: flat sides, flat top and bottom (a gear, a tooth)."""
        n = len(points)
        center = (sum(p[0] for p in points) / n, sum(p[1] for p in points) / n)
        # Which way round the points go (in the x, z plane: x right, z up) says which side of each edge is outside.
        area = sum(points[i][0] * points[(i + 1) % n][1] - points[(i + 1) % n][0] * points[i][1] for i in range(n))
        for i in range(n):
            a, b = points[i], points[(i + 1) % n]
            edge = (b[0] - a[0], b[1] - a[1])
            normal = _normalize((edge[1], 0.0, -edge[0]))
            if area < 0:
                normal = (-normal[0], 0.0, -normal[2])
            self._polygon([(a[0], y0, a[1]), (b[0], y0, b[1]), (b[0], y1, b[1]), (a[0], y1, a[1])], normal, uv_scale, (0.0, 0.0))
        for y, sign in ((y1, 1), (y0, -1)):
            # (A fan from the middle: the star of a gear is not convex, a fan from one of its points would cover what is not there.)
            ring = [(p[0], y, p[1]) for p in points]
            self._polygon([(center[0], y, center[1])] + ring + [ring[0]], (0.0, float(sign), 0.0), uv_scale, (0.0, 0.0))

    def cylinder_x(self, x0, x1, radius, center_y, center_z, segments=32, caps=True):
        """A cylinder along X from x0 to x1, with smooth sides."""
        base = len(self.positions)
        for i in range(segments + 1):
            angle = 2 * math.pi * i / segments
            ny, nz = math.cos(angle), math.sin(angle)
            for x in (x0, x1):
                self.positions.append((x, center_y + radius * ny, center_z + radius * nz))
                self.normals.append((0, ny, nz))
                self.uvs.append((i / segments * 2 * math.pi * radius, x - x0))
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

    def cylinder_y(self, y0, y1, radius, segments=32, center=(0.0, 0.0), top_radius=None, caps=True, uv_scale=1.0):
        """A cylinder (or a cone cut off, with top_radius) standing on y0 at center = (x, z); the picture goes round it and up it, uv_scale units to a picture."""
        top_radius = radius if top_radius is None else top_radius
        base = len(self.positions)
        slope = (radius - top_radius) / max(y1 - y0, 1e-6)
        for i in range(segments + 1):
            angle = 2 * math.pi * i / segments
            nx, nz = math.cos(angle), math.sin(angle)
            normal = _normalize((nx, slope, nz))
            for y, rad in ((y0, radius), (y1, top_radius)):
                self.positions.append((center[0] + rad * nx, y, center[1] + rad * nz))
                self.normals.append(normal)
                self.uvs.append((i / segments * 2 * math.pi * radius / uv_scale, (y - y0) / uv_scale))
        for i in range(segments):
            a, b, c, d = base + 2 * i, base + 2 * i + 1, base + 2 * i + 2, base + 2 * i + 3
            self.indices += [a, b, c, b, d, c]
        if not caps:
            return
        for y, rad, sign in ((y0, radius, -1), (y1, top_radius, 1)):
            if rad <= 0:
                continue
            middle = len(self.positions)
            self.positions.append((center[0], y, center[1]))
            self.normals.append((0, sign, 0))
            self.uvs.append((center[0] / uv_scale, center[1] / uv_scale))
            for i in range(segments + 1):
                angle = 2 * math.pi * i / segments
                self.positions.append((center[0] + rad * math.cos(angle), y, center[1] + rad * math.sin(angle)))
                self.normals.append((0, sign, 0))
                self.uvs.append(((center[0] + rad * math.cos(angle)) / uv_scale, (center[1] + rad * math.sin(angle)) / uv_scale))
            for i in range(segments):
                if sign > 0:
                    self.indices += [middle, middle + 2 + i, middle + 1 + i]
                else:
                    self.indices += [middle, middle + 1 + i, middle + 2 + i]

    def sphere(self, center, radius, rings=16, segments=32, uv_repeat=1.0):
        base = len(self.positions)
        for r in range(rings + 1):
            theta = math.pi * r / rings
            for s in range(segments + 1):
                phi = 2 * math.pi * s / segments
                n = (math.sin(theta) * math.cos(phi), math.cos(theta), math.sin(theta) * math.sin(phi))
                self.positions.append((center[0] + radius * n[0], center[1] + radius * n[1], center[2] + radius * n[2]))
                self.normals.append(n)
                self.uvs.append((s / segments * uv_repeat, r / rings * uv_repeat))
        for r in range(rings):
            for s in range(segments):
                a = base + r * (segments + 1) + s
                b = a + segments + 1
                self.indices += [a, a + 1, b, a + 1, b + 1, b]


class Glb:
    def __init__(self):
        self.binary = bytearray()
        self.views, self.accessors, self.images, self.textures, self.materials, self.meshes = [], [], [], [], [], []
        self.surfaces = {}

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

    def surface(self, surface, **extra):
        """The material of a Surface (see surfaces.py): its four pictures are put in once, and the index of the material is given back."""
        key = (id(surface), tuple(sorted(extra.items())))
        if key in self.surfaces:
            return self.surfaces[key]
        maps = surface.maps()
        color = self.image(maps['color'])
        normal = self.image(maps['normal'])
        metal_rough = self.image(maps['metal_rough'])
        occlusion = self.image(maps['occlusion'])
        material = {'name': surface.name,
                    'pbrMetallicRoughness': {'baseColorTexture': {'index': color}, 'metallicFactor': 1.0, 'roughnessFactor': 1.0,
                                             'metallicRoughnessTexture': {'index': metal_rough}},
                    'normalTexture': {'index': normal, 'scale': 1.0},
                    'occlusionTexture': {'index': occlusion, 'strength': 1.0}}
        material.update(extra)
        self.materials.append(material)
        self.surfaces[key] = len(self.materials) - 1
        return self.surfaces[key]

    def mesh(self, mesh, material):
        attributes = {'POSITION': self.accessor(mesh.positions, 5126, 'VEC3', 34962, True),
                      'NORMAL': self.accessor(mesh.normals, 5126, 'VEC3', 34962),
                      'TEXCOORD_0': self.accessor(mesh.uvs, 5126, 'VEC2', 34962)}
        indices = self.accessor(mesh.indices, 5123 if len(mesh.positions) < 65536 else 5125, 'SCALAR', 34963)
        return {'attributes': attributes, 'indices': indices, 'material': material}

    def primitives(self, pairs):
        """The primitives of the (mesh, material) pairs that have any triangles."""
        return [self.mesh(mesh, material) for mesh, material in pairs if mesh.indices]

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
