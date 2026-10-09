"""Tileable surfaces for the sample models (used by make_sample_models.py): a surface is a height field and a few functions, and gives the four pictures
of a glTF metallic-roughness material: the color, the normal map, the metalness and roughness (blue and green) and the occlusion (red).

Everything repeats every `size` pixels, so that a surface can cover a face of any size. Nothing here needs more than Python.
"""
import math
import struct
import zlib


# ---- PNG ----

def png_rows(size, rows):
    """rows: `size` byte strings of size * 4 bytes (8-bit RGBA)."""
    raw = b''.join(b'\x00' + bytes(row) for row in rows)

    def chunk(kind, data):
        body = kind + data
        return struct.pack('>I', len(data)) + body + struct.pack('>I', zlib.crc32(body) & 0xFFFFFFFF)

    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')


# ---- Noise that repeats ----

def hash_noise(x, y, seed):
    h = (x * 374761393 + y * 668265263 + seed * 2246822519) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 255) / 255.0


def tile_noise(x, y, cells_x, cells_y, seed, size):
    """Smooth noise from 0 to 1 on a grid of cells_x by cells_y numbers over `size` pixels, wrapping round at the edge."""
    gx, gy = x * cells_x / size, y * cells_y / size
    x0, y0 = math.floor(gx), math.floor(gy)
    fx, fy = gx - x0, gy - y0
    fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    x0, y0 = int(x0), int(y0)
    a, b = hash_noise(x0 % cells_x, y0 % cells_y, seed), hash_noise((x0 + 1) % cells_x, y0 % cells_y, seed)
    c, d = hash_noise(x0 % cells_x, (y0 + 1) % cells_y, seed), hash_noise((x0 + 1) % cells_x, (y0 + 1) % cells_y, seed)
    top = a + (b - a) * fx
    return top + ((c + (d - c) * fx) - top) * fy


def fbm(x, y, size, seed, cells=4, octaves=4, stretch_x=1, stretch_y=1):
    """Noise of several sizes added together, from 0 to 1 (stretch makes it long: brushed metal has a big stretch_x and a small stretch_y... in cells)."""
    total, amplitude, norm = 0.0, 1.0, 0.0
    for octave in range(octaves):
        c = cells * (2 ** octave)
        total += amplitude * tile_noise(x, y, max(1, c * stretch_x), max(1, c * stretch_y), seed + octave * 17, size)
        norm += amplitude
        amplitude *= 0.5
    return total / norm


def clamp01(value):
    return 0.0 if value < 0.0 else 1.0 if value > 1.0 else value


def mix(a, b, t):
    return a + (b - a) * t


def mix_color(a, b, t):
    return (mix(a[0], b[0], t), mix(a[1], b[1], t), mix(a[2], b[2], t))


def smoothstep(edge0, edge1, value):
    t = clamp01((value - edge0) / (edge1 - edge0))
    return t * t * (3 - 2 * t)


# ---- A surface ----

class Surface:
    """height(x, y) -> 0..1 (higher is raised), color(x, y, h) -> (r, g, b) as 0..255, rough(x, y, h) -> 0..1, metal(x, y, h) -> 0..1, occlusion by the height around.

    `bump` is how steep the normal map is (the height's difference between neighbouring pixels times this).
    """

    def __init__(self, name, size, height, color, rough, metal, bump=4.0, occlusion=0.5):
        self.name = name
        self.size = size
        self.height_function, self.color_function, self.rough_function, self.metal_function = height, color, rough, metal
        self.bump = bump
        self.occlusion_strength = occlusion
        self._maps = None

    def maps(self):
        """The four pictures as PNG bytes: color, normal, metal-rough, occlusion."""
        if self._maps:
            return self._maps
        s = self.size
        h = [[self.height_function(x, y) for x in range(s)] for y in range(s)]
        color_rows, normal_rows, mr_rows, ao_rows = [], [], [], []
        for y in range(s):
            color_row, normal_row, mr_row, ao_row = bytearray(), bytearray(), bytearray(), bytearray()
            for x in range(s):
                here = h[y][x]
                dx = (h[y][(x + 1) % s] - h[y][(x - 1) % s]) * self.bump
                dy = (h[(y + 1) % s][x] - h[(y - 1) % s][x]) * self.bump
                length = math.sqrt(dx * dx + dy * dy + 1.0)
                # glTF normal maps: +X right, +Y up the picture (its rows go down, so dy is flipped).
                normal_row += bytes((int((-dx / length * 0.5 + 0.5) * 255 + 0.5), int((dy / length * 0.5 + 0.5) * 255 + 0.5), int((1.0 / length * 0.5 + 0.5) * 255 + 0.5), 255))
                r, g, b = self.color_function(x, y, here)
                color_row += bytes((int(clamp01(r / 255.0) * 255 + 0.5), int(clamp01(g / 255.0) * 255 + 0.5), int(clamp01(b / 255.0) * 255 + 0.5), 255))
                rough = clamp01(self.rough_function(x, y, here))
                metal = clamp01(self.metal_function(x, y, here))
                mr_row += bytes((255, int(rough * 255 + 0.5), int(metal * 255 + 0.5), 255))
                # What is lower than its surroundings is in shade: the average of the 5 by 5 pixels around, compared with the pixel.
                around = 0.0
                for oy in (-2, 0, 2):
                    for ox in (-2, 0, 2):
                        around += h[(y + oy) % s][(x + ox) % s]
                around /= 9.0
                occlusion = clamp01(1.0 - self.occlusion_strength * max(0.0, around - here) * 8.0)
                ao_row += bytes((int(occlusion * 255 + 0.5), 0, 0, 255))
            color_rows.append(color_row)
            normal_rows.append(normal_row)
            mr_rows.append(mr_row)
            ao_rows.append(ao_row)
        self._maps = {'color': png_rows(s, color_rows), 'normal': png_rows(s, normal_rows), 'metal_rough': png_rows(s, mr_rows), 'occlusion': png_rows(s, ao_rows)}
        return self._maps


# ---- The recipes ----

def _edge(x, y, size, width):
    """How far a pixel is from the nearest edge of the picture, in pixels (up to `width`)."""
    return min(x, y, size - 1 - x, size - 1 - y, width)


def brushed_steel(size=128, tone=(150, 155, 162), panels=2, seed=1, worn=0.5):
    """Plates of steel with seams between them, rivets at the corners, brushed along x and scratched; dirt in the seams."""
    panel = size // panels

    def local(x, y):
        return x % panel, y % panel

    def seam(x, y):
        lx, ly = local(x, y)
        return min(lx, ly, panel - 1 - lx, panel - 1 - ly)

    def rivet(x, y):
        lx, ly = local(x, y)
        best = 0.0
        for cx, cy in ((7, 7), (panel - 8, 7), (7, panel - 8), (panel - 8, panel - 8)):
            d = math.hypot(lx - cx, ly - cy)
            best = max(best, 1.0 - smoothstep(1.5, 3.2, d))
        return best

    def scratches(x, y):
        a = tile_noise(x, y, size // 2, 3, seed + 5, size)
        b = tile_noise(x, y, 5, size // 2, seed + 6, size)
        return max(smoothstep(0.86, 0.93, a), smoothstep(0.88, 0.95, b))

    def height(x, y):
        grooves = smoothstep(0.0, 2.5, seam(x, y))
        brushed = fbm(x, y, size, seed, cells=2, octaves=3, stretch_x=1, stretch_y=24) * 0.04
        return 0.5 * grooves + 0.18 * rivet(x, y) + brushed - 0.03 * scratches(x, y)

    def color(x, y, h):
        base = fbm(x, y, size, seed + 2, cells=3, octaves=3, stretch_x=1, stretch_y=16)
        t = 0.82 + 0.3 * base
        dirt = (1.0 - smoothstep(0.0, 3.0, seam(x, y))) * 0.4 + 0.25 * max(0.0, 0.5 - fbm(x, y, size, seed + 3, cells=3, octaves=3)) * worn
        shade = t * (1.0 - dirt) * (1.0 + 0.5 * rivet(x, y) * 0.3) + 0.12 * scratches(x, y)
        return (tone[0] * shade, tone[1] * shade, tone[2] * shade)

    def rough(x, y, h):
        base = 0.32 + 0.16 * fbm(x, y, size, seed + 4, cells=3, octaves=3, stretch_x=1, stretch_y=16)
        dirt = (1.0 - smoothstep(0.0, 3.0, seam(x, y))) * 0.4
        return base + dirt + 0.2 * scratches(x, y)

    def metal(x, y, h):
        return 1.0 - 0.45 * (1.0 - smoothstep(0.0, 3.0, seam(x, y)))

    return Surface('steel', size, height, color, rough, metal, bump=5.0)


def painted_metal(color, size=128, panels=2, seed=2, chipped=0.5, name='paint'):
    """Painted steel with panel seams and rivets, the paint chipped to bare metal at the edges and the rivets, and grimy where it is low."""
    panel = size // panels

    def seam(x, y):
        lx, ly = x % panel, y % panel
        return min(lx, ly, panel - 1 - lx, panel - 1 - ly)

    def rivet(x, y):
        lx, ly = x % panel, y % panel
        best = 0.0
        for cx, cy in ((8, 8), (panel - 9, 8), (8, panel - 9), (panel - 9, panel - 9), (panel // 2, 8), (panel // 2, panel - 9)):
            best = max(best, 1.0 - smoothstep(1.6, 3.4, math.hypot(lx - cx, ly - cy)))
        return best

    def wear(x, y):
        # Bare metal shows where the seam is near, the rivets and in random patches.
        edge = 1.0 - smoothstep(0.0, 4.5, seam(x, y))
        patches = smoothstep(0.55, 0.8, fbm(x, y, size, seed + 9, cells=5, octaves=4))
        return clamp01((edge * 0.7 + rivet(x, y) * 0.5) * (0.4 + patches) * chipped * 1.6)

    def height(x, y):
        return 0.5 * smoothstep(0.0, 2.2, seam(x, y)) + 0.2 * rivet(x, y) + 0.015 * fbm(x, y, size, seed, cells=8, octaves=3)

    def surface_color(x, y, h):
        grime = 0.25 * max(0.0, 0.55 - fbm(x, y, size, seed + 3, cells=4, octaves=4)) + (1.0 - smoothstep(0.0, 3.0, seam(x, y))) * 0.3
        paint = (color[0] * (1 - grime), color[1] * (1 - grime), color[2] * (1 - grime))
        return mix_color(paint, (150, 152, 158), wear(x, y))

    def rough(x, y, h):
        return mix(0.45 + 0.1 * fbm(x, y, size, seed + 4, cells=6, octaves=3), 0.4, wear(x, y))

    def metal(x, y, h):
        return 1.0 if wear(x, y) > 0.5 else 0.0

    return Surface(name, size, height, surface_color, rough, metal, bump=5.0)


def brushed_metal(color, size=128, seed=3, name='metal', roughness=0.3):
    """Bare brushed metal of one color (brass, copper): fine lines along x and a few scratches."""

    def height(x, y):
        return fbm(x, y, size, seed, cells=2, octaves=3, stretch_x=1, stretch_y=24) * 0.5

    def surface_color(x, y, h):
        t = 0.85 + 0.3 * fbm(x, y, size, seed + 2, cells=3, octaves=3, stretch_x=1, stretch_y=16)
        return (color[0] * t, color[1] * t, color[2] * t)

    def rough(x, y, h):
        return roughness + 0.18 * fbm(x, y, size, seed + 4, cells=3, octaves=3, stretch_x=1, stretch_y=16)

    return Surface(name, size, height, surface_color, rough, lambda x, y, h: 1.0, bump=3.0)


def rubber_belt(size=128, seed=4, chevrons=True):
    """The surface of a belt: dark rubber with ridges across it and amber chevrons painted on it that point along +x (to the right), worn and dirty."""

    def chevron(x, y):
        # Two chevrons across the picture (it repeats along x): a V whose point is at the middle of the picture's height, pointing right.
        u = (x / size * 2.0) % 1.0
        v = abs(y / size - 0.5)
        line = 0.72 - 1.1 * v
        d = abs(u - line)
        inside = 1.0 - smoothstep(0.075, 0.105, d)
        return inside * (1.0 if chevrons and 0.08 < y / size < 0.92 else 0.0)

    def height(x, y):
        ridges = 0.5 + 0.5 * math.cos(x / size * math.tau * 16)
        return 0.35 * ridges + 0.1 * fbm(x, y, size, seed, cells=8, octaves=3) + 0.12 * chevron(x, y)

    def color(x, y, h):
        dirt = fbm(x, y, size, seed + 2, cells=4, octaves=4)
        rubber = 22 + 14 * dirt
        paint = clamp01(chevron(x, y) * (0.75 + 0.25 * smoothstep(0.3, 0.7, dirt)) * (1.0 - 0.5 * smoothstep(0.62, 0.9, fbm(x, y, size, seed + 7, cells=6, octaves=3))))
        return mix_color((rubber, rubber, rubber * 1.08), (235, 172, 28), paint)

    def rough(x, y, h):
        return mix(0.86, 0.55, chevron(x, y))

    return Surface('rubber', size, height, color, rough, lambda x, y, h: 0.0, bump=4.0)


def brick(size=128, seed=5, tone=(110, 52, 40)):
    """A furnace's bricks with mortar between them, sooty at the top."""
    rows = 8
    row_h = size // rows
    brick_w = size // 4

    def cell(x, y):
        row = y // row_h
        shifted = (x + (brick_w // 2 if row % 2 else 0)) % size
        return row, shifted % brick_w, y % row_h

    def mortar(x, y):
        row, bx, by = cell(x, y)
        return 1.0 - smoothstep(0.0, 2.0, min(bx, brick_w - 1 - bx, by, row_h - 1 - by))

    def height(x, y):
        row, bx, by = cell(x, y)
        return 0.7 - 0.5 * mortar(x, y) + 0.06 * fbm(x, y, size, seed, cells=10, octaves=3)

    def color(x, y, h):
        row, bx, by = cell(x, y)
        tone_shift = 0.8 + 0.4 * hash_noise(row, int((x + (brick_w // 2 if row % 2 else 0)) // brick_w), seed)
        soot = 0.55 * smoothstep(0.4, 1.0, 1.0 - y / size) * fbm(x, y, size, seed + 3, cells=4, octaves=3)
        c = (tone[0] * tone_shift, tone[1] * tone_shift, tone[2] * tone_shift)
        mortar_color = (120, 114, 108)
        c = mix_color(c, mortar_color, mortar(x, y))
        return (c[0] * (1 - soot), c[1] * (1 - soot), c[2] * (1 - soot))

    return Surface('brick', size, height, color, lambda x, y, h: 0.92 - 0.1 * mortar(x, y), lambda x, y, h: 0.0, bump=6.0, occlusion=0.8)


def rock(size=128, seed=6, tone=(120, 80, 62), fleck=(205, 170, 150), fleck_metal=0.0, density=0.12):
    """A lump of ore: rough rock with bright flecks (metal for a metal ore)."""

    def height(x, y):
        return fbm(x, y, size, seed, cells=6, octaves=4)

    def flecks(x, y):
        return smoothstep(1.0 - density, 1.0 - density + 0.05, tile_noise(x, y, size // 3, size // 3, seed + 11, size))

    def color(x, y, h):
        t = 0.65 + 0.7 * h
        base = (tone[0] * t, tone[1] * t, tone[2] * t)
        return mix_color(base, fleck, flecks(x, y))

    def rough(x, y, h):
        return mix(0.85, 0.28, flecks(x, y))

    return Surface('rock', size, height, color, rough, lambda x, y, h: fleck_metal * flecks(x, y), bump=7.0, occlusion=0.8)


def plastic(color, size=64, seed=7, name='plastic', roughness=0.5):
    """A smooth colored shell with a little grain, not metal."""

    def height(x, y):
        return 0.1 * fbm(x, y, size, seed, cells=8, octaves=2)

    def surface_color(x, y, h):
        t = 0.93 + 0.14 * fbm(x, y, size, seed + 2, cells=4, octaves=3)
        return (color[0] * t, color[1] * t, color[2] * t)

    return Surface(name, size, height, surface_color, lambda x, y, h: roughness + 0.1 * fbm(x, y, size, seed + 4, cells=4, octaves=3), lambda x, y, h: 0.0, bump=2.0)
