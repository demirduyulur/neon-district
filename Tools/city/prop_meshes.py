"""Street furniture: the pictures and meshes of everything that stands, hangs or lies in the streets.

Rebuild the package, from the project folder:
  PY=../neon-assets/tools/venv/bin/python
  $PY Tools/city/prop_meshes.py              pictures and .glb files into neon-assets/build/props
  (Unreal, headless) Tools/unreal/props.py   imports them as /Game/City/Props/* with the materials /Game/Materials/M_Prop*
  $PY Tools/city/props.py                    where everything goes: neon-assets/build/props/place.json
With names (prop_meshes.py SM_Bench SM_Cone) only these meshes are made again.

Meters. A prop stands with its origin on the ground and its front to the north (+x). Things for walls have the wall at x = 0.
Most props share the material M_PropPaint, which reads everything from the points:
  color = square root of the linear color (keeps dark paint apart), the fourth number is dirt
  second texture place = roughness, metal (0 to 1, plus 2 where the copy's own color is mixed in)
M_PropGlow: color as above, second texture place = brightness, blinking (0 no, 1 slow, 2 a broken tube)
M_PropArt: a place in the picture props_art.png, whose fourth channel is how much it glows. Second place = brightness, roughness
"""
import json
import math
import random
import sys
from pathlib import Path

import numpy as np
from mapbox_earcut import triangulate_float64
from PIL import Image, ImageDraw, ImageFilter, ImageFont

sys.path.insert(0, str(Path(__file__).parent))
from mesh import Mesh

ASSETS = Path.home() / "UnrealProjects/neon-assets"
OUT = ASSETS / "build/props"
ART_SIZE = 2048
RECTS = {}  # picture name -> left, top, right, bottom in props_art.png, 0 to 1

PAINT, GLOW, ART, LEAF = "M_PropPaint", "M_PropGlow", "M_PropArt", "M_PropLeaf"
CLEAR, STEAM, STAIRS = "M_ShopGlass", "M_PropSteam", "M_PropStairs"  # the glass belongs to the shops (Tools/unreal/shops.py)


def tint(color):
    """#rrggbb as the numbers that go into the points"""
    s = np.array([int(color[i:i + 2], 16) / 255 for i in (1, 3, 5)])
    linear = np.where(s <= 0.04045, s / 12.92, ((s + 0.055) / 1.055) ** 2.4)
    return tuple(np.sqrt(linear))


def paint(color, rough=0.5, metal=0.0, dirt=0.3, free=False):
    """free: the copy's own color is mixed in"""
    return {"ids": (rough, metal + (2 if free else 0)), "tint": (*tint(color), dirt)}


def shine(color, strength, blink=0):
    return {"ids": (strength, blink), "tint": (*tint(color), 0)}


WHITE = paint("#d6d8d4", 0.32, 0, 0.45)
CREAM = paint("#cbc4ae", 0.45, 0, 0.55)
STEEL = paint("#a7abad", 0.3, 0.9, 0.25)
ZINC = paint("#8b9092", 0.48, 0.75, 0.55)
DARK = paint("#24272b", 0.35, 0.4, 0.3)
BLACK = paint("#0c0d0e", 0.45, 0, 0.15)
RUBBER = paint("#101010", 0.8, 0, 0.35)
CONCRETE = paint("#77746c", 0.8, 0, 0.6)
GRANITE = paint("#6d6b69", 0.55, 0, 0.35)
WOOD = paint("#6b4526", 0.5, 0, 0.3)
RED = paint("#b3161b", 0.3, 0, 0.3)


class Kit(Mesh):
    """Mesh with the shapes that street furniture is made of."""

    def soft_box(self, center, size, r=0.01, yaw=0, material=PAINT, **look):
        """A box with beveled edges, which catch the light. center is the middle of the bottom."""
        half = np.array(size) / 2
        r = min(r, *(half * 0.98))
        signs = np.array([(sx, sy, sz) for sx in (-1, 1) for sy in (-1, 1) for sz in (-1, 1)])
        points, normals, uv = np.zeros((8, 3, 3)), np.zeros((8, 3, 3)), np.zeros((8, 3, 2))
        for axis in range(3):
            points[:, axis] = signs * (half - r)
            points[:, axis, axis] = signs[:, axis] * half[axis]
            normals[:, axis, axis] = signs[:, axis]
            u, v = ((1, 2), (0, 2), (1, 0))[axis]
            uv[:, axis] = np.stack((points[:, axis, u], -points[:, axis, v]), 1)
        at = {tuple(s): i * 3 for i, s in enumerate(signs)}
        triangles = []
        for a in range(3):
            b, c = (a + 1) % 3, (a + 2) % 3

            def corner(sa, sb, sc):
                s = [0, 0, 0]
                s[a], s[b], s[c] = sa, sb, sc
                return at[tuple(s)]

            for s in (-1, 1):
                q = [corner(s, *t) + a for t in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
                triangles += [(q[0], q[1], q[2]), (q[0], q[2], q[3])]
                for t in (-1, 1):  # the edge between side a and side b
                    q = [corner(s, t, -1) + a, corner(s, t, -1) + b, corner(s, t, 1) + b, corner(s, t, 1) + a]
                    triangles += [(q[0], q[1], q[2]), (q[0], q[2], q[3])]
        triangles += [(i * 3, i * 3 + 1, i * 3 + 2) for i in range(8)]
        cos, sin = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
        turn = np.array(((cos, sin, 0), (-sin, cos, 0), (0, 0, 1)))
        points = points.reshape(-1, 3) @ turn + np.array(center) + (0, 0, half[2])
        self.add(material, points, normals.reshape(-1, 3) @ turn, uv.reshape(-1, 2), triangles, **look)
        self._face_outward(material, 24, triangles)

    def sweep(self, points, r, sides=8, bend=0.0, closed=False, caps=True, material=PAINT, **look):
        """A round bar along a line. bend rounds its corners. r can be one number per point if there's no bend."""
        p = [np.array(q, "f8") for q in points]
        if bend:
            new = [p[0]]
            for a, b, c in zip(p, p[1:], p[2:]):
                u, v = (a - b) / np.linalg.norm(a - b), (c - b) / np.linalg.norm(c - b)
                far = min(bend, np.linalg.norm(a - b) * 0.49, np.linalg.norm(c - b) * 0.49)
                for t in np.linspace(0, 1, 6):
                    new.append((b + u * far) * (1 - t) ** 2 + 2 * b * t * (1 - t) + (b + v * far) * t * t)
            p = new + [p[-1]]
        p = np.array(p)
        n = len(p)
        ahead = np.roll(p, -1, 0) - p
        if not closed:
            ahead[-1] = ahead[-2]
        ahead /= np.maximum(np.linalg.norm(ahead, axis=1, keepdims=True), 1e-9)
        along = ahead + (np.roll(ahead, 1, 0) if closed else np.concatenate((ahead[:1], ahead[:-1])))
        along /= np.maximum(np.linalg.norm(along, axis=1, keepdims=True), 1e-9)
        u = np.cross(along[0], (0, 0, 1) if abs(along[0][2]) < 0.9 else (1, 0, 0))
        radius = np.broadcast_to(np.asarray(r, "f8"), (n,))
        turn = np.linspace(0, 2 * math.pi, sides + 1)
        rows, outs, uvs, far = [], [], [], 0.0
        total = n + 1 if closed else n
        for k in range(total):
            i = k % n
            u = u - along[i] * (u @ along[i])
            u /= np.linalg.norm(u)
            v = np.cross(along[i], u)
            out = np.cos(turn)[:, None] * u + np.sin(turn)[:, None] * v
            if k:
                far += np.linalg.norm(p[i] - p[(k - 1) % n])
            rows.append(p[i] + out * radius[i])
            outs.append(out)
            uvs.append(np.stack((turn * radius[i], np.full(sides + 1, -far)), 1))
        w = sides + 1
        triangles = [t for k in range(total - 1) for s in range(sides) for t in ((k * w + s, k * w + s + 1, k * w + w + s + 1), (k * w + s, k * w + w + s + 1, k * w + w + s))]
        self.add(material, np.concatenate(rows), np.concatenate(outs), np.concatenate(uvs), triangles, **look)
        self._face_outward(material, total * w, triangles)
        if caps and not closed:
            fan = [(0, 1 + s, 1 + (s + 1) % sides) for s in range(sides)]
            for i, sign in ((0, -1), (n - 1, 1)):
                self.add(material, np.concatenate(([p[i]], rows[i][:-1])), along[i] * sign, (0, 0), fan, **look)
                self._face_outward(material, sides + 1, fan)

    def ring(self, center, axis, radius, r, around=32, sides=8, arc=(0, 360), material=PAINT, **look):
        """A torus, or a part of it: arc in degrees, 90 is the top. 0 is east for a ring around x, and south for a ring around y."""
        axis = np.array(axis, "f8") / np.linalg.norm(axis)
        up = np.array((0, 0, 1.0)) if abs(axis[2]) < 0.9 else np.array((1.0, 0, 0))
        side = np.cross(up, axis)
        side /= np.linalg.norm(side)
        up = np.cross(axis, side)
        whole = abs(arc[1] - arc[0]) >= 360
        t = np.radians(np.linspace(*arc, around + 1))[:around if whole else around + 1]
        self.sweep(np.array(center) + radius * (np.cos(t)[:, None] * side + np.sin(t)[:, None] * up), r, sides, closed=whole, material=material, **look)

    def lathe(self, profile, center=(0, 0, 0), sides=20, axis=(0, 0, 1), material=PAINT, squash=1.0, uv=None, start=0, sharp=40, **look):
        """Turns a profile [(radius, height), ...] around an axis. uv = (left, top, right, bottom) wraps a picture around it, start is the
        angle of its right edge in degrees (0 = north)."""
        profile = np.array(profile, "f8")
        step = np.diff(profile, axis=0)
        normal = np.stack((step[:, 1], -step[:, 0]), 1)
        normal /= np.maximum(np.linalg.norm(normal, axis=1, keepdims=True), 1e-9)
        axis = np.array(axis, "f8") / np.linalg.norm(axis)
        u = np.cross((0, 1, 0) if abs(axis[1]) < 0.9 else (1, 0, 0), axis)
        u /= np.linalg.norm(u)
        v = np.cross(axis, u) * squash
        turn = np.linspace(0, 2 * math.pi, sides + 1)
        out = np.cos(turn + math.radians(start))[:, None] * u + np.sin(turn + math.radians(start))[:, None] * v
        low, high = profile[:, 1].min(), profile[:, 1].max()
        limit = math.cos(math.radians(sharp))
        for i in range(len(step)):
            if np.abs(step[i]).max() < 1e-9:
                continue
            ends = []
            for j, other in ((i, i - 1), (i + 1, i + 1)):
                m = normal[i]
                if 0 <= other < len(step) and normal[i] @ normal[other] > limit:
                    m = normal[i] + normal[other]
                    m = m / np.linalg.norm(m)
                ends.append((profile[j], m))
            points = np.concatenate([center + out * p[0] + axis * p[1] for p, _ in ends])
            normals = np.concatenate([out * m[0] + axis * m[1] for _, m in ends])
            if uv is None:
                size = profile[:, 0].max()
                place = np.concatenate([np.stack((turn * size, np.full(sides + 1, -p[1])), 1) for p, _ in ends])
            else:
                place = np.concatenate([np.stack((uv[2] - (uv[2] - uv[0]) * turn / (2 * math.pi), np.full(sides + 1, uv[3] + (uv[1] - uv[3]) * (p[1] - low) / max(high - low, 1e-9))), 1) for p, _ in ends])
            w = sides + 1
            triangles = []
            for s in range(sides):
                if ends[1][0][0] > 1e-6:
                    triangles.append((s, s + 1 + w, s + w))
                if ends[0][0][0] > 1e-6:
                    triangles.append((s, s + 1, s + 1 + w))
            self.add(material, points, normals, place, triangles, **look)
            self._face_outward(material, len(points), triangles)

    def ball(self, center, radius, sides=16, material=PAINT, **look):
        """radius: one number, or (x and y, z)"""
        wide, high = radius if isinstance(radius, tuple) else (radius, radius)
        t = np.linspace(-math.pi / 2, math.pi / 2, sides // 2 + 1)
        self.lathe(np.stack((np.cos(t) * wide, np.sin(t) * high), 1), center, sides, material=material, sharp=60, **look)

    def cut(self, rings, origin, right, up, depth=0.0, material=PAINT, uv=None, **look):
        """A flat shape in any plane: rings of (right, up) in meters, seen from its front. depth makes it thick to the back.
        uv = a picture that fills the shape's bounds"""
        rings = [np.asarray(r, "f8") for r in rings]
        flat = np.concatenate(rings)
        right, up = np.array(right, "f8"), np.array(up, "f8")
        front = np.cross(up, right)  # toward the viewer, because x north, y east, z up is left-handed
        triangles = triangulate_float64(flat.copy(), np.cumsum([len(r) for r in rings]).astype("u4")).reshape(-1, 3).astype("i8")
        points = np.array(origin) + flat[:, :1] * right + flat[:, 1:] * up
        place = np.stack((flat[:, 0], -flat[:, 1]), 1)
        if uv is not None:
            low, high = flat.min(0), flat.max(0)
            t = (flat - low) / (high - low)
            place = np.stack((uv[0] + (uv[2] - uv[0]) * t[:, 0], uv[3] + (uv[1] - uv[3]) * t[:, 1]), 1)
        self.add(material, points, front, place, triangles, **look)
        self._face_outward(material, len(points), triangles)
        if depth:
            self.add(material, points - front * depth, -front, place, triangles, **look)
            self._face_outward(material, len(points), triangles)
            for ring in rings:
                area = sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(ring, np.roll(ring, -1, 0)))
                for a, b in zip(ring, np.roll(ring, -1, 0)):
                    d = b - a
                    side = (right * d[1] - up * d[0]) * (1 if area > 0 else -1) * (1 if ring is rings[0] else -1)
                    side = side / max(np.linalg.norm(side), 1e-9)
                    pa, pb = (np.array(origin) + right * q[0] + up * q[1] for q in (a, b))
                    self.add(material, (pa, pb, pb - front * depth, pa - front * depth), side, ((0, 0), (0.1, 0), (0.1, 0.1), (0, 0.1)), ((0, 1, 2), (0, 2, 3)), **look)
                    self._face_outward(material, 4, ((0, 1, 2), (0, 2, 3)))

    def art(self, name, a, b, c, d, bright=0.0, rough=0.35, part=(0, 0, 1, 1), color=(1, 1, 1, 0)):
        """A picture on four corners: bottom left, bottom right, top right, top left as seen from its front. part: only this piece of it."""
        l, t, r, bottom = piece(name, part)
        self.quad(ART, a, b, c, d, uv=((l, bottom), (r, bottom), (r, t), (l, t)), ids=(bright, rough), tint=color)

    def sign(self, name, center, width, height, bright=0.0, rough=0.35, yaw=0, part=(0, 0, 1, 1), color=(1, 1, 1, 0)):
        """An upright picture that faces north, turned by yaw. center is the middle of its bottom edge."""
        c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
        side = np.array((-s, c, 0)) * width / 2  # to the viewer's left
        low, up = np.array(center, "f8"), np.array((0, 0, height))
        self.art(name, low + side, low - side, low - side + up, low + side + up, bright, rough, part, color)

    def turned(self, other, matrix, move=(0, 0, 0)):
        """Adds another mesh, turned by a 3 x 3 matrix (columns: where x, y and z go), then moved."""
        m = np.asarray(matrix, "f8").T
        for material, part in other.parts.items():
            for p, n, uv, ids, color, t in zip(*part[:5], self._local_triangles(other, material)):
                self.add(material, p @ m + np.asarray(move, "f8"), n @ m, uv, t, ids, color)

    def solid(self, distance, low, high, cell, material=PAINT, look=None, color=None):
        """The surface where distance(x, y, z) is 0 (negative inside). color(points, normals) gives a tint for each point."""
        from skimage.measure import marching_cubes
        axes = [np.arange(a, b + cell, cell) for a, b in zip(low, high)]
        volume = distance(*np.meshgrid(*axes, indexing="ij"))
        points, triangles, normals, _ = marching_cubes(volume, 0.0, spacing=(cell,) * 3)
        points = points + np.array(low)
        ahead = distance(*(points + normals * cell * 0.5).T) - distance(*(points - normals * cell * 0.5).T)
        normals = normals * np.where(ahead < 0, -1, 1)[:, None]
        look = dict(look or CONCRETE)
        if color is not None:
            look["tint"] = color(points, normals)
        self.add(material, points, normals, np.stack((points[:, 1] + points[:, 0], -points[:, 2]), 1), triangles, **look)
        self._face_outward(material, len(points), triangles)


def turn(yaw=0, pitch=0, roll=0):
    """Matrix for Kit.turned. pitch lifts the front, roll leans to the east."""
    y, p, r = (math.radians(a) for a in (yaw, pitch, roll))
    z = np.array(((math.cos(y), -math.sin(y), 0), (math.sin(y), math.cos(y), 0), (0, 0, 1)))
    lift = np.array(((math.cos(p), 0, -math.sin(p)), (0, 1, 0), (math.sin(p), 0, math.cos(p))))
    lean = np.array(((1, 0, 0), (0, math.cos(r), math.sin(r)), (0, -math.sin(r), math.cos(r))))
    return z @ lift @ lean


def piece(name, part=(0, 0, 1, 1)):
    l, t, r, b = RECTS[name]
    return l + (r - l) * part[0], t + (b - t) * part[1], l + (r - l) * part[2], t + (b - t) * part[3]


# ---- Pictures ----

FONTS = {"block": "delagothicone_DelaGothicOne-Regular.ttf", "sans": "notosansjp_NotoSansJP[wght].ttf", "round": "zenmarugothic_ZenMaruGothic-Black.ttf",
         "serif": "shipporimincho_ShipporiMincho-ExtraBold.ttf", "rock": "rocknrollone_RocknRollOne-Regular.ttf", "wild": "reggaeone_ReggaeOne-Regular.ttf",
         "dots": "dotgothic16_DotGothic16-Regular.ttf", "wide": "orbitron_Orbitron[wght].ttf", "narrow": "rajdhani_Rajdhani-Bold.ttf", "brush": "yuseimagic_YuseiMagic-Regular.ttf"}
_fonts = {}


def font(name, size):
    if (name, size) not in _fonts:
        f = ImageFont.truetype(str(ASSETS / "fonts" / FONTS[name]), size)
        if name in ("sans", "wide"):
            f.set_variation_by_axes([800])
        _fonts[name, size] = f
    return _fonts[name, size]


class Card:
    """One picture of the sheet. Colors are #rrggbb, glow is 0 to 255 and goes into the fourth channel. Drawn at double size."""

    def __init__(self, name, width, height, color="#000000", glow=0):
        self.name, self.width, self.height = name, width, height
        self.image = Image.new("RGB", (width * 2, height * 2), color)
        self.light = Image.new("L", self.image.size, glow)
        self.pen, self.lamp = ImageDraw.Draw(self.image), ImageDraw.Draw(self.light)

    def box(self, l, t, r, b, color, glow=None, radius=0, line=None, wide=0):
        at = [l * 2, t * 2, r * 2, b * 2]
        self.pen.rounded_rectangle(at, radius * 2, fill=color, outline=line, width=wide * 2)
        if glow is not None:
            self.lamp.rounded_rectangle(at, radius * 2, fill=glow)

    def oval(self, x, y, rx, ry, color, glow=None, line=None, wide=0):
        at = [(x - rx) * 2, (y - ry) * 2, (x + rx) * 2, (y + ry) * 2]
        self.pen.ellipse(at, fill=color, outline=line, width=wide * 2)
        if glow is not None:
            self.lamp.ellipse(at, fill=glow)

    def shape(self, points, color, glow=None):
        points = [(x * 2, y * 2) for x, y in points]
        self.pen.polygon(points, fill=color)
        if glow is not None:
            self.lamp.polygon(points, fill=glow)

    def line(self, points, color, wide, glow=None):
        points = [(x * 2, y * 2) for x, y in points]
        self.pen.line(points, fill=color, width=int(wide * 2), joint="curve")
        if glow is not None:
            self.lamp.line(points, fill=glow, width=int(wide * 2), joint="curve")

    def blend(self, top, bottom, box=None):
        """A color that runs from top to bottom"""
        l, t, r, b = box or (0, 0, self.width, self.height)
        a, z = (np.array([int(c[i:i + 2], 16) for i in (1, 3, 5)], "f8") for c in (top, bottom))
        k = np.linspace(0, 1, (b - t) * 2)[:, None, None]
        part = np.broadcast_to(a * (1 - k) + z * k, ((b - t) * 2, (r - l) * 2, 3)).astype("u1")
        self.image.paste(Image.fromarray(part), (l * 2, t * 2))

    def text(self, l, t, r, b, words, face, color, glow=None, line=None, wide=0, turned=False):
        """Fills the box with the words, as large as possible. turned: from top to bottom, one sign below the other."""
        lines = list(words) if turned else words.split("\n")
        size = 8
        for step in (64, 16, 4, 1):
            while True:
                f = font(face, size + step)
                boxes = [f.getbbox(w, stroke_width=wide * 2) for w in lines]
                gap = 1.08 if turned else 1.18
                if max(x[2] - x[0] for x in boxes) > (r - l) * 2 or (size + step) * gap * (len(lines) - 1) + boxes[-1][3] - boxes[-1][1] > (b - t) * 2:
                    break
                size += step
        f = font(face, size)
        gap = size * (1.08 if turned else 1.18)
        boxes = [f.getbbox(w, stroke_width=wide * 2) for w in lines]
        high = gap * (len(lines) - 1) + boxes[-1][3] - boxes[-1][1]
        y = (t + b) - high / 2 - boxes[0][1]
        for w, x in zip(lines, boxes):
            at = ((l + r) - (x[2] - x[0]) / 2 - x[0], y)
            self.pen.text(at, w, font=f, fill=color, stroke_width=wide * 2, stroke_fill=line)
            if glow is not None:
                self.lamp.text(at, w, font=f, fill=glow, stroke_width=wide * 2, stroke_fill=glow)
            y += gap


# The drinks of the district (names.py) in two looks each: brand, words on the label, face, background top and bottom, letters
DRINKS = [
    ("kirishizuku", "霧\nしずく", "serif", "#f4fbff", "#8fd0f4", "#0b4f8a"), ("kirishizuku", "霧\nしずく", "serif", "#0b4f8a", "#052a50", "#dff3ff"),
    ("kaminarizero", "ゼロ", "wild", "#ffe600", "#ffc400", "#0a0a0a"), ("kaminarizero", "ゼロ", "wild", "#1a1a1a", "#050505", "#ffe600"),
    ("midnightmelon", "メロン", "rock", "#d6ffb8", "#0e9a58", "#083a22"), ("midnightmelon", "メロン", "rock", "#0e9a58", "#06351f", "#ffe6f4"),
    ("nekonotecha", "猫の\n手茶", "brush", "#e6efc0", "#8fb052", "#24400f"), ("nekonotecha", "猫の\n手茶", "brush", "#4f7f24", "#274510", "#fff7d6"),
    ("bakuonsoda", "爆音", "block", "#f0145e", "#a8063c", "#fff200"), ("bakuonsoda", "爆音", "block", "#ffffff", "#ffb8d0", "#f0145e"),
    ("ankokublack", "暗黒", "block", "#1a1a1a", "#050505", "#d8b26a"), ("ankokublack", "暗黒", "block", "#6a4a2a", "#2a1a0c", "#ffeccc"),
    ("yuzushower", "ゆず", "round", "#fff27a", "#ffc400", "#1e6b2e"), ("yuzushower", "ゆず", "round", "#ffffff", "#ffe27a", "#d08a00"),
    ("nekonotecha", "ほうじ", "brush", "#d8a878", "#8a5230", "#2a1408"), ("kirishizuku", "炭酸", "sans", "#e8f6ff", "#36b0e0", "#083a6a")]


def draw_cards():
    cards = []

    def card(*args, **more):
        cards.append(Card(*args, **more))
        return cards[-1]

    # Vending machines: header, lower door, the column with the coin slot, prices
    c = card("vend_head_a", 512, 100, "#0a4fa8", 255)
    c.blend("#0b3f96", "#1f8fe0")
    c.text(16, 8, 296, 92, "霧しずく", "serif", "#ffffff")
    c.text(312, 32, 498, 70, "KIRISHIZUKU", "wide", "#dff6ff")
    c = card("vend_head_b", 512, 100, "#e8b400", 255)
    c.blend("#ffcf1a", "#f08c00")
    c.text(16, 8, 350, 92, "カミナリゼロ", "wild", "#0a0a0a")
    c.text(362, 14, 500, 86, "KAMINARI\nZERO", "wide", "#c01010")
    c = card("vend_head_c", 512, 100, "#e8f2ee", 255)
    c.blend("#fdfdf6", "#ffd9c4")
    c.text(16, 10, 290, 90, "猫の手茶", "brush", "#4f7f24")
    c.text(304, 26, 498, 76, "NEKO NO TE", "round", "#3a2a14")
    c = card("vend_low_a", 384, 320, "#0b3f96", 170)
    c.blend("#04143c", "#2a93d8")
    c.oval(286, 74, 40, 40, "#fdfbe0", 235)
    dice = random.Random(4)
    for k, tone in enumerate(("#1d5ea8", "#143f80", "#0c2858", "#061634")):
        base = 150 + k * 44
        c.shape([(0, 320)] + [(x, base - 60 * abs(math.sin(x * 0.011 * (1 + k * 0.35) + k * 2.1)) - dice.random() * 9) for x in range(0, 392, 8)] + [(384, 320)], tone, 120)
        c.box(0, base + 8, 384, base + 14, "#8fd0f4")
    c.text(16, 14, 236, 118, "霧から\n生まれた水。", "serif", "#ffffff", 255)
    c.text(24, 270, 360, 306, "FROM THE FOG MOUNTAINS", "narrow", "#d5f1ff", 255)
    c = card("vend_low_b", 384, 320, "#120a02", 150)
    c.blend("#1c0f02", "#5a2600")
    for k in range(16):
        a = k / 16 * 2 * math.pi
        c.shape([(192, 150), (192 + 420 * math.cos(a), 150 + 420 * math.sin(a)), (192 + 420 * math.cos(a + 0.17), 150 + 420 * math.sin(a + 0.17))], "#d06a00", 110)
    c.shape([(214, 10), (110, 168), (184, 168), (140, 300), (284, 122), (206, 122), (262, 10)], "#ffd21a", 255)
    c.shape([(208, 34), (138, 156), (198, 156), (168, 244), (254, 132), (190, 132), (238, 34)], "#fff6b0", 255)
    c.text(14, 246, 370, 312, "充電、三秒。", "wild", "#ffffff", 255, "#5a1000", 3)
    c = card("vend_low_c", 384, 320, "#ffd9c4", 170)
    c.blend("#ffe9d2", "#ff9f7a")
    c.oval(192, 318, 170, 60, "#e0603e")
    c.box(112, 130, 262, 262, "#fffaf2", 220, 34)
    c.oval(276, 188, 34, 34, None, None, "#fffaf2", 13)
    c.shape([(118, 146), (132, 96), (170, 134)], "#fffaf2", 220)
    c.shape([(256, 146), (242, 96), (204, 134)], "#fffaf2", 220)
    for x in (158, 216):
        c.oval(x, 186, 9, 12, "#4a2a14")
    c.line([(178, 210), (187, 217), (196, 210)], "#4a2a14", 4)
    for x in (150, 190, 230):
        c.line([(x + 9 * math.sin(k * 0.7), 88 - k * 7) for k in range(9)], "#ffffff", 7, 255)
    c.text(20, 272, 364, 312, "忙しい日に、猫の手を。", "round", "#ffffff", 255)
    c = card("vend_column", 128, 384, "#c9ccd0", 0)
    c.box(14, 16, 114, 62, "#0a0f0a", 0, 5)
    c.text(22, 24, 106, 54, "READY", "dots", "#64ff7a", 255)
    c.box(30, 78, 98, 94, "#3a3d42", None, 3)
    c.box(38, 84, 90, 88, "#050505")
    c.text(20, 98, 108, 112, "千円札 / BILLS", "sans", "#30343a")
    c.oval(64, 142, 20, 20, "#8d9196", None, "#5a5e63", 3)
    c.box(60, 130, 68, 154, "#0a0a0a", None, 2)
    c.text(20, 168, 108, 182, "硬貨 COIN", "sans", "#30343a")
    c.box(18, 196, 110, 282, "#10141c", 40, 10)
    c.oval(64, 234, 28, 28, None, None, "#36b6ff", 5)
    c.lamp.ellipse([72, 412, 184, 524], outline=255, width=10)
    c.text(26, 264, 102, 278, "TOUCH", "narrow", "#bfe9ff", 200)
    c.box(24, 298, 104, 326, "#e8483a", 60, 6)
    c.text(30, 302, 98, 322, "あったか〜い", "round", "#ffffff", 160)
    c.box(24, 336, 104, 364, "#2f7fe0", 60, 6)
    c.text(30, 340, 98, 360, "つめた〜い", "round", "#ffffff", 160)
    c = card("vend_price", 512, 36, "#e9ebee", 60)
    for k, price in enumerate((130, 130, 150, 160, 130, 140, 180, 130, 150, 160)):
        x = k * 51.2
        c.box(x + 5, 3, x + 46, 17, "#ffffff", 150, 3)
        c.text(x + 8, 4, x + 43, 16, f"¥{price}", "narrow", "#c01020")
        warm = k % 5 > 2
        c.box(x + 8, 21, x + 43, 32, "#ff5a3a" if warm else "#36a0ff", 255, 4)
    for k, (_, words, face, top, bottom, ink) in enumerate(DRINKS):
        c = card(f"drink_{k}", 128, 128, top, 95)
        c.blend(top, bottom)
        dark = "#ffffff" if ink != "#ffffff" else "#000000"
        for x in (0, 64):
            c.text(x + 6, 24, x + 58, 98, words, face, ink)
        c.box(0, 106, 128, 112, ink)
        c.box(0, 8, 128, 12, dark)

    # Signs
    c = card("koban", 512, 128, "#0c1c3c", 40)
    c.text(24, 14, 300, 114, "KOBAN", "sans", "#ffffff", 255)
    c.text(322, 14, 492, 114, "交番", "sans", "#ffffff", 255)
    c = card("badge", 128, 128, "#0c1c3c", 0)
    for r, tone in ((58, "#8a6a1c"), (50, "#e8c050"), (26, "#8a6a1c"), (20, "#fff0b0")):
        c.shape([(64 + r * (1 if k % 2 else 0.62) * math.sin(k * math.pi / 6), 64 - r * (1 if k % 2 else 0.62) * math.cos(k * math.pi / 6)) for k in range(12)], tone)
    c = card("subway", 640, 144, "#ffd400", 235)
    c.box(14, 14, 130, 130, "#111111", 0, 14)
    c.text(26, 20, 118, 124, "A3", "wide", "#ffd400", 235)
    c.text(148, 12, 470, 92, "天霧駅", "sans", "#111111")
    c.text(150, 96, 470, 132, "AMAGIRI STATION", "narrow", "#111111")
    c.box(500, 18, 620, 110, "#111111", 0, 22)
    for x in (518, 566):
        c.box(x, 32, x + 38, 68, "#ffd400", 235, 6)
    for x in (532, 588):
        c.oval(x, 90, 9, 9, "#ffd400", 235)
    c.line([(520, 114), (504, 134)], "#111111", 6)
    c.line([(600, 114), (616, 134)], "#111111", 6)
    c = card("exits", 640, 72, "#1b1b1d", 0)
    c.text(12, 10, 628, 62, "出口 Exit A3   霧見坂・電波通り・狐広場", "sans", "#ffffff", 230)
    c = card("taxi", 448, 128, "#fdf6d8", 235)
    c.box(8, 8, 440, 120, "#fff9e0", 235, 14, "#15803a", 5)
    c.text(22, 16, 200, 112, "TAXI", "wide", "#15803a")
    c.text(212, 28, 430, 100, "のりば", "sans", "#15803a")
    c = card("bus_round", 256, 256, "#f2f4f4", 40)
    c.box(0, 92, 256, 164, "#1f58c0", 90)
    c.text(20, 26, 236, 86, "天霧駅前", "sans", "#14213a")
    c.text(20, 98, 236, 158, "BUS STOP", "wide", "#ffffff", 200)
    c.text(40, 172, 216, 226, "都 04 · 霧 21", "sans", "#c0261e")
    c = card("bus_table", 192, 288, "#f6f6f0", 40)
    c.box(0, 0, 192, 34, "#1f58c0")
    c.text(8, 4, 184, 30, "時刻表 TIMETABLE", "sans", "#ffffff")
    dice = random.Random(7)
    for hour in range(6, 24):
        y = 38 + (hour - 6) * 13.6
        c.box(4, y, 26, y + 12, "#d5dff2")
        c.text(6, y + 1, 24, y + 11, f"{hour}", "sans", "#14213a")
        for k in range(dice.randrange(3, 8)):
            c.text(32 + k * 20, y + 1, 46 + k * 20, y + 11, f"{dice.randrange(60):02d}", "narrow", "#c0261e" if dice.random() < 0.15 else "#202020")
    c = card("phone", 512, 80, "#0d6b3a", 235)
    c.text(20, 10, 230, 70, "公衆電話", "sans", "#ffffff")
    c.text(250, 12, 494, 68, "TELEPHONE", "narrow", "#ffffff")
    c = card("banner_old_a", 128, 384, "#b0141c", 30)
    c.box(6, 6, 122, 378, "#b0141c", 30, 4, "#ffd98a", 3)
    c.text(24, 20, 104, 262, "天霧通り", "serif", "#fff3d8", 60, turned=True)
    c.oval(64, 318, 40, 40, "#ffd98a", 60)
    c.text(36, 290, 92, 346, "狐", "serif", "#b0141c")
    c = card("banner_old_b", 128, 384, "#12355c", 30)
    c.box(6, 6, 122, 378, "#12355c", 30, 4, "#f2f2e8", 3)
    c.text(24, 20, 104, 290, "年末市", "brush", "#ffffff", 60, turned=True)
    c.text(14, 306, 114, 364, "12.10\n–12.31", "narrow", "#ffd98a", 60)
    c = card("banner_avenue", 160, 448, "#070a1c", 40)
    c.blend("#0a0f2e", "#2a0c3c")
    for k in range(7):
        c.line([(0, 300 - k * 26 + 60), (160, 220 - k * 26)], ("#22d8ff", "#ff2f8a")[k % 2], 4, 170)
    c.text(28, 30, 132, 210, "天霧", "block", "#ffffff", 150, turned=True)
    c.text(12, 380, 148, 432, "AMAGIRI\nBY NIGHT", "wide", "#ffffff", 150)
    c = card("danger", 256, 256, "#ffcc00", 0)
    c.shape([(128, 14), (246, 208), (10, 208)], "#101010")
    c.shape([(128, 40), (222, 196), (34, 196)], "#ffcc00")
    c.shape([(140, 74), (102, 142), (128, 142), (114, 188), (158, 122), (132, 122), (150, 74)], "#101010")
    c.text(12, 212, 244, 250, "危険 高電圧", "sans", "#101010")
    c = card("power_plate", 256, 96, "#dfe3e4", 0)
    c.box(3, 3, 253, 93, "#dfe3e4", 0, 6, "#1d4f8c", 3)
    c.text(12, 10, 244, 52, "天霧配電 07-213", "sans", "#1d4f8c")
    c.text(12, 56, 244, 86, "STREET POWER CABINET", "narrow", "#303438")
    c = card("work", 256, 352, "#fdfdfa", 0)
    c.box(0, 0, 256, 76, "#f0b400")
    c.text(16, 8, 240, 68, "工事中", "sans", "#101010")
    c.oval(128, 146, 40, 42, "#f3c9a0")
    c.shape([(80, 134), (88, 98), (128, 84), (168, 98), (176, 134)], "#ffffff")
    c.box(76, 128, 180, 138, "#e4e4e0")
    c.box(120, 100, 136, 118, "#12803c")
    c.shape([(66, 262), (84, 196), (128, 184), (172, 196), (190, 262)], "#2f6fb8")
    c.line([(108, 150), (116, 150)], "#201008", 5)
    c.line([(140, 150), (148, 150)], "#201008", 5)
    c.line([(118, 168), (138, 168)], "#a04030", 4)
    c.text(10, 270, 246, 344, "ご迷惑を\nおかけします", "sans", "#101010")
    c = card("safety", 512, 96, "#f8faf6", 0)
    c.box(0, 0, 512, 14, "#12803c")
    c.box(0, 82, 512, 96, "#12803c")
    c.box(36, 24, 56, 72, "#12803c")
    c.box(22, 38, 70, 58, "#12803c")
    c.text(90, 20, 320, 76, "安全第一", "sans", "#12803c")
    c.text(334, 26, 500, 70, "SAFETY FIRST", "narrow", "#12803c")
    c = card("closed", 384, 224, "#f4f4f0", 40)
    c.oval(86, 100, 66, 66, "#c8141c", 90)
    c.box(38, 84, 134, 116, "#ffffff", 120)
    c.text(168, 28, 372, 118, "通行止", "sans", "#c8141c")
    c.text(168, 126, 372, 170, "ROAD CLOSED", "narrow", "#101010")
    c.box(0, 184, 384, 224, "#101010")
    for k in range(8):
        c.shape([(k * 56 - 20, 224), (k * 56 + 8, 224), (k * 56 + 36, 184), (k * 56 + 8, 184)], "#ffcc00")
    c = card("tiger", 128, 128, "#151515", 0)
    for k in range(-2, 4):
        c.shape([(k * 64, 128), (k * 64 + 32, 128), (k * 64 + 160, 0), (k * 64 + 128, 0)], "#f2b600")
    for name, words, ink, back in (("pole_ad_a", "たぬき歯科", "#ffffff", "#1a7a4c"), ("pole_ad_b", "質まるはち", "#ffffff", "#c01a20")):
        c = card(name, 96, 288, back, 0)
        c.text(18, 12, 78, 226, words, "sans", ink, turned=True)
        c.text(8, 236, 88, 278, "この先\n120m →", "sans", "#ffe98a")
    c = card("pole_plate", 64, 160, "#e6e8e8", 0)
    c.text(6, 8, 58, 60, "天霧\n幹 21", "sans", "#101010")
    c.box(4, 72, 60, 76, "#1d4f8c")
    c.text(6, 84, 58, 150, "霧見坂\n2-7", "sans", "#1d4f8c")
    c = card("news", 192, 144, "#f6f1dc", 0)
    c.text(10, 6, 182, 50, "夕刊アマギリ", "serif", "#141414")
    c.box(10, 56, 100, 122, "#6a6a66")
    for k in range(7):
        c.box(108, 58 + k * 9.5, 182 - (k * 13) % 30, 62 + k * 9.5, "#55534c")
    c.text(10, 124, 182, 140, "¥150  EVENING PAPER", "narrow", "#a01018")
    c = card("poster_a", 320, 448, "#04060e", 210)
    c.blend("#120428", "#e0245e")
    c.oval(160, 178, 92, 92, "#ffb54a", 255)
    for k in range(6):
        c.box(60, 190 + k * 15, 260, 194 + k * 15 + k, "#c22a5c")
    dice = random.Random(3)
    x = 0
    while x < 320:
        w, h = dice.randrange(16, 40), dice.randrange(40, 150)
        c.box(x, 330 - h, x + w, 330, "#0a0416", 40)
        for _ in range(h // 9):
            wx, wy = x + dice.randrange(3, w - 4), 330 - dice.randrange(6, h)
            c.box(wx, wy, wx + 3, wy + 4, "#ffe08a", 230)
        x += w
    c.box(0, 330, 320, 448, "#07030f", 60)
    c.text(18, 342, 302, 398, "NIGHT RAIN", "wide", "#ffffff", 255)
    c.text(18, 404, 302, 436, "雨の街で、狐を見た。", "serif", "#ffb54a", 255)
    c = card("poster_b", 320, 448, "#e8f6ff", 215)
    c.blend("#f4fbff", "#58c4f0")
    c.oval(160, 190, 104, 110, None, None, "#0b2a8a", 20)
    c.box(38, 180, 82, 262, "#0b2a8a", 120, 20)
    c.box(238, 180, 282, 262, "#0b2a8a", 120, 20)
    for k in range(9):
        h = (14, 40, 66, 30, 84, 50, 22, 58, 18)[k]
        c.box(106 + k * 12, 214 - h / 2, 113 + k * 12, 214 + h / 2, "#ff2f6a", 255, 3)
    c.text(26, 22, 294, 74, "AO SOUND", "wide", "#0b2a8a")
    c.text(26, 330, 294, 380, "街の音を消す。", "sans", "#0b2a8a")
    c.text(26, 392, 294, 428, "HEAR ONLY THE RAIN", "narrow", "#ffffff", 255)
    c = card("meter", 96, 96, "#d8dad8", 0)
    c.oval(48, 48, 42, 42, "#f4f6f2", None, "#8a8e90", 4)
    c.box(24, 28, 72, 44, "#101410")
    c.text(26, 30, 70, 42, "0 7 2 1 3", "dots", "#f0f0e8")
    c.box(30, 56, 66, 60, "#8a8e90")
    c.box(44, 54, 50, 62, "#c01818")
    c.text(24, 64, 72, 78, "kWh", "narrow", "#202020")
    c = card("scooter_plate", 96, 48, "#f4f4f0", 0)
    c.text(6, 3, 90, 18, "天霧市 き", "sans", "#1a5a2c")
    c.text(6, 18, 90, 46, "73-21", "narrow", "#1a5a2c")
    c = card("plaque", 256, 96, "#2a2118", 0)
    c.box(4, 4, 252, 92, "#33271b", None, 4, "#b08a4a", 3)
    c.text(16, 10, 240, 58, "待ち狐", "serif", "#d8b06a")
    c.text(16, 60, 240, 86, "THE WAITING FOX", "narrow", "#d8b06a")
    c = card("post", 192, 96, "#b3161b", 0)
    c.text(12, 10, 180, 58, "POST", "round", "#ffffff")
    c.text(12, 62, 180, 88, "手紙・はがき", "round", "#ffffff")
    c = card("no_bikes", 96, 144, "#fdfdfa", 0)
    c.oval(48, 46, 38, 38, "#ffffff", None, "#c8141c", 8)
    for x in (34, 62):
        c.oval(x, 54, 9, 9, None, None, "#101010", 2)
    c.line([(34, 54), (44, 38), (58, 38), (62, 54), (48, 54), (44, 38)], "#101010", 2)
    c.line([(22, 20), (74, 72)], "#c8141c", 7)
    c.text(6, 92, 90, 136, "駐輪\n禁止", "sans", "#c8141c")
    c = card("crossing_name", 384, 96, "#1c4fa8", 90)
    c.box(3, 3, 381, 93, "#1c4fa8", 90, 6, "#ffffff", 3)
    c.text(14, 8, 370, 60, "天霧駅前", "sans", "#ffffff", 230)
    c.text(14, 62, 370, 88, "Amagiri Sta.", "sans", "#ffffff", 230)
    c = card("push_button", 96, 128, "#f0c400", 0)
    c.oval(48, 40, 26, 26, "#c8141c", 120, "#8a0c10", 4)
    c.text(8, 74, 88, 96, "押ボタン", "sans", "#101010")
    c.box(10, 100, 86, 120, "#101010", 0, 3)
    c.text(14, 102, 82, 118, "おまちください", "dots", "#ff5a3a", 255)
    c = card("map", 256, 304, "#eef1ec", 120)
    c.box(0, 0, 256, 34, "#14213a", 60)
    c.text(10, 5, 246, 30, "天霧駅 周辺案内図  AREA MAP", "sans", "#ffffff", 200)
    dice = random.Random(12)
    for _ in range(46):  # blocks between the streets
        x, y = dice.randrange(6, 230), dice.randrange(42, 262)
        c.box(x, y, min(x + dice.randrange(14, 38), 250), min(y + dice.randrange(12, 30), 268), dice.choice(("#d8d2c0", "#e2dccb", "#cfd8d2", "#dccfc4")))
    for points, wide, tone in (([(0, 210), (120, 160), (256, 150)], 12, "#ffffff"), ([(120, 36), (112, 160), (60, 270)], 12, "#ffffff"), ([(112, 160), (170, 90), (256, 60)], 7, "#ffffff"), ([(20, 40), (112, 160)], 7, "#ffffff"), ([(180, 36), (150, 160), (200, 270)], 14, "#4a8f5c"), ([(176, 36), (146, 160), (196, 270)], 3, "#ffffff")):
        c.line(points, tone, wide)
    c.oval(112, 160, 8, 8, "#e0202a", 220)
    c.text(122, 164, 200, 182, "現在地", "sans", "#e0202a")
    c.text(8, 274, 248, 298, "A1 A2 A3  狐広場  霧見坂  電波通り", "sans", "#14213a")
    c = card("notice", 192, 256, "#fff8e0", 40)
    c.box(0, 0, 192, 60, "#c8141c", 60)
    c.text(10, 8, 182, 52, "年末特別警戒", "sans", "#ffffff", 120)
    c.oval(96, 122, 40, 40, "#0c1c3c")
    c.shape([(62, 104), (70, 70), (88, 88), (104, 88), (122, 70), (130, 104)], "#0c1c3c")
    for x in (80, 112):
        c.oval(x, 120, 6, 8, "#ffd98a")
    c.text(10, 172, 182, 204, "見ています。狐も。", "round", "#101010")
    c.text(10, 212, 182, 248, "12.15 – 1.5\nAMAGIRI KOBAN", "narrow", "#c8141c")
    c = card("last_train", 336, 192, "#1f2a6a", 60)
    c.box(4, 4, 332, 188, "#1f2a6a", 60, 8, "#ffffff", 3)
    c.text(18, 14, 318, 62, "本日の運転は終了しました", "sans", "#ffffff", 220)
    c.text(18, 68, 318, 104, "THE LAST TRAIN HAS LEFT", "narrow", "#ffd400", 220)
    c.text(18, 112, 318, 146, "始発 5:04   FIRST TRAIN 5:04", "sans", "#ffffff", 220)
    c.text(18, 152, 318, 180, "お気をつけてお帰りください", "sans", "#bcd0ff", 200)
    c = card("keep_clear", 128, 96, "#fdfdfa", 0)
    c.box(0, 0, 128, 30, "#c8141c")
    c.text(8, 3, 120, 27, "注意", "sans", "#ffffff")
    c.text(8, 34, 120, 90, "開閉部\nKEEP CLEAR", "sans", "#101010")
    return cards


def make_art():
    """Puts all pictures on one sheet: tall ones first, in rows."""
    cards = sorted(draw_cards(), key=lambda c: (-c.height, -c.width, c.name))
    sheet = np.zeros((ART_SIZE, ART_SIZE, 4), "u1")
    x = y = row = 0
    for c in cards:
        gap = 4
        if x + c.width + gap * 2 > ART_SIZE:
            x, y, row = 0, y + row, 0
        if y + c.height + gap * 2 > ART_SIZE:
            raise SystemExit(f"No room left for {c.name}")
        size = (c.width, c.height)
        part = np.dstack((np.asarray(c.image.resize(size, Image.LANCZOS)), np.asarray(c.light.resize(size, Image.LANCZOS))))
        # The border repeats the edge, so that small mipmaps don't mix with the neighbors
        part = np.pad(part, ((gap, gap), (gap, gap), (0, 0)), mode="edge")
        sheet[y:y + part.shape[0], x:x + part.shape[1]] = part
        RECTS[c.name] = tuple(v / ART_SIZE for v in (x + gap, y + gap, x + gap + c.width, y + gap + c.height))
        x += part.shape[1]
        row = max(row, part.shape[0])
    sheet[..., 3] = np.maximum(sheet[..., 3], 3)  # Unreal's PNG reader changes the color of points whose fourth channel is 0
    OUT.mkdir(parents=True, exist_ok=True)
    Image.fromarray(sheet).save(OUT / "props_art.png")
    return y + row


# ---- Meshes ----

def bolts(k, x, y, z, r=0.012):
    """Four nuts on a base plate"""
    for sx in (-1, 1):
        for sy in (-1, 1):
            k.lathe([(0, 0), (r, 0), (r, 0.02), (0, 0.025)], (sx * x, sy * y, z), 6, **ZINC)


def lamp_avenue():
    """9 m, one head above the road (to the north) and a lower one above the sidewalk. Light: x 2.2, z 8.45, and x -0.95, z 4.62"""
    k = Kit()
    k.soft_box((0, 0, 0), (0.42, 0.42, 0.03), 0.008, **DARK)
    bolts(k, 0.16, 0.16, 0.03, 0.018)
    k.lathe([(0.15, 0.03), (0.15, 0.07), (0.115, 0.1), (0.112, 1.25), (0.125, 1.27), (0.125, 1.33), (0.105, 1.36), (0.075, 8.0), (0.07, 8.35), (0, 8.38)], sides=20, **DARK)
    k.soft_box((-0.112, 0, 0.45), (0.02, 0.11, 0.42), 0.006, **DARK)
    k.lathe([(0.012, 0), (0.012, 0.008), (0, 0.01)], (-0.122, 0, 0.8), 8, (-1, 0, 0), **STEEL)
    k.sweep([(0, 0, 7.7), (0.12, 0, 8.3), (0.7, 0, 8.52), (1.75, 0, 8.58)], [0.06, 0.055, 0.045, 0.035], 12, **DARK)
    k.soft_box((2.15, 0, 8.52), (0.95, 0.34, 0.075), 0.03, **DARK)
    for i in range(5):
        k.soft_box((1.95 + i * 0.11, 0, 8.59), (0.02, 0.26, 0.035), 0.004, **DARK)
    k.box(GLOW, (2.2, 0, 8.508), (0.7, 0.26, 0.012), faces="bnsew", **shine("#fff0dc", 26))
    k.sweep([(0, 0, 4.55), (-0.25, 0, 4.72), (-0.65, 0, 4.72)], 0.028, 10, bend=0.15, **DARK)
    k.soft_box((-0.92, 0, 4.68), (0.6, 0.24, 0.055), 0.022, **DARK)
    k.box(GLOW, (-0.95, 0, 4.67), (0.44, 0.17, 0.012), faces="bnsew", **shine("#ffd9a8", 18))
    k.lathe([(0.1, 4.42), (0.112, 4.44), (0.112, 4.66), (0.1, 4.68)], sides=16, **DARK)
    # A blue line of light around the pole, the sign of this avenue
    k.lathe([(0.108, 3.02), (0.112, 3.03), (0.112, 3.1), (0.108, 3.11)], sides=20, material=GLOW, **shine("#28c8ff", 9))
    for z in (2.62, 4.3):
        k.sweep([(-0.08, 0, z), (-0.72, 0, z)], 0.014, 8, **DARK)
        k.ball((-0.73, 0, z), 0.022, 8, **DARK)
    # The banner hangs crosswise, so that people on the sidewalk read it
    for side in (-1, 1):
        k.art("banner_avenue", *((x, side * 0.004, z) for x, z in ((-0.12 if side < 0 else -0.68, 2.65), (-0.68 if side < 0 else -0.12, 2.65), (-0.68 if side < 0 else -0.12, 4.27), (-0.12 if side < 0 else -0.68, 4.27))), bright=0.9, rough=0.55)
    return k


def lamp_shopping():
    """4.7 m, for the old shopping street: two lanterns on a green pole with a banner. Light: x 0, z 4.2"""
    k = Kit()
    green = paint("#12382c", 0.32, 0.35, 0.35)
    gold = paint("#a8843c", 0.35, 0.8, 0.35)
    k.lathe([(0.0, 0), (0.2, 0), (0.2, 0.06), (0.17, 0.09), (0.15, 0.3), (0.16, 0.33), (0.13, 0.38), (0.09, 0.75), (0.1, 0.78), (0.1, 0.82), (0.065, 0.86), (0.05, 3.9), (0.065, 3.92), (0.065, 3.98), (0.045, 4.0), (0.04, 4.55), (0, 4.56)], sides=20, **green)
    for z in (0.33, 0.8, 3.95):
        k.ring((0, 0, z), (0, 0, 1), 0.165 if z < 0.5 else 0.102 if z < 1 else 0.066, 0.008, 24, 6, **gold)
    k.lathe([(0.03, 4.54), (0.045, 4.58), (0.02, 4.63), (0.035, 4.68), (0.0, 4.8)], sides=12, **gold)
    for s in (-1, 1):
        k.sweep([(0, 0, 4.42), (s * 0.3, 0, 4.5), (s * 0.55, 0, 4.42)], 0.02, 8, bend=0.2, **green)
        k.ring((s * 0.18, 0, 4.24), (0, 1, 0), 0.13, 0.012, 20, 6, **green)
        k.ball((s * 0.18, 0, 4.24), 0.03, 8, **gold)
        # The lantern: glass between a roof and a foot, held by thin bars
        k.lathe([(0.0, 4.41), (0.05, 4.4), (0.2, 4.33), (0.205, 4.31), (0.0, 4.31)], (s * 0.55, 0, 0), 16, **green)
        k.lathe([(0.11, 3.93), (0.15, 4.02), (0.165, 4.15), (0.16, 4.31)], (s * 0.55, 0, 0), 20, material=GLOW, **shine("#ffd7a0", 9))
        k.lathe([(0.0, 3.86), (0.04, 3.87), (0.12, 3.92), (0.12, 3.945), (0.0, 3.945)], (s * 0.55, 0, 0), 16, **green)
        for i in range(6):
            a = i * math.pi / 3
            k.sweep([(s * 0.55 + r * math.cos(a), r * math.sin(a), z) for r, z in ((0.116, 3.93), (0.156, 4.02), (0.171, 4.15), (0.166, 4.32))], 0.006, 5, caps=False, **green)
    for z in (2.42, 3.72):
        k.sweep([(-0.04, 0, z), (-0.58, 0, z)], 0.012, 8, **green)
        k.ball((-0.59, 0, z), 0.02, 8, **gold)
    for side, name in ((-1, "banner_old_a"), (1, "banner_old_b")):
        near, far = -0.1, -0.52
        l, r = (near, far) if side < 0 else (far, near)
        k.art(name, (l, side * 0.004, 2.44), (r, side * 0.004, 2.44), (r, side * 0.004, 3.7), (l, side * 0.004, 3.7), bright=1.0, rough=0.6)
    return k


def lens(k, center, slot, r=0.15):
    """A signal light with its visor, facing north"""
    x, y, z = center
    disc = [(r * math.cos(a), r * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 33)[:-1]]
    k.cut([disc], (x + 0.004, y, z), (0, -1, 0), (0, 0, 1), material=slot, uv=(0, 0, 1, 1), ids=(1, 0))
    k.lathe([(r + 0.016, 0), (r + 0.016, 0.02), (r, 0.022), (r, 0.004)], (x, y, z), 32, (1, 0, 0), **BLACK)
    # The visor is a tube, open below, longer at the top
    arc = np.radians(np.linspace(-35, 215, 26))
    ring = np.stack((np.zeros(26), -np.cos(arc), np.sin(arc)), 1)
    reach = 0.05 + 0.15 * np.clip(np.sin(arc) * 0.75 + 0.45, 0, 1)
    for radius, sign in ((r + 0.014, 1), (r + 0.009, -1)):
        back = np.array(center) + ring * radius
        front = back + np.stack((reach, 0 * reach, 0 * reach), 1)
        quads = [t for i in range(25) for t in ((i, i + 1, i + 27), (i, i + 27, i + 26))]
        k.add(PAINT, np.concatenate((back, front)), np.concatenate((ring, ring)) * sign, (0, 0), quads, **BLACK)
        k._face_outward(PAINT, 52, quads)


def signal_car():
    """Horizontal traffic light. Its lights shine north (+x), the arm reaches west (-y), which is to the right for a driver who
    looks at it. The pole stands on the driver's left sidewalk."""
    k = Kit()
    grey = paint("#8e9391", 0.42, 0.45, 0.5)
    k.soft_box((0, 0, 0), (0.44, 0.44, 0.03), 0.008, **grey)
    bolts(k, 0.17, 0.17, 0.03, 0.018)
    k.lathe([(0.13, 0.03), (0.12, 0.5), (0.085, 6.3), (0.09, 6.31), (0.09, 6.34), (0, 6.37)], sides=20, **grey)
    k.sweep([(0, 0, 5.55), (0, -1.2, 5.72), (0, -4.1, 5.8)], [0.06, 0.05, 0.035], 12, **grey)
    k.sweep([(0, 0, 6.2), (0, -2.1, 5.76)], 0.014, 6, **grey)
    for z in (5.55, 6.2):
        k.lathe([(0.1, z - 0.07), (0.112, z - 0.06), (0.112, z + 0.06), (0.1, z + 0.07)], sides=16, **grey)
    body = paint("#b9bdb8", 0.4, 0.1, 0.45)
    y, z = -3.35, 5.33
    k.soft_box((0.09, y, z), (0.17, 1.3, 0.42), 0.05, **body)
    k.soft_box((0.165, y, z + 0.03), (0.03, 1.22, 0.36), 0.012, **BLACK)
    for side in (0.42, -0.42):
        k.sweep([(0.05, y + side, 5.78), (0.05, y + side, z + 0.4)], 0.018, 8, **grey)
    for slot, side in (("M_LampGreen", 0.4), ("M_LampYellow", 0), ("M_LampRed", -0.4)):
        lens(k, (0.182, y + side, z + 0.21), slot)
    # Name of the crossing, hanging next to the lights
    k.soft_box((0.05, -1.55, 5.17), (0.06, 1.42, 0.37), 0.015, **grey)
    k.sign("crossing_name", (0.083, -1.55, 5.18), 1.38, 0.345, 1.2, 0.3)
    k.sign("crossing_name", (0.017, -1.55, 5.18), 1.38, 0.345, 1.2, 0.3, yaw=180)
    for side in (-0.45, 0.45):
        k.sweep([(0.05, -1.55 + side, 5.76), (0.05, -1.55 + side, 5.53)], 0.012, 6, **grey)
    # Control box, button, cable up the pole
    k.soft_box((-0.17, 0, 2.6), (0.2, 0.34, 0.62), 0.02, **body)
    k.sign("keep_clear", (-0.275, 0, 2.95), 0.16, 0.12, yaw=180)
    k.sweep([(-0.17, 0, 3.22), (-0.17, 0, 3.4), (-0.1, 0, 3.6), (-0.095, 0, 5.4)], 0.016, 6, bend=0.1, **BLACK)
    k.soft_box((0.0, 0.15, 1.02), (0.13, 0.09, 0.2), 0.015, **paint("#e0b400", 0.35, 0, 0.35))
    k.sign("push_button", (0.0, 0.198, 1.03), 0.12, 0.17, 1.5, yaw=90)
    k.lathe([(0.128, 1.45), (0.128, 2.05)], sides=20, uv=piece("tiger", (0, 0, 1, 1)), material=ART, ids=(0, 0.4))
    return k


def walker(k, slot, y, z, red):
    """The lit figure of a pedestrian light, about 24 cm high: standing (red) or walking (green), facing north"""
    head = [(0.026 * math.cos(a) + (0 if red else 0.012), 0.098 + 0.026 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 17)[:-1]]
    if red:
        body = [(-0.045, 0.062), (0.045, 0.062), (0.058, 0.05), (0.058, -0.03), (0.042, -0.03), (0.042, 0.035), (0.034, 0.035), (0.034, -0.125), (0.004, -0.125), (0.004, -0.025), (-0.004, -0.025), (-0.004, -0.125), (-0.034, -0.125), (-0.034, 0.035), (-0.042, 0.035), (-0.042, -0.03), (-0.058, -0.03), (-0.058, 0.05)]
    else:
        body = [(-0.012, 0.066), (0.03, 0.066), (0.05, 0.05), (0.082, 0.012), (0.07, 0.0), (0.038, 0.032), (0.03, -0.022), (0.056, -0.066), (0.07, -0.122), (0.044, -0.126), (0.03, -0.076), (0.004, -0.036), (-0.018, -0.076), (-0.062, -0.12), (-0.082, -0.102), (-0.042, -0.06), (-0.022, -0.014), (-0.022, 0.026), (-0.05, 0.0), (-0.054, -0.03), (-0.072, -0.028), (-0.068, 0.012)]
    for ring in (head, body):
        k.cut([ring], (0.137, y, z), (0, -1, 0), (0, 0, 1), material=slot, ids=(1, 0))


def signal_walk():
    """Pedestrian light. The figures shine north (+x)."""
    k = Kit()
    grey = paint("#8e9391", 0.42, 0.45, 0.5)
    body = paint("#b9bdb8", 0.4, 0.1, 0.45)
    k.soft_box((0, 0, 0), (0.26, 0.26, 0.02), 0.006, **grey)
    bolts(k, 0.095, 0.095, 0.02)
    k.lathe([(0.07, 0.02), (0.057, 0.12), (0.055, 3.35), (0, 3.37)], sides=16, **grey)
    k.soft_box((0.02, -0.33, 2.42), (0.2, 0.44, 0.84), 0.03, **body)
    for z in (2.5, 3.18):
        k.soft_box((0.0, -0.09, z), (0.05, 0.12, 0.05), 0.008, **grey)
    for z in (2.46, 2.86):
        k.soft_box((0.124, -0.33, z), (0.014, 0.37, 0.36), 0.01, **BLACK)
        # Flat visor on three sides
        k.soft_box((0.2, -0.33, z + 0.365), (0.17, 0.4, 0.012), 0.004, **BLACK)
        for side in (-0.195, 0.195):
            k.soft_box((0.17, -0.33 + side, z + 0.06), (0.11, 0.012, 0.31), 0.004, **BLACK)
    walker(k, "M_LampRed", -0.33, 3.04, True)
    walker(k, "M_LampGreen", -0.33, 2.64, False)
    k.soft_box((0.085, 0, 1.0), (0.09, 0.13, 0.2), 0.015, **paint("#e0b400", 0.35, 0, 0.35))
    k.sign("push_button", (0.132, 0, 1.01), 0.12, 0.17, 1.5)
    return k


def guard_rail():
    """2 m of white pipe fence. It runs from west to east (along y)."""
    k = Kit()
    white = paint("#d9dad5", 0.3, 0.05, 0.5)
    k.sweep([(0, -0.94, 0), (0, -0.94, 0.86), (0, 0.94, 0.86), (0, 0.94, 0)], 0.03, 12, bend=0.14, **white)
    for z in (0.32, 0.72):
        k.sweep([(0, -0.92, z), (0, 0.92, z)], 0.017, 8, caps=False, **white)
    for i in range(9):
        k.sweep([(0, -0.76 + i * 0.19, 0.32), (0, -0.76 + i * 0.19, 0.72)], 0.009, 6, caps=False, **white)
    for y in (-0.94, 0.94):
        k.lathe([(0.075, 0), (0.075, 0.012), (0.036, 0.03), (0.036, 0.05)], (0, y, 0), 14, **white)
        for x in (-0.031, 0.031):
            k.soft_box((x, y, 0.56), (0.006, 0.045, 0.09), 0.002, **paint("#ff7a18", 0.15, 0.2, 0.1))
    return k


def bollard():
    k = Kit()
    k.lathe([(0.085, 0), (0.085, 0.015), (0.062, 0.03), (0.06, 0.6), (0.066, 0.61), (0.066, 0.63), (0.06, 0.64), (0.06, 0.8), (0.05, 0.845), (0.02, 0.865), (0, 0.868)], sides=20, **DARK)
    k.lathe([(0.0615, 0.66), (0.0615, 0.75)], sides=20, **paint("#f4f4f0", 0.15, 0.3, 0.15))
    return k


def bottle(k, kind, at, name, start):
    """A can, a slim bottle or a big bottle with the picture around it"""
    look = dict(uv=piece(name), start=start, material=ART, ids=(0.75, 0.2), sides=12)
    if kind == 0:
        k.lathe([(0.027, 0), (0.033, 0.008), (0.033, 0.112), (0.027, 0.12)], at, **look)
        k.lathe([(0.027, 0.12), (0.026, 0.117), (0, 0.117)], at, 12, **STEEL)
    else:
        high, r = (0.2, 0.031) if kind == 1 else (0.215, 0.036)
        k.lathe([(r * 0.9, 0), (r, 0.01), (r, high * 0.66)], at, **look)
        k.lathe([(r, high * 0.66), (r * 0.72, high * 0.8), (0.013, high * 0.88), (0.013, high * 0.9)], at, 12, material=ART, uv=piece(name, (0, 0.3, 0.02, 0.34)), ids=(0.6, 0.15))
        k.lathe([(0.0155, high * 0.9), (0.0155, high * 0.985), (0, high)], at, 10, **paint("#e8e8e8", 0.3, 0, 0))


def vending(letter):
    """A drinks machine, 1.83 m high. The light comes from the window, the header and the door."""
    k = Kit()
    dice = random.Random("vending" + letter)
    wide, deep = {"a": (1.16, 0.74), "b": (1.02, 0.7), "c": (1.3, 0.78)}[letter]
    body = {"a": paint("#e4e8ea", 0.25, 0, 0.3), "b": paint("#c01218", 0.22, 0, 0.3), "c": paint("#efe7da", 0.25, 0, 0.35)}[letter]
    light = {"a": "#e8f5ff", "b": "#fff4e0", "c": "#fff0dc"}[letter]
    front, column = deep / 2, 0.2
    back = front - 0.17
    low, high = 0.93, 1.63  # the window
    k.soft_box((back / 2 - deep / 4, 0, 0.06), (back + deep / 2, wide, 1.77), 0.015, **body)
    left, right = wide / 2 - 0.045, -wide / 2 + column  # of the window, y runs to the viewer's left
    middle, span = (left + right) / 2, left - right
    # Door, frame and column around the window
    k.soft_box((front - 0.085, 0, 0.12), (0.17, wide, low - 0.12), 0.018, **body)
    k.soft_box((front - 0.085, 0, high), (0.17, wide, 1.83 - high), 0.018, **body)
    k.soft_box((front - 0.085, wide / 2 - 0.0225, low - 0.01), (0.17, 0.045, high - low + 0.02), 0.01, **body)
    k.soft_box((front - 0.085, -wide / 2 + column / 2, low - 0.01), (0.17, column, high - low + 0.02), 0.01, **body)
    k.quad(GLOW, (back + 0.001, left, low), (back + 0.001, right, low), (back + 0.001, right, high), (back + 0.001, left, high), **shine(light, 1.5))
    k.box(GLOW, (front - 0.05, middle, high - 0.014), (0.04, span - 0.02, 0.012), **shine(light, 14))
    rows = 3
    step = (high - low) / rows
    count = int(span / 0.0805)
    for row in range(rows):
        z = low + row * step
        k.soft_box((back + 0.07, middle, z), (0.14, span, 0.02), 0.003, **paint("#dfe3e6", 0.25, 0.1, 0.1))
        k.sign("vend_price", (back + 0.145, middle, z - 0.004), span, 0.036, 2.6)
        kind = 0 if row == 0 and letter != "a" else dice.choice((1, 2)) if row else 1
        names = [dice.randrange(16) for _ in range(count)]
        for i in range(count):
            # Popular drinks stand there twice or three times
            name = names[i - 1] if i and dice.random() < 0.45 else names[i]
            names[i] = name
            if dice.random() < 0.3:
                kind = 0 if row == 0 else dice.choice((0, 1, 2))
            bottle(k, kind, (back + 0.085, left - (i + 0.5) * span / count, z + 0.02), f"drink_{name}", dice.uniform(-105, -75))
    # A pane that only shows as its frame
    for y in (left, right):
        k.box(PAINT, (front + 0.001, y, low), (0.006, 0.012, high - low), **BLACK)
    for z in (low - 0.006, high - 0.006):
        k.box(PAINT, (front + 0.001, middle, z), (0.006, span, 0.012), **BLACK)
    k.sign("vend_head_" + letter, (front + 0.003, 0, high + 0.025), wide - 0.05, 0.155, 3.2, 0.2)
    k.sign("vend_low_" + letter, (front + 0.003, (left + right) / 2, 0.43), span - 0.04, 0.45, 2.0, 0.2)
    k.sign("vend_column", (front + 0.003, -wide / 2 + column / 2 - 0.005, 0.86), column - 0.03, 0.66, 2.2, 0.3)
    # Where the drink falls out
    k.soft_box((front + 0.004, middle, 0.17), (0.02, span * 0.72, 0.2), 0.008, **DARK)
    k.soft_box((front + 0.012, middle, 0.185), (0.016, span * 0.66, 0.15), 0.006, **paint("#30343a", 0.2, 0.2, 0.1))
    k.soft_box((front + 0.002, -wide / 2 + column / 2, 0.52), (0.02, 0.11, 0.09), 0.006, **BLACK)
    for i in range(7):
        k.soft_box((-deep / 2 + 0.2, wide / 2 + 0.001, 0.25 + i * 0.04), (0.26, 0.006, 0.02), 0.002, **DARK)
    for sx in (-1, 1):
        for sy in (-1, 1):
            k.lathe([(0.03, 0), (0.03, 0.07)], (sx * (deep / 2 - 0.08), sy * (wide / 2 - 0.09), 0), 8, **ZINC)
    k.soft_box((0, 0, 0.0), (deep - 0.06, wide - 0.06, 0.045), 0.006, **CONCRETE)
    k.sign("no_bikes", (0.02, wide / 2 + 0.002, 1.1), 0.16, 0.24, yaw=90)
    k.sign("keep_clear", (0.06, -wide / 2 - 0.002, 1.2), 0.2, 0.15, yaw=-90)
    return k


# Where cables hang on a utility pole: distance to the side of the street line, height, thickness of the cable
WIRES = [(-0.8, 11.02, 0.011), (0.0, 11.02, 0.011), (0.8, 11.02, 0.011), (-0.5, 9.95, 0.014), (0.5, 9.95, 0.014), (0.2, 7.15, 0.034), (0.2, 6.75, 0.026), (-0.2, 6.95, 0.018), (-0.2, 6.6, 0.018), (0.22, 6.35, 0.022)]


def utility_pole(kind):
    """11.5 m concrete pole. The cables run from west to east (along y). kind: "plain", "power" (with transformers) or "lamp" (light above
    the street to the north: x 1.55, z 5.6)"""
    k = Kit()
    concrete = paint("#8a877e", 0.75, 0, 0.7)
    k.lathe([(0.0, 0), (0.185, 0), (0.105, 11.5), (0.0, 11.52)], sides=24, **concrete)
    k.lathe([(0.188, 0.5), (0.179, 1.85)], sides=24, uv=piece("tiger", (0, 0, 1, 1)), material=ART, ids=(0, 0.45))
    for i in range(18):  # climbing steps
        z = 2.3 + i * 0.4
        side = 1 if i % 2 else -1
        k.sweep([(0, side * 0.1, z), (0, side * 0.31, z), (0, side * 0.31, z + 0.03)], 0.009, 6, **ZINC)
    # Crossarms with insulators
    for z, half in ((10.85, 0.95), (9.8, 0.65)):
        k.soft_box((0.0, 0.14, z), (half * 2, 0.075, 0.075), 0.006, **ZINC)
        for s in (-1, 1):
            k.sweep([(s * half * 0.62, 0.14, z), (s * 0.05, 0.12, z - 0.45)], 0.016, 6, **ZINC)
        k.lathe([(0.13, z - 0.03), (0.135, z), (0.135, z + 0.07), (0.13, z + 0.1)], sides=16, **ZINC)
    porcelain = paint("#d8d4c8", 0.12, 0, 0.35)
    for x, z, _ in WIRES[:5]:
        base = z - 0.13
        k.lathe([(0.012, base), (0.012, base + 0.03), (0.045, base + 0.035), (0.05, base + 0.05), (0.03, base + 0.06), (0.043, base + 0.075), (0.045, base + 0.09), (0.024, base + 0.105), (0.03, base + 0.12), (0.03, base + 0.14), (0, base + 0.15)], (x, 0.14, 0), 12, **porcelain)
    # Telephone and data cables hang on clamps, with black splice boxes
    for x, z, r in WIRES[5:]:
        k.sweep([(x * 0.55, 0, z + 0.07), (x, 0, z + 0.05), (x, 0, z)], 0.009, 6, **ZINC)
        k.lathe([(0.0, -0.05), (r + 0.012, -0.05), (r + 0.012, 0.05), (0, 0.05)], (x, 0, z), 8, (0, 1, 0), **ZINC)
    k.sweep([(0.2, 0.38, 7.15), (0.2, 0.95, 7.13)], [0.075, 0.075], 12, **BLACK)
    k.sweep([(-0.2, -0.85, 6.93), (-0.2, -0.45, 6.94)], 0.06, 12, **BLACK)
    k.soft_box((0.27, 0, 5.75), (0.16, 0.34, 0.46), 0.02, **paint("#5d6266", 0.45, 0.2, 0.5))
    for i in range(3):  # coils of spare cable
        k.ring((0.22 + 0.028 * i, -0.02, 4.75 - 0.05 * i), (1, 0, 0), 0.25 + 0.012 * i, 0.011, 28, 6, **BLACK)
    for y, top in ((0.13, 9.8), (-0.13, 6.8)):
        k.sweep([(-0.1, y, 0.02), (-0.1, y, 3.4), (-0.07, y * 0.9, top)], 0.026, 8, **(ZINC if y > 0 else paint("#2b2d30", 0.5, 0, 0.4)))
    for z in (1.98, 3.2, 5.2, 7.3):
        r = 0.187 - 0.007 * z
        k.lathe([(r, z), (r + 0.006, z + 0.002), (r + 0.006, z + 0.03), (r, z + 0.032)], sides=20, **ZINC)
    k.sign("pole_plate", (0.182, 0, 2.05), 0.16, 0.4)
    for side, name in ((90, "pole_ad_a"), (-90, "pole_ad_b")):
        s = 1 if side > 0 else -1
        k.soft_box((0, s * 0.19, 2.5), (0.36, 0.03, 1.12), 0.004, **WHITE)
        k.sign(name, (0, s * 0.207, 2.52), 0.35, 1.07, yaw=side)
    if kind == "power":
        tank = paint("#9da19e", 0.4, 0.25, 0.65)
        k.soft_box((0, 0.16, 8.02), (1.5, 0.08, 0.08), 0.006, **ZINC)
        k.soft_box((0, 0.16, 8.95), (1.5, 0.08, 0.08), 0.006, **ZINC)
        for s in (-1, 1):
            at = (s * 0.52, -0.06, 0)
            k.lathe([(0, 8.0), (0.25, 8.0), (0.27, 8.03), (0.27, 8.78), (0.285, 8.79), (0.285, 8.83), (0.24, 8.88), (0.0, 8.92)], at, 24, **tank)
            for a in range(12):
                t = a * math.pi / 6
                k.soft_box((s * 0.52 + 0.285 * math.cos(t), -0.06 + 0.285 * math.sin(t), 8.12), (0.05, 0.008, 0.55), 0.002, math.degrees(t), **tank)
            for i, x in enumerate((-0.1, 0.1)):
                k.lathe([(0.02, 8.86), (0.035, 8.9), (0.02, 8.93), (0.035, 8.96), (0.02, 8.99), (0.03, 9.03), (0.0, 9.06)], (s * 0.52 + x, -0.06, 0), 10, **porcelain)
                k.sweep([(s * 0.52 + x, -0.06, 9.05), (s * 0.52 + x, 0.0, 9.35), (s * (0.5 if i else 0.75), 0.14, 9.62 if i else 10.2), (s * (0.5 if i else 0.8), 0.14, 9.9 if i else 10.95)], 0.009, 5, bend=0.2, **BLACK)
            k.sign("keep_clear", (s * 0.52 + 0.275, -0.06, 8.35), 0.2, 0.15)
    if kind == "lamp":
        k.sweep([(0.1, 0, 5.2), (0.7, 0, 5.62), (1.25, 0, 5.72)], 0.024, 8, bend=0.3, **ZINC)
        k.soft_box((1.52, 0, 5.66), (0.62, 0.2, 0.09), 0.035, **paint("#b9bdb8", 0.4, 0.2, 0.5))
        k.box(GLOW, (1.55, 0, 5.648), (0.46, 0.15, 0.014), faces="bnsew", **shine("#eaf4ff", 16))
    return k


def cable(k, a, b, sag, r, sides=5, pieces=14, look=BLACK):
    """A cable that hangs from a to b"""
    a, b = np.array(a, "f8"), np.array(b, "f8")
    t = np.linspace(0, 1, pieces + 1)[:, None]
    points = a + (b - a) * t
    points[:, 2] -= sag * 4 * (t * (1 - t))[:, 0]  # a parabola is as good as a catenary at this sag
    k.sweep(points, r, sides, caps=False, **look)


# ---- Models from Poly Haven ----

def read_model(folder, spread=True):
    """{node name: [(material name, points, normals, uv, triangles), ...]} of a glTF file in our axes, with the model's front to the north.
    spread: keep the positions of the nodes. Without, every piece of a modular set stays at its own origin."""
    folder = ASSETS / "props" / folder
    file = next(folder.glob("*.gltf"))
    g = json.loads(file.read_text())
    data = [(folder / b["uri"]).read_bytes() for b in g["buffers"]]

    def numbers(index):
        a = g["accessors"][index]
        view = g["bufferViews"][a["bufferView"]]
        kind = {5121: "u1", 5123: "<u2", 5125: "<u4", 5126: "<f4"}[a["componentType"]]
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[a["type"]]
        size = np.dtype(kind).itemsize * width
        start, stride = view.get("byteOffset", 0) + a.get("byteOffset", 0), view.get("byteStride", size)
        raw = np.frombuffer(data[view["buffer"]], "u1", stride * (a["count"] - 1) + size, start)
        rows = np.lib.stride_tricks.as_strided(raw, (a["count"], size), (stride, 1))
        return np.ascontiguousarray(rows).view(kind).reshape(a["count"], width)

    result = {}
    for node in g["nodes"]:
        if "mesh" not in node:
            continue
        x, y, z, w = node.get("rotation", (0, 0, 0, 1))
        m = np.array(((1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)), (2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)), (2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y))))
        scale = np.array(node.get("scale", (1, 1, 1)))
        parts = []
        for p in g["meshes"][node["mesh"]]["primitives"]:
            points = numbers(p["attributes"]["POSITION"]).astype("f8") * scale @ m.T + (node.get("translation", (0, 0, 0)) if spread else 0)
            normals = numbers(p["attributes"]["NORMAL"]).astype("f8") @ m.T
            # glTF: x right, y up, front to +z. Here: x north (front), y east, z up. That is a turn, so triangles keep their order in save().
            points, normals = (np.stack((v[:, 2], -v[:, 0], v[:, 1]), 1) for v in (points, normals))
            parts.append((g["materials"][p["material"]]["name"], points, normals, numbers(p["attributes"]["TEXCOORD_0"]).astype("f8"), numbers(p["indices"]).reshape(-1, 3).astype("i8")))
        result[node["name"]] = parts
    return result


def model(folder, nodes=None, spread=True, move=(0, 0, 0), skip=()):
    """The nodes of a Poly Haven model as one Kit. Material x gets the slot M_Prop_x."""
    k = Kit()
    for name, parts in read_model(folder, spread).items():
        if nodes is None or name in nodes:
            for material, p, n, uv, t in parts:
                if material not in skip:
                    k.add("M_Prop_" + material, p + np.array(move), n, uv, t)
    return k


UP = ((0, 0, -1), (0, 1, 0), (1, 0, 0))  # for Kit.turned: what pointed to the front points up


def aircon(rusted):
    """Poly Haven's outdoor unit without its see-through fan cover, which would need a masked material. Rings of wire do it instead."""
    end = "_rusted" if rusted else ""
    k = model("exterior_aircon_unit", ["exterior_aircon_unit" + end], move=(0.22, 0.5 if rusted else -0.5, 0.32), skip=(f"exterior_aircon_unit{end}_02",))
    wire = paint("#8d8b80" if not rusted else "#5d4a38", 0.5, 0.3, 0.6)
    y, z = 0.06, 0.68
    k.cut([[(0.27 * math.cos(a), 0.215 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 25)[:-1]]], (0.262, y, z), (0, -1, 0), (0, 0, 1), **BLACK)
    for i in range(5):
        a = i * 2 * math.pi / 5
        blade = [(0.04 * math.cos(a), 0.04 * math.sin(a)), (0.19 * math.cos(a - 0.25), 0.19 * math.sin(a - 0.25)), (0.2 * math.cos(a + 0.3), 0.2 * math.sin(a + 0.3)), (0.05 * math.cos(a + 0.9), 0.05 * math.sin(a + 0.9))]
        k.cut([blade], (0.268, y, z), (0, -1, 0), (0, 0, 1), **paint("#3a3c3e", 0.4, 0, 0.5))
    for i in range(8):
        k.ring((0.375, y, z), (1, 0, 0), 0.03 + i * 0.028, 0.0025, 28, 4, **wire)
    for i in range(4):
        a = i * math.pi / 4
        k.sweep([(0.372, y + 0.235 * math.cos(a), z + 0.235 * math.sin(a)), (0.372, y - 0.235 * math.cos(a), z - 0.235 * math.sin(a))], 0.003, 4, caps=False, **wire)
    return k


def ac_wall(rusted):
    """An outdoor unit on brackets at a wall, with its insulated pipes up the wall. The bracket's foot is at z 0."""
    k = Kit()
    k.append(aircon(rusted), (0.08, 0, 0.05))
    for y in (-0.27, 0.3):
        k.soft_box((0.27, y, 0.01), (0.5, 0.045, 0.045), 0.004, **ZINC)
        k.soft_box((0.025, y, -0.3), (0.045, 0.045, 0.34), 0.004, **ZINC)
        k.sweep([(0.04, y, -0.27), (0.46, y, 0.02)], 0.012, 6, **ZINC)
    cover = paint("#cfc8b4", 0.45, 0, 0.65)
    k.sweep([(0.2, -0.36, 0.42), (0.2, -0.5, 0.42), (0.05, -0.5, 0.5), (0.05, -0.5, 2.3), (-0.05, -0.5, 2.42)], 0.036, 10, bend=0.1, **cover)
    k.sweep([(0.2, -0.36, 0.36), (0.16, -0.46, 0.3), (0.03, -0.46, 0.1), (0.03, -0.44, -1.4)], 0.012, 6, bend=0.08, **paint("#9a9a92", 0.6, 0, 0.6))
    for z in (0.9, 1.6, 2.2):
        k.soft_box((0.05, -0.5, z), (0.09, 0.1, 0.018), 0.003, **ZINC)
    return k


def duct_wall():
    """A kitchen exhaust duct from Poly Haven's pieces: 10.6 m up a back wall. The outlet starts at z 2.5 and looks north."""
    k = Kit()
    name = "modular_airduct_rectangular_01_"

    def part(piece_name):
        return model("modular_airduct_rectangular_01", [name + piece_name], spread=False)

    x, z = 0.36, 3.2
    k.turned(part("bend_01"), ((0, 0, 1), (0, 1, 0), (-1, 0, 0)), (x, 0, z))
    k.turned(part("vent_01"), np.eye(3), (x + 0.37, 0, z - 0.37))
    tall = part("tripple_01")
    for i in range(5):
        k.turned(tall, UP, (x, 0, z + i * 1.8))
        k.turned(part("brace_01"), UP, (x, 0, z + 0.2 + i * 1.8))
        for y in (-0.36, 0.36):
            k.soft_box((0.18, y, z + 0.18 + i * 1.8), (0.36, 0.04, 0.04), 0.004, **ZINC)
    top = z + 9.0
    k.turned(part("bend_01"), ((0, 0, 1), (0, -1, 0), (1, 0, 0)), (x, 0, top))
    k.turned(part("vent_02"), np.eye(3), (x + 0.37, 0, top + 0.37))
    return k


def pipes_wall():
    """Industrial pipes on a wall, 2.1 m wide"""
    k = Kit()
    k.append(model("modular_industrial_pipes_01"), (0.13, 0, 1.05))
    return k


def cables_wall():
    """Conduits with junction boxes, 3.7 m up a wall"""
    k = Kit()
    z = 1.2
    for piece_name, high in (("cable_box_double", 0.2), ("cable_double_alt_long", 0.6), ("cable_double_alt_long", 0.6), ("cable_box_4way", 0.2), ("cable_double_alt_long", 0.6), ("cable_double_alt_long", 0.6), ("cable_double_alt_long", 0.6), ("cable_box_double", 0.2)):
        k.append(model("modular_electric_cables", [piece_name], spread=False), (0, 0, z))
        z += high
    return k


def wooden_pole():
    """Poly Haven's old wooden pole with its crossarms and fuses, 7 m"""
    k = model("modular_electricity_poles", ["pole_large"], spread=False)
    for piece_name, z in (("cap", 7.0), ("connection_large_01", 6.6), ("connection_small_01", 5.7), ("insulators_large", 6.6), ("insulators_small", 5.7), ("fuse_02", 5.0), ("connection_single_01", 4.3)):
        k.append(model("modular_electricity_poles", [piece_name], spread=False), (0, 0, z))
    return k


def wall_lamp():
    k = model("street_lamp_02", skip=("street_lamp_02_glass", "street_lamp_02_bulb"), move=(0, 0, 0.39))
    k.lathe([(0.0, 0.98), (0.09, 0.99), (0.15, 1.06), (0.155, 1.18), (0.12, 1.27)], (0.615, 0, 0), 20, material=GLOW, **shine("#ffcf90", 7))
    return k


def camera():
    k = model("security_camera_01", skip=("security_camera_01_glass",), move=(0.3, 0, 0.02))
    k.soft_box((0.498, 0, 0.16), (0.006, 0.1, 0.1), 0.002, **paint("#020204", 0.03, 0, 0))
    k.box(GLOW, (0.502, 0.035, 0.17), (0.002, 0.006, 0.006), faces="n", **shine("#ff1a10", 14, 1))
    return k


def trash_pile():
    """Bags for the morning's collection, with a crate and a box"""
    k = Kit()
    bag = model("trashbag")
    for x, y, z, yaw, scale in ((0, 0, 0, 20, 1.1), (0.1, 0.52, 0, 140, 1.0), (-0.05, -0.5, 0, 250, 1.15), (0.42, 0.24, 0, 80, 0.85), (0.02, 0.22, 0.42, 310, 0.95), (0.45, -0.3, 0, 200, 0.9)):
        k.append(bag, (x + 0.3, y, z), yaw, scale)
    k.append(model("cardboard_box_01"), (0.35, 0.95, 0), 24, 1.1)
    k.append(model("plastic_crate_02"), (0.28, -1.0, 0), 4)
    k.append(model("plastic_crate_02"), (0.27, -0.99, 0.24), 11)
    return k


def crate_stack():
    k = Kit()
    crate = model("plastic_crate_01")
    for x, y, z, yaw in ((0.2, 0, 0, 0), (0.21, 0, 0.255, 3), (0.2, 0.01, 0.51, -4), (0.2, -0.46, 0, 6), (0.19, -0.45, 0.255, -2), (0.22, 0.45, 0, 8)):
        k.append(crate, (x, y, z), yaw)
    return k


MODELS = {  # single models: asset name -> how to read it. Their front looks north, their foot stands on the ground.
    "WetFloorSign_01": {}, "cardboard_box_01": {}, "concrete_road_barrier": {}, "covered_car": {}, "korean_public_payphone_01": {}, "metal_stool_01": {},
    "metal_trash_can": {"nodes": ["metal_trash_can" + e for e in ("", "_lid", "_handle_left", "_handle_right")], "move": (0, 0.5, 0)},
    "metal_trash_can_rust": {"folder": "metal_trash_can", "nodes": ["metal_trash_can_rust" + e for e in ("", "_lid", "_handle_left", "_handle_right")], "move": (0, -0.5, 0)},
    "modular_fire_escape": {"move": (0.78, 0, 6.05)}, "planter_box_01": {}, "plastic_crate_01": {}, "plastic_crate_02": {}, "potted_plant_04": {},
    "rollershutter_door": {"nodes": ["rollershutter_door"]}, "rollershutter_door_graffiti": {"folder": "rollershutter_door", "nodes": ["rollershutter_door_graffiti"], "spread": False},
    "rollershutter_window_01": {"nodes": ["rollershutter_window_01"]}, "rollershutter_window_01_graffiti": {"folder": "rollershutter_window_01", "nodes": ["rollershutter_window_01_graffiti"], "spread": False},
    "street_rat": {}, "trashbag": {}, "utility_box_01": {}, "utility_box_02": {}}


def make_models():
    meshes = {f"SM_{name}": lambda name=name, how=how: model(how.get("folder", name), how.get("nodes"), how.get("spread", True), how.get("move", (0, 0, 0))) for name, how in MODELS.items()}
    meshes |= {"SM_exterior_aircon_unit": lambda: aircon(False), "SM_exterior_aircon_unit_rusted": lambda: aircon(True), "SM_modular_airduct_rectangular_01": duct_wall, "SM_modular_electric_cables": cables_wall,
               "SM_modular_electricity_poles": wooden_pole, "SM_modular_industrial_pipes_01": pipes_wall, "SM_street_lamp_02": wall_lamp, "SM_security_camera_01": camera}
    return meshes


def make_pictures():
    """Poly Haven's pictures as Unreal wants them: the normal map's green runs the other way there."""
    found = {}
    for folder in sorted((ASSETS / "props").iterdir()):
        g = json.loads(next(folder.glob("*.gltf")).read_text())

        def file(index):
            return folder / g["images"][g["textures"][index]["source"]]["uri"]

        for m in g["materials"]:
            look = m["pbrMetallicRoughness"]
            if m["name"].endswith(("_glass", "_bulb")) or "metallicRoughnessTexture" not in look or m["name"] in found:
                continue
            normal = OUT / "pictures" / f"T_{m['name']}_n.png"
            if not normal.exists():
                normal.parent.mkdir(exist_ok=True)
                r, green, b = Image.open(file(m["normalTexture"]["index"])).convert("RGB").split()
                Image.merge("RGB", (r, green.point(lambda v: 255 - v), b)).save(normal)
            found[m["name"]] = {"color": str(file(look["baseColorTexture"]["index"])), "normal": str(normal), "masks": str(file(look["metallicRoughnessTexture"]["index"])),
                                "size": 512 if any(w in m["name"] for w in SMALL) else 1024}
    return found


# ---- Plants ----

def leaf_look(color, dirt=0.0):
    return {"ids": (0.45, 0), "tint": (*tint(color), dirt)}


def tree(seed, kind, high, lights=False):
    """A street tree of `high` meters: a ginkgo in its yellow autumn leaves or a zelkova in dark green. Real leaves instead of masked
    pictures, because Nanite draws many small triangles faster than see-through ones. lights: winter illumination around trunk and limbs."""
    k = Kit()
    dice = np.random.default_rng(seed)
    ginkgo = kind == "ginkgo"
    bark = paint("#4a4038" if ginkgo else "#5a5148", 0.8, 0, 0.5)
    wood, tips = [], []

    def grow(start, way, length, radius, level):
        """One limb, a little crooked, and the smaller ones that leave it"""
        steps = 7 if level == 0 else 5
        points, d = [np.array(start, "f8")], np.array(way, "f8")
        for _ in range(steps):
            d = d + dice.normal(0, 0.05 + 0.05 * level, 3) + np.array((0, 0, 0.05 if ginkgo else 0.03 * level))
            d /= np.linalg.norm(d)
            points.append(points[-1] + d * length / steps)
        radii = radius * np.linspace(1, 0.55 if level < 2 else 0.25, steps + 1)
        k.sweep(points, radii, (12, 8, 5, 4)[level], caps=False, **bark)
        wood.append((points, radii, level))
        if level >= 2:
            tips.extend(points[1:])
        if level == 3:
            return
        count = ((11 if ginkgo else 7), 5, 3)[level]
        for i in range(count):
            t = (0.36 + 0.62 * i / count) if level == 0 else 0.3 + 0.7 * (i + 0.5) / count
            if level == 0 and not ginkgo:
                t = 0.62 + 0.36 * i / count
            at = t * steps
            j = min(int(at), steps - 1)
            p = points[j] + (points[j + 1] - points[j]) * (at - j)
            around = i * 2.4 + dice.uniform(-0.4, 0.4)
            side = np.array((math.cos(around), math.sin(around), 0))
            lift = dice.uniform(0.35, 0.75) if ginkgo else dice.uniform(0.75, 1.25) if level == 0 else dice.uniform(0.1, 0.6)
            new = d * 0.35 * (level > 0) + side + np.array((0, 0, lift))
            size = length * ((0.30 if ginkgo else 0.62) * (1.15 - 0.55 * t if ginkgo else 1) if level == 0 else 0.55) * dice.uniform(0.8, 1.2)
            grow(p, new / np.linalg.norm(new), size, radii[j] * (0.42 if level == 0 and ginkgo else 0.55), level + 1)

    grow((0, 0, -0.05), (0.01, 0, 1), high * (0.93 if ginkgo else 0.62), 0.15, 0)
    k.lathe([(0.24, -0.02), (0.18, 0.12), (0.155, 0.4)], sides=12, **bark)

    # Leaves around the thin twigs. Their normals lean outward, so that the whole crown is shaded like one round body.
    tips = np.array(tips)
    middle = np.array((0, 0, tips[:, 2].mean() - 0.6))
    count = 5200 if ginkgo else 5600
    at = tips[dice.integers(0, len(tips), count)] + dice.normal(0, 0.13 if ginkgo else 0.17, (count, 3))
    at = at[at[:, 2] > 2.5]
    count = len(at)
    outward = at - middle
    outward /= np.linalg.norm(outward, axis=1, keepdims=True)
    face = outward * 0.6 + dice.normal(0, 0.6, (count, 3)) + (0, 0, 0.35)
    face /= np.linalg.norm(face, axis=1, keepdims=True)
    stem = np.cross(face, dice.normal(0, 1, (count, 3)))
    stem = stem / np.linalg.norm(stem, axis=1, keepdims=True) + (0, 0, -0.5)  # hangs down, heavy with rain
    stem -= face * np.einsum("ij,ij->i", stem, face)[:, None]
    stem /= np.linalg.norm(stem, axis=1, keepdims=True)
    side = np.cross(face, stem)
    size = dice.uniform(0.085, 0.135, count)[:, None]
    if ginkgo:  # a fan with a notch
        shape = ((0, 0, 0), (0.62, 0.72, 0.1), (0.2, 1.0, 0), (0, 0.82, 0.04), (-0.2, 1.0, 0), (-0.62, 0.72, 0.1))
        fan = ((0, 1, 2), (0, 2, 3), (0, 3, 4), (0, 4, 5))
        tones = ("#d9a514", "#c98a0c", "#e0b930", "#a8961c", "#8f8a20")
    else:  # a pointed oval, folded along the middle
        shape = ((0, 0, 0), (0.3, 0.5, 0.1), (0, 1.15, 0), (-0.3, 0.5, 0.1))
        fan = ((0, 1, 2), (0, 2, 3))
        tones = ("#2f4a1c", "#3c5a22", "#24401a", "#56661e", "#4a3a16")
    n = len(shape)
    points = np.stack([at + (side * u + stem * v + face * w) * size for u, v, w in shape], 1).reshape(-1, 3)
    normals = np.repeat(face * 0.55 + outward * 0.65, n, 0)
    normals /= np.linalg.norm(normals, axis=1, keepdims=True)
    colors = np.array([(*tint(t), 0.0) for t in tones])[dice.integers(0, len(tones), count)]
    colors[:, :3] *= dice.uniform(0.85, 1.1, (count, 1))
    triangles = (np.arange(count)[:, None, None] * n + np.array(fan)[None]).reshape(-1, 3)
    k.add(LEAF, points, normals, np.tile([(u, v) for u, v, _ in shape], (count, 1)), triangles, ids=(0.4, 0), tint=np.clip(np.repeat(colors, n, 0), 0, 1))

    if lights:
        for line, radii, level in wood:
            if level > 1:
                continue
            line = np.array(line)
            s = np.concatenate(((0,), np.cumsum(np.linalg.norm(np.diff(line, axis=0), axis=1))))
            first, turns = (0.5, 0.14) if level == 0 else (0.15, 0.16)
            t = np.arange(first, s[-1] * (0.97 if level == 0 else 0.9), 0.045)
            if len(t) < 4:
                continue
            middle = np.stack([np.interp(t, s, line[:, i]) for i in range(3)], 1)
            r = np.interp(t, s, radii) + 0.012
            ahead = line[-1] - line[0]
            ahead /= np.linalg.norm(ahead)
            u = np.cross(ahead, (0, 1, 0.1))
            u /= np.linalg.norm(u)
            v = np.cross(ahead, u)
            a = t / turns * 2 * math.pi
            k.sweep(middle + (np.cos(a)[:, None] * u + np.sin(a)[:, None] * v) * r[:, None], 0.007, 4, caps=False, material=GLOW, **shine("#ffc27a", 9))
    # Grate around the foot
    k.cut([[(-0.6, -0.6), (0.6, -0.6), (0.6, 0.6), (-0.6, 0.6)], [(0.2 * math.cos(a), 0.2 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 17)[:-1]]], (0, 0, 0.012), (0, 1, 0), (1, 0, 0), **DARK)
    for i in range(-5, 6):
        for s in (-1, 1):
            k.soft_box((s * 0.4, i * 0.1, 0.012), (0.34, 0.05, 0.008), 0.002, **ZINC)
    return k


def hedge(k, center, size, color="#2c4a1c", count=1500, seed=1, leaf=0.05):
    """A clipped bush: leaves on the surface of a rounded box, with a dark body inside"""
    dice = np.random.default_rng(seed)
    half = np.array(size) / 2
    k.soft_box((center[0], center[1], center[2]), np.array(size) * 0.88, min(half) * 0.4, **paint("#0a1206", 0.9, 0, 0))
    p = dice.normal(0, 1, (count, 3))
    p /= (np.abs(p / 1.0) ** 6).sum(1)[:, None] ** (1 / 6)
    p = p[p[:, 2] > -0.75]
    count = len(p)
    out = np.sign(p) * np.abs(p) ** 3 + dice.normal(0, 0.35, (count, 3)) + (0, 0, 0.3)
    out /= np.linalg.norm(out, axis=1, keepdims=True)
    at = np.array(center) + (0, 0, half[2]) + p * half * dice.uniform(0.92, 1.05, (count, 1))
    side = np.cross(out, dice.normal(0, 1, (count, 3)))
    side /= np.linalg.norm(side, axis=1, keepdims=True)
    stem = np.cross(out, side)
    s = dice.uniform(0.7, 1.3, count)[:, None] * leaf
    points = np.stack((at - stem * s, at + side * s * 0.5, at + stem * s, at - side * s * 0.5), 1).reshape(-1, 3)
    colors = np.tile(np.array((*tint(color), 0.0)), (count, 1))
    colors[:, :3] *= dice.uniform(0.7, 1.25, (count, 1))
    triangles = (np.arange(count)[:, None, None] * 4 + np.array(((0, 1, 2), (0, 2, 3)))[None]).reshape(-1, 3)
    k.add(LEAF, points, np.repeat(out, 4, 0), np.tile(((0, 0), (1, 0.5), (0, 1), (-1, 0.5)), (count, 1)), triangles, ids=(0.35, 0), tint=np.clip(np.repeat(colors, 4, 0), 0, 1))


def planter():
    """2.4 m of clipped hedge in a granite trough, along y"""
    k = Kit()
    for x in (-0.33, 0.33):
        k.soft_box((x, 0, 0), (0.1, 2.4, 0.42), 0.015, **GRANITE)
    for y in (-1.15, 1.15):
        k.soft_box((0, y, 0), (0.58, 0.1, 0.42), 0.015, **GRANITE)
    k.quad(PAINT, (-0.28, 1.1, 0.36), (-0.28, -1.1, 0.36), (0.28, -1.1, 0.36), (0.28, 1.1, 0.36), **paint("#1c140c", 0.9, 0, 0.5))
    hedge(k, (0, 0, 0.34), (0.54, 2.16, 0.5), count=1700, seed=5)
    return k


# ---- The meeting point ----

def merged(a, b, soft):
    """Two distances as one body with a soft joint"""
    h = np.clip(0.5 + 0.5 * (b - a) / soft, 0, 1)
    return b * (1 - h) + a * h - soft * h * (1 - h)


def egg(x, y, z, center, radius):
    """Distance to an ellipsoid, good enough near its surface"""
    p = [(v - c) / r for v, c, r in zip((x, y, z), center, radius)]
    length = np.sqrt(sum(v * v for v in p))
    return (length - 1) * min(radius)


def limb(x, y, z, a, b, ra, rb):
    """Distance to a bar with round ends that gets thinner"""
    a, b = np.array(a, "f8"), np.array(b, "f8")
    d = b - a
    t = np.clip(((x - a[0]) * d[0] + (y - a[1]) * d[1] + (z - a[2]) * d[2]) / (d @ d), 0, 1)
    return np.sqrt((x - a[0] - t * d[0]) ** 2 + (y - a[1] - t * d[1]) ** 2 + (z - a[2] - t * d[2]) ** 2) - (ra + (rb - ra) * t)


def fox_body(x, y, z):
    """A sitting fox that looks up into the rain, 1.62 m. The head turns a little to one side."""
    ay = np.abs(y)
    d = limb(x, y, z, (-0.14, 0, 0.36), (0.10, 0, 0.92), 0.235, 0.15)  # back
    d = merged(d, egg(x, y, z, (0.13, 0, 0.80), (0.15, 0.15, 0.24)), 0.08)  # chest
    d = merged(d, egg(x, ay, z, (-0.13, 0.155, 0.25), (0.27, 0.135, 0.25)), 0.05)  # thighs
    d = merged(d, limb(x, ay, z, (0.02, 0.215, 0.05), (0.21, 0.215, 0.035), 0.05, 0.045), 0.05)  # hind paws
    d = merged(d, limb(x, ay, z, (0.17, 0.085, 0.72), (0.235, 0.082, 0.07), 0.075, 0.046), 0.05)  # forelegs
    d = merged(d, egg(x, ay, z, (0.275, 0.082, 0.04), (0.085, 0.052, 0.042)), 0.03)  # paws
    d = merged(d, limb(x, y, z, (0.10, 0, 0.95), (0.13, 0, 1.13), 0.125, 0.105), 0.07)  # neck
    # The head in its own axes: turned by 18 degrees, nose lifted by 14
    c, s = math.cos(0.31), math.sin(0.31)
    hx, hy = (x - 0.15) * c + y * s, -(x - 0.15) * s + y * c
    c, s = math.cos(0.24), math.sin(0.24)
    hz = z - 1.24
    hx, hz = hx * c + hz * s, -hx * s + hz * c
    ah = np.abs(hy)
    h = egg(hx, hy, hz, (0, 0, 0.02), (0.145, 0.135, 0.12))
    h = merged(h, limb(hx, hy, hz, (0.09, 0, -0.02), (0.27, 0, -0.045), 0.072, 0.03), 0.05)  # snout
    h = merged(h, limb(hx, ah, hz, (0.02, 0.09, -0.03), (-0.05, 0.2, -0.11), 0.06, 0.008), 0.05)  # cheeks
    ear = limb(hx * 1.5, ah, hz, (-0.03, 0.075, 0.09), (-0.075, 0.115, 0.355), 0.072, 0.006)
    ear = np.maximum(ear, -limb(hx * 1.5, ah, hz, (0.055, 0.08, 0.10), (0.02, 0.116, 0.31), 0.05, 0.006))
    h = merged(h, ear, 0.03)
    h = np.minimum(h, egg(hx, hy, hz, (0.297, 0, -0.03), (0.022, 0.024, 0.018)))  # nose
    h = np.maximum(h, -limb(hx, ah, hz, (0.125, 0.045, 0.045), (0.085, 0.112, 0.062), 0.010, 0.005))  # closed eyes
    h = np.maximum(h, -limb(hx, ah, hz, (0.27, 0.0, -0.072), (0.13, 0.066, -0.062), 0.007, 0.004))  # mouth
    d = merged(d, h, 0.05)
    # The tail comes around and lies over the paws
    tail = [(-0.36, 0.02, 0.13, 0.07), (-0.37, 0.24, 0.12, 0.105), (-0.17, 0.40, 0.125, 0.125), (0.10, 0.40, 0.125, 0.12), (0.31, 0.27, 0.11, 0.092), (0.42, 0.10, 0.085, 0.05), (0.445, -0.02, 0.07, 0.012)]
    t = None
    for a, b in zip(tail, tail[1:]):
        part = limb(x, y, z, a[:3], b[:3], a[3], b[3])
        t = part if t is None else merged(t, part, 0.03)
    d = merged(d, t, 0.025)
    # Strokes of the sculptor's knife
    strokes = np.sin(46 * z + 9 * np.sin(5 * y + 3 * x)) * np.sin(23 * ay + 14 * x + 4 * np.sin(9 * z))
    return d + 0.0035 * strokes * np.clip((z - 0.05) * 8, 0, 1)


def fox_cloth(x, y, z):
    """A bib around the neck, as people give them to the statues that they like"""
    d = np.sqrt((np.sqrt((x - 0.105) ** 2 + y ** 2) - 0.135) ** 2 + (z - 1.035 + 0.25 * (x - 0.1)) ** 2) - 0.026
    front = egg(x, y, z, (0.215, 0, 0.93), (0.05, 0.155, 0.15))
    front = np.maximum(front, -egg(x, y, z, (0.145, 0, 0.90), (0.075, 0.18, 0.20)))
    folds = 0.004 * np.sin(38 * y + 6 * np.sin(12 * z))
    return merged(d, np.maximum(front, z - 1.05), 0.02) + folds


def fox_statue():
    """Bronze fox on a stone, 2.4 m together. It looks north."""
    k = Kit()
    stone = 0.78

    def bronze(p, n):
        """Dark where rain stands, green where it runs, golden where hands touch it"""
        dark, green, gold = (np.array(tint(c)) for c in ("#6e4c2a", "#4e6a56", "#c89048"))
        run = np.clip(0.5 + 0.5 * np.sin(p[:, 1] * 31 + 5 * np.sin(p[:, 2] * 7)) - 0.35 * n[:, 2], 0, 1)[:, None] * 0.65
        touch = np.exp(-((p[:, 0] - 0.44) ** 2 + (p[:, 1] - 0.13) ** 2 + (p[:, 2] - 1.28) ** 2) / 0.006) + np.exp(-((p[:, 0] - 0.30) ** 2 + (p[:, 2] - 0.05) ** 2) / 0.012) + 0.5 * np.clip(n[:, 2], 0, 1) * (p[:, 2] < 0.3)
        color = dark * (1 - run) + green * run
        color = color + (gold - color) * np.clip(touch, 0, 1)[:, None]
        return np.column_stack((color, np.full(len(p), 0.1)))

    fox = Kit()
    fox.solid(fox_body, (-0.55, -0.42, -0.02), (0.55, 0.60, 1.66), 0.0115, look={"ids": (0.36, 0.85)}, color=bronze)
    fox.solid(fox_cloth, (-0.12, -0.26, 0.70), (0.34, 0.26, 1.12), 0.0095, look=paint("#a3121a", 0.75, 0, 0.35))
    k.append(fox, (0, -0.05, stone - 0.005))
    k.soft_box((0, 0, 0.0), (1.75, 1.75, 0.16), 0.03, **GRANITE)
    k.soft_box((0, 0, 0.16), (1.35, 1.35, 0.1), 0.02, **GRANITE)
    k.soft_box((0, 0, 0.26), (1.12, 1.12, 0.44), 0.025, **paint("#4d4b4a", 0.35, 0, 0.3))
    k.soft_box((0, 0, 0.70), (1.24, 1.24, 0.08), 0.02, **GRANITE)
    k.sign("plaque", (0.566, 0, 0.33), 0.72, 0.27, rough=0.3)
    for yaw in (0, 90, 180, 270):  # light under the edge of the top step
        d = np.array((math.cos(math.radians(yaw)), math.sin(math.radians(yaw)), 0))
        k.box(GLOW, tuple(d * 0.62 + (0, 0, 0.245)), (0.02, 1.2, 0.012), yaw, **shine("#ffcf90", 10))
    return k


# ---- Cabinets, barriers, small street furniture ----

FREE = paint("#ffffff", 0.24, 0.1, 0.35, free=True)  # takes the color of the copy


def power_box():
    """Street power cabinet, 1.4 m, for a mission. Its status light has the slot M_PowerLamp: on the door and as a beacon on the roof."""
    k = Kit()
    body, edge = paint("#6f7f79", 0.42, 0.25, 0.6), paint("#55625e", 0.42, 0.25, 0.6)
    k.soft_box((0, 0, 0), (0.5, 0.94, 0.12), 0.012, **CONCRETE)
    k.soft_box((-0.015, 0, 0.12), (0.40, 0.84, 1.19), 0.012, **body)
    k.soft_box((0, 0, 1.31), (0.5, 0.96, 0.05), 0.018, **edge)
    k.soft_box((-0.02, 0, 1.355), (0.40, 0.84, 0.045), 0.02, **edge)
    for s in (-1, 1):
        k.soft_box((0.19, s * 0.205, 0.17), (0.03, 0.395, 1.1), 0.008, **body)
        for i in range(6):
            for z in (0.23, 1.06):
                k.soft_box((0.206, s * 0.205, z + i * 0.03), (0.016, 0.27, 0.013), 0.004, **edge)
        for z in (0.32, 0.72, 1.12):
            k.lathe([(0, 0), (0.012, 0), (0.012, 0.075), (0, 0.075)], (0.205, s * 0.408, z), 8, **STEEL)
    k.soft_box((0.208, -0.035, 0.60), (0.016, 0.05, 0.2), 0.006, **STEEL)
    k.soft_box((0.23, -0.035, 0.70), (0.03, 0.028, 0.1), 0.008, **BLACK)
    k.sign("danger", (0.2065, 0.205, 0.56), 0.27, 0.27)
    k.sign("power_plate", (0.2065, -0.23, 0.56), 0.25, 0.094)
    k.soft_box((0.2, -0.235, 0.83), (0.03, 0.2, 0.1), 0.008, **BLACK)
    disc = [(0.032 * math.cos(a), 0.032 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 25)[:-1]]
    k.cut([disc], (0.2165, -0.19, 0.88), (0, -1, 0), (0, 0, 1), material="M_PowerLamp", uv=(0, 0, 1, 1), ids=(1, 0))
    k.lathe([(0.036, 0), (0.036, 0.012), (0.031, 0.012)], (0.214, -0.19, 0.88), 24, (1, 0, 0), **STEEL)
    k.soft_box((0.2165, -0.285, 0.865), (0.012, 0.03, 0.03), 0.004, **RED)
    k.lathe([(0.05, 0), (0.05, 0.02), (0.04, 0.03)], (0.12, 0.3, 1.398), 20, **BLACK)
    k.lathe([(0.036, 0.03), (0.036, 0.085), (0.026, 0.105), (0, 0.112)], (0.12, 0.3, 1.398), 20, material="M_PowerLamp", uv=(0, 0, 1, 1), ids=(1, 0))
    for y, r in ((0.5, 0.03), (0.44, 0.02)):
        k.sweep([(-0.08, y, 0), (-0.08, y, 0.42 + r * 4), (-0.08, 0.4, 0.5 + r * 4)], r, 10, bend=0.07, **ZINC)
    return k


def cone(k, at=(0, 0), z=0.0):
    x, y = at
    orange = paint("#f04a08", 0.38, 0, 0.45)
    k.soft_box((x, y, z), (0.38, 0.38, 0.035), 0.012, **RUBBER)
    k.lathe([(0.155, 0.035), (0.15, 0.05), (0.118, 0.19)], (x, y, z), 24, **orange)
    k.lathe([(0.118, 0.19), (0.092, 0.31)], (x, y, z), 24, **paint("#f6f6f2", 0.12, 0.25, 0.3))
    k.lathe([(0.092, 0.31), (0.075, 0.385)], (x, y, z), 24, **orange)
    k.lathe([(0.075, 0.385), (0.052, 0.49)], (x, y, z), 24, **paint("#f6f6f2", 0.12, 0.25, 0.3))
    k.lathe([(0.052, 0.49), (0.032, 0.66), (0.026, 0.7), (0.0, 0.7)], (x, y, z), 24, **orange)


def cones(bar):
    """One cone, or two of them 2 m apart (along y) with a striped bar"""
    k = Kit()
    if not bar:
        cone(k)
        return k
    for y in (-0.95, 0.95):
        cone(k, (0, y))
        k.ring((0, y, 0.585), (0, 0, 1), 0.05, 0.012, 16, 6, **BLACK)
    for i in range(10):
        k.sweep([(0, -0.9 + i * 0.18, 0.585), (0, -0.72 + i * 0.18, 0.585)], 0.017, 10, caps=False, **(paint("#f2b600", 0.35, 0, 0.35) if i % 2 else BLACK))
    return k


def fence(sign):
    """3 m of white steel fence around a building site, front to the north. Its lamps blink."""
    k = Kit()
    white = paint("#dfe2df", 0.3, 0.15, 0.3)
    wide, high = 3.0, 2.0
    # Folded sheet: flat stripes with ribs between them
    line, y = [], -wide / 2
    for i in range(10):
        line += [(0.0, y), (0.0, y + 0.2), (0.022, y + 0.225), (0.022, y + 0.275)]
        y += 0.3
    line = np.array(line + [(0.0, wide / 2)])
    for (xa, ya), (xb, yb) in zip(line, line[1:]):
        k.quad(PAINT, (xb, yb, 0.08), (xa, ya, 0.08), (xa, ya, high), (xb, yb, high), uv=((-yb, -0.08), (-ya, -0.08), (-ya, -high), (-yb, -high)), **white)
        k.quad(PAINT, (xa - 0.002, ya, 0.08), (xb - 0.002, yb, 0.08), (xb - 0.002, yb, high), (xa - 0.002, ya, high), uv=((ya, -0.08), (yb, -0.08), (yb, -high), (ya, -high)), **white)
    for z in (0.05, high - 0.03):
        k.soft_box((0.008, 0, z), (0.05, wide, 0.05), 0.008, **white)
    for y in (-1.49, 0, 1.49):
        k.sweep([(-0.045, y, 0), (-0.045, y, high + 0.05)], 0.024, 10, **ZINC)
    for y in (-1.0, 1.0):
        k.sweep([(-0.045, y, 1.5), (-0.75, y, 0.03)], 0.02, 8, **ZINC)
        k.soft_box((-0.75, y, 0), (0.3, 0.22, 0.14), 0.02, **CONCRETE)
    if sign:
        k.sign("safety", (0.03, 0.0, 1.36), 1.9, 0.356)
        k.sign("work", (0.03, 0.98, 0.42), 0.6, 0.825)
        k.sign("keep_clear", (0.03, -1.05, 0.95), 0.3, 0.225)
    k.sweep([(0.03, -wide / 2, high + 0.06), (0.03, wide / 2, high + 0.06)], 0.009, 6, caps=False, **BLACK)
    for i in range(6):
        k.lathe([(0.02, 0), (0.028, 0.015), (0.028, 0.06), (0.012, 0.078), (0, 0.08)], (0.03, -1.25 + i * 0.5, high + 0.065), 10, material=GLOW, **shine("#ff3b1e" if i % 2 else "#ffb01e", 9, 1))
    return k


FOX_FACE = [(-0.20, 0.0), (-0.07, -0.14), (0.0, -0.17), (0.07, -0.14), (0.20, 0.0), (0.225, 0.10), (0.205, 0.33), (0.10, 0.19), (-0.10, 0.19), (-0.205, 0.33), (-0.225, 0.10)]


def fox_barrier(sign):
    """2 m of barrier: two plastic foxes hold striped pipes, a lamp blinks on each. Front to the north."""
    k = Kit()
    orange, cream = paint("#f05a0c", 0.35, 0, 0.45), paint("#fff4e2", 0.35, 0, 0.4)
    for y in (-0.78, 0.78):
        # Body: a flat stand with feet, a round tail at the side
        body = [(-0.17, 0), (0.17, 0), (0.15, 0.34), (0.11, 0.60), (-0.11, 0.60), (-0.15, 0.34)]
        k.cut([body], (0.045, y, 0.03), (0, -1, 0), (0, 0, 1), 0.09, **orange)
        k.cut([[(-0.09, 0.0), (0.09, 0.0), (0.085, 0.36), (0.0, 0.44), (-0.085, 0.36)]], (0.05, y, 0.06), (0, -1, 0), (0, 0, 1), 0.004, **cream)
        k.soft_box((0, y, 0), (0.44, 0.3, 0.035), 0.012, **orange)
        k.cut([FOX_FACE], (0.075, y, 0.78), (0, -1, 0), (0, 0, 1), 0.15, **orange)
        k.cut([[(-0.17, 0.0), (-0.065, -0.125), (0.0, -0.155), (0.065, -0.125), (0.17, 0.0), (0.05, 0.03), (0, -0.06), (-0.05, 0.03)]], (0.079, y, 0.78), (0, -1, 0), (0, 0, 1), 0.003, **cream)
        for s in (-1, 1):
            k.cut([[(s * 0.185, 0.27), (s * 0.13, 0.19), (s * 0.20, 0.13)]], (0.079, y, 0.78), (0, -1, 0), (0, 0, 1), 0.003, **cream)
            k.cut([[(s * 0.075 + 0.026 * math.cos(a), 0.055 + 0.02 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 13)[:-1]]], (0.081, y, 0.78), (0, -1, 0), (0, 0, 1), 0.004, **BLACK)
        k.cut([[(0.026 * math.cos(a), -0.13 + 0.02 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 13)[:-1]]], (0.084, y, 0.78), (0, -1, 0), (0, 0, 1), 0.006, **BLACK)
        k.lathe([(0.03, 0), (0.03, 0.03)], (0, y, 0.96), 12, **BLACK)
        k.lathe([(0.045, 0.03), (0.05, 0.06), (0.05, 0.12), (0.03, 0.15), (0, 0.155)], (0, y, 0.96), 16, material=GLOW, **shine("#ff2a12", 12, 1))
    for z in (0.28, 0.50):
        for i in range(12):
            k.sweep([(-0.075, -1.08 + i * 0.18, z), (-0.075, -0.90 + i * 0.18, z)], 0.024, 12, caps=i in (0, 11), **(paint("#f2b600", 0.35, 0, 0.35) if i % 2 else BLACK))
    if sign:
        k.soft_box((0.0, 0, 0.42), (0.03, 0.92, 0.56), 0.01, **ZINC)
        k.sign("closed", (0.017, 0, 0.44), 0.88, 0.513, 0.8)
    return k


def balloon_light():
    """Work light of road crews: a glowing balloon on a tripod, 3.4 m. Light: z 3.05"""
    k = Kit()
    for a in (0, 120, 240):
        c, s = math.cos(math.radians(a)), math.sin(math.radians(a))
        k.sweep([(0, 0, 1.35), (c * 0.75, s * 0.75, 0.02)], 0.02, 8, **ZINC)
        k.sweep([(0, 0, 0.55), (c * 0.45, s * 0.45, 0.55)], 0.012, 6, **ZINC)
        k.lathe([(0, 0), (0.045, 0), (0.045, 0.03), (0, 0.035)], (c * 0.75, s * 0.75, 0), 10, **RUBBER)
    k.sweep([(0, 0, 0.45), (0, 0, 1.5), (0, 0, 2.75)], [0.032, 0.028, 0.022], 10, **ZINC)
    k.lathe([(0.0, 2.68), (0.1, 2.68), (0.1, 2.76), (0.06, 2.8)], sides=16, **BLACK)
    k.lathe([(0.06, 2.8), (0.24, 2.86), (0.37, 2.97), (0.41, 3.08)], sides=28, material=GLOW, sharp=60, **shine("#fff1d8", 9))
    k.lathe([(0.41, 3.08), (0.37, 3.2), (0.24, 3.31), (0.0, 3.36)], sides=28, sharp=60, **paint("#d8dad6", 0.6, 0, 0.2))
    k.sweep([(0.02, 0, 0.6), (0.3, 0.35, 0.3), (0.34, 0.4, 0.05), (0.7, 0.9, 0.012)], 0.012, 6, bend=0.2, **BLACK)
    return k


def bench():
    """1.8 m, seat to the north"""
    k = Kit()
    for y in (-0.72, 0, 0.72):
        k.sweep([(0.2, y, 0), (0.2, y, 0.4), (-0.16, y, 0.4), (-0.3, y, 0.82)], 0.022, 10, bend=0.06, **DARK)
        k.sweep([(-0.2, y, 0), (-0.16, y, 0.4)], 0.022, 10, **DARK)
        k.soft_box((0.2, y, 0), (0.1, 0.08, 0.012), 0.003, **DARK)
        k.soft_box((-0.2, y, 0), (0.1, 0.08, 0.012), 0.003, **DARK)
    for y in (-0.72, 0, 0.72):  # arms
        k.sweep([(0.2, y, 0.4), (0.21, y, 0.62), (-0.22, y, 0.64)], 0.016, 8, bend=0.06, **DARK)
    for i in range(4):
        k.soft_box((0.205 - i * 0.11, 0, 0.42), (0.095, 1.8, 0.035), 0.008, **WOOD)
    for x, z in ((-0.212, 0.52), (-0.252, 0.64), (-0.29, 0.76)):
        k.box(PAINT, (x, 0, z), (0.03, 1.8, 0.09), **WOOD)
    return k


def post_box():
    """Mailbox on a foot, 1.4 m, front to the north"""
    k = Kit()
    k.soft_box((0, 0, 0), (0.36, 0.36, 0.05), 0.012, **CONCRETE)
    k.lathe([(0.075, 0.05), (0.07, 0.5)], sides=20, **DARK)
    k.soft_box((0, 0, 0.5), (0.42, 0.5, 0.82), 0.045, **RED)
    k.soft_box((0, 0, 1.29), (0.47, 0.55, 0.055), 0.024, **RED)
    k.soft_box((0.205, 0, 1.13), (0.05, 0.42, 0.06), 0.014, **paint("#8a0f14", 0.3, 0, 0.3))
    k.soft_box((0.2135, 0, 1.075), (0.004, 0.36, 0.035), 0.002, **BLACK)
    k.sign("post", (0.2125, 0, 0.86), 0.34, 0.17)
    k.soft_box((0.211, 0, 0.56), (0.012, 0.38, 0.26), 0.008, **paint("#9c1318", 0.3, 0, 0.35))
    k.lathe([(0.012, 0), (0.012, 0.012), (0, 0.014)], (0.217, -0.14, 0.69), 10, (1, 0, 0), **STEEL)
    return k


def upright_glass(k, x0, y0, x1, y1, low, high):
    """A pane between two points of the plan"""
    far = math.hypot(x1 - x0, y1 - y0)
    k.quad(CLEAR, (x0, y0, low), (x1, y1, low), (x1, y1, high), (x0, y0, high), uv=((0, -low), (far, -low), (far, -high), (0, -high)), ids=((x0 * 0.37 + y0 * 0.61) % 1, 0), tint=(0.8, 0.85, 0.9, 0.22))


def phone_box():
    """Telephone box, 0.95 x 0.95 x 2.35 m, door to the north, with Poly Haven's payphone inside. It glows like in the old days."""
    k = Kit()
    frame = paint("#7e8a86", 0.35, 0.7, 0.4)
    half, high = 0.46, 2.1
    k.soft_box((0, 0, 0), (1.0, 1.0, 0.06), 0.01, **CONCRETE)
    for sx in (-1, 1):
        for sy in (-1, 1):
            k.soft_box((sx * half, sy * half, 0.05), (0.05, 0.05, high), 0.008, **frame)
    for z in (0.06, 0.74, high - 0.02):
        for s in (-1, 1):
            k.soft_box((s * half, 0, z), (0.035, half * 2, 0.045), 0.006, **frame)
            k.soft_box((0, s * half, z), (half * 2, 0.035, 0.045), 0.006, **frame)
    for s in (-1, 1):
        upright_glass(k, -half, s * half, half, s * half, 0.1, high)
        upright_glass(k, s * half, -half, s * half, half, 0.1, high)
    k.soft_box((half + 0.02, -0.28, 0.95), (0.03, 0.025, 0.34), 0.008, **STEEL)
    # Roof with a lit band on all sides
    k.soft_box((0, 0, high + 0.05), (1.0, 1.0, 0.2), 0.01, **DARK)
    for yaw in (0, 90, 180, 270):
        c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
        k.sign("phone", (0.502 * c, 0.502 * s, high + 0.075), 0.96, 0.15, 3.0, yaw=yaw)
    k.soft_box((0, 0, high + 0.25), (1.04, 1.04, 0.035), 0.015, **DARK)
    k.box(GLOW, (0, 0, high + 0.045), (0.62, 0.62, 0.012), faces="bnsew", **shine("#e6fff2", 12))
    k.quad(PAINT, (-0.4, 0.4, high + 0.049), (-0.4, -0.4, high + 0.049), (0.4, -0.4, high + 0.049), (0.4, 0.4, high + 0.049), **WHITE)
    # Inside: shelf, phone, a thick book
    k.soft_box((-0.26, 0, 0.86), (0.36, 0.8, 0.035), 0.01, **STEEL)
    k.soft_box((-0.42, 0, 0.86), (0.03, 0.84, 1.1), 0.006, **WHITE)
    k.append(model("korean_public_payphone_01"), (-0.3, 0.12, 0.895))
    k.soft_box((-0.26, -0.28, 0.895), (0.25, 0.2, 0.05), 0.008, **paint("#e0c020", 0.6, 0, 0.3))
    k.sign("keep_clear", (-0.402, -0.27, 1.35), 0.22, 0.165, 0.3)
    return k


def bus_stop():
    """A pole with the round sign and the timetable, readable from both sides"""
    k = Kit()
    k.lathe([(0, 0), (0.27, 0), (0.27, 0.05), (0.2, 0.09), (0.035, 0.12)], sides=28, **CONCRETE)
    k.sweep([(0, 0, 0.1), (0, 0, 2.75)], 0.03, 12, **STEEL)
    k.lathe([(0.0, -0.04), (0.30, -0.04), (0.315, -0.03), (0.315, 0.03), (0.30, 0.04), (0.0, 0.04)], (0, 0, 2.48), 40, (1, 0, 0), **STEEL)
    disc = [(0.29 * math.cos(a), 0.29 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 41)[:-1]]
    for s in (1, -1):
        k.cut([disc], (s * 0.0415, 0, 2.48), (0, -s, 0), (0, 0, 1), material=ART, uv=piece("bus_round"), ids=(1.6, 0.3))
        k.sign("bus_table", (s * 0.041, 0, 1.12), 0.44, 0.66, 1.0, yaw=0 if s > 0 else 180)
        k.sign("exits", (s * 0.036, 0, 1.85), 0.5, 0.056, 0.8, yaw=0 if s > 0 else 180)
    k.soft_box((0, 0, 1.1), (0.08, 0.48, 0.70), 0.008, **STEEL)
    k.soft_box((0, 0, 1.84), (0.07, 0.53, 0.076), 0.008, **DARK)
    return k


def shelter():
    """Bus shelter, 4.2 x 1.5 m, open to the north, with two lit posters"""
    k = Kit()
    wide, back, front = 4.2, -0.68, 0.62
    for y in (-wide / 2 + 0.05, -0.02, wide / 2 - 0.05):
        k.soft_box((back, y, 0), (0.09, 0.09, 2.5), 0.012, **DARK)
        k.sweep([(back, y, 2.42), (front, y, 2.56)], 0.035, 10, **DARK)
        k.soft_box((back, y, 0), (0.18, 0.18, 0.02), 0.004, **DARK)
    # Roof: a thin wing that leans back, with a line of light below its front
    k.turned(roof_plate((1.75, wide + 0.3, 0.07)), turn(pitch=5), (-0.05, 0, 2.52))
    k.box(GLOW, (0.45, 0, 2.548), (0.05, wide - 0.2, 0.014), faces="bnsew", **shine("#eef6ff", 20))
    k.box(GLOW, (0.835, 0, 2.63), (0.012, wide + 0.2, 0.02), **shine("#28c8ff", 10))
    for y, name in ((1.03, "poster_a"), (-0.42, "poster_b")):
        k.soft_box((back, y, 0.42), (0.13, 1.18, 1.72), 0.02, **DARK)
        k.sign(name, (back + 0.068, y, 0.52), 1.08, 1.512, 3.4, 0.12)
        k.sign(name, (back - 0.068, y, 0.52), 1.08, 1.512, 3.4, 0.12, yaw=180)
    upright_glass(k, back, -wide / 2 + 0.1, back, -1.05, 0.35, 2.3)
    for z in (0.35, 2.3):
        k.box(PAINT, (back, -1.55, z - 0.02), (0.03, 0.95, 0.04), **DARK)
    # End wall with the network map, glass above the bench on the other end
    k.soft_box((-0.12, wide / 2 - 0.05, 0.42), (0.92, 0.07, 1.72), 0.015, **DARK)
    k.sign("map", (-0.12, wide / 2 - 0.087, 0.95), 0.84, 1.0, 2.0, 0.15, yaw=-90)
    k.sign("map", (-0.12, wide / 2 - 0.013, 0.95), 0.84, 1.0, 2.0, 0.15, yaw=90)
    for y in (-1.5, -0.3, 0.9):
        k.sweep([(-0.38, y, 0), (-0.38, y, 0.44)], 0.025, 10, **DARK)
    for i in range(3):
        k.soft_box((-0.28 - i * 0.12, -0.3, 0.44), (0.105, 2.9, 0.03), 0.008, **WOOD)
    k.append(bus_stop_sign(), (0.55, -wide / 2 + 0.1, 0))
    return k


def roof_plate(size):
    k = Kit()
    k.soft_box((0, 0, 0), size, 0.03, **DARK)
    return k


def bus_stop_sign():
    k = Kit()
    k.sweep([(0, 0, 2.5), (0, 0, 2.9)], 0.02, 8, **DARK)
    k.lathe([(0.0, -0.03), (0.27, -0.03), (0.27, 0.03), (0.0, 0.03)], (0, 0, 2.95), 36, (0, 1, 0), **STEEL)
    disc = [(0.26 * math.cos(a), 0.26 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 37)[:-1]]
    for s in (1, -1):
        k.cut([disc], (0, s * 0.0315, 2.95), (s, 0, 0), (0, 0, 1), material=ART, uv=piece("bus_round"), ids=(2.2, 0.3))
    return k


def taxi_stand():
    """Pole with a glowing box, readable from both sides"""
    k = Kit()
    k.lathe([(0, 0), (0.24, 0), (0.24, 0.04), (0.05, 0.08)], sides=24, **DARK)
    k.sweep([(0, 0, 0.05), (0, 0, 2.95)], 0.04, 12, **paint("#15603a", 0.3, 0.3, 0.3))
    k.soft_box((0, 0, 2.38), (0.2, 1.26, 0.42), 0.04, **DARK)
    for s in (1, -1):
        k.sign("taxi", (s * 0.1015, 0, 2.41), 1.2, 0.343, 4.5, yaw=0 if s > 0 else 180)
    k.lathe([(0.05, 2.95), (0.08, 2.99), (0.08, 3.05), (0.05, 3.09), (0, 3.1)], sides=16, material=GLOW, **shine("#ffd040", 12))
    k.soft_box((0, 0, 1.2), (0.05, 0.36, 0.5), 0.01, **WHITE)
    k.sign("bus_table", (0.026, 0, 1.22), 0.31, 0.46, 0.4)
    return k


def meters():
    """Four electricity meters and a gas meter on a back wall, 1.5 m wide. The wall is at x = 0."""
    k = Kit()
    board = paint("#8d918c", 0.55, 0.2, 0.7)
    k.soft_box((0.015, 0.1, 1.15), (0.03, 1.02, 0.74), 0.006, **board)
    for i in range(4):
        y = 0.49 - i * 0.26
        k.soft_box((0.06, y, 1.42), (0.09, 0.19, 0.2), 0.015, **DARK)
        k.lathe([(0.085, 0), (0.085, 0.05), (0.07, 0.075), (0, 0.075)], (0.1, y, 1.56), 20, (1, 0, 0), **paint("#c6cac8", 0.15, 0.1, 0.3))
        k.sign("meter", (0.1765, y, 1.50), 0.12, 0.12, 0.35, 0.1)
        k.sweep([(0.05, y, 1.42), (0.05, y, 1.12), (0.02, y, 1.0), (0.02, y, 0.1)], 0.014, 6, bend=0.05, **ZINC)
        k.sweep([(0.05, y, 1.62), (0.05, y, 1.95 + i * 0.03), (0.03, 0.62, 1.95 + i * 0.03), (0.03, 0.62, 4.4)], 0.011, 6, bend=0.05, **BLACK)
    pipe = paint("#b8b09a", 0.5, 0.1, 0.7)
    k.soft_box((0.13, -0.62, 0.62), (0.18, 0.3, 0.34), 0.03, **paint("#c4c0b2", 0.45, 0, 0.6))
    k.sign("meter", (0.222, -0.62, 0.72), 0.16, 0.16, 0.0, 0.2)
    k.sweep([(0.1, -0.54, 0.02), (0.1, -0.54, 0.35), (0.1, -0.54, 0.62)], 0.022, 10, **pipe)
    k.sweep([(0.13, -0.7, 0.96), (0.13, -0.7, 1.12), (0.05, -0.7, 1.2), (0.05, -0.7, 5.2)], 0.02, 10, bend=0.07, **pipe)
    k.lathe([(0.03, -0.03), (0.03, 0.03)], (0.1, -0.54, 0.3), 10, **STEEL)
    k.soft_box((0.14, -0.54, 0.285), (0.08, 0.02, 0.03), 0.006, **paint("#e8b000", 0.4, 0, 0.4))
    for z in (2.0, 3.2, 4.6):
        k.soft_box((0.03, -0.7, z), (0.08, 0.07, 0.02), 0.004, **ZINC)
        k.soft_box((0.02, 0.62, z), (0.06, 0.09, 0.02), 0.004, **ZINC)
    return k


def gas_pipes():
    """Pipes and a gutter up a wall, 9 m, with valves. The wall is at x = 0."""
    k = Kit()
    for y, r, color, top in ((-0.32, 0.055, paint("#6f6a60", 0.55, 0.1, 0.8), 9.0), (-0.12, 0.024, paint("#b8a24a", 0.45, 0.1, 0.7), 7.2), (0.02, 0.024, paint("#b8b09a", 0.5, 0.1, 0.7), 5.9), (0.16, 0.017, ZINC, 8.4)):
        x = 0.04 + r
        k.sweep([(x + 0.1, y, 0.02), (x + 0.1, y, 0.16), (x, y, 0.34), (x, y, top), (0.0, y, top + 0.12)], r, 12, bend=0.12, **color)
        for z in np.arange(0.9, top, 1.45):
            k.lathe([(r, z - 0.015), (r + 0.01, z - 0.013), (r + 0.01, z + 0.013), (r, z + 0.015)], (x, y, 0), 12, **ZINC)
            k.soft_box((x / 2, y, z - 0.012), (x, 0.02, 0.024), 0.003, **ZINC)
    k.ring((0.12, -0.12, 1.24), (1, 0, 0), 0.06, 0.009, 20, 6, **paint("#c01818", 0.4, 0, 0.4))
    k.soft_box((0.09, 0.02, 1.35), (0.07, 0.09, 0.13), 0.012, **paint("#c4c0b2", 0.45, 0, 0.6))
    k.sweep([(0.075, 0.02, 3.4), (0.075, 0.35, 3.4), (0.075, 0.35, 4.3), (0.0, 0.35, 4.36)], 0.02, 8, bend=0.07, **paint("#b8b09a", 0.5, 0.1, 0.7))
    return k


def round_duct():
    """A round kitchen duct up a wall, 11 m, with a hood at the top. The wall is at x = 0."""
    k = Kit()
    r, x = 0.2, 0.3
    k.sweep([(0.0, 0, 2.9), (x, 0, 2.9), (x, 0, 3.4)], r, 20, bend=0.26, caps=False, **ZINC)
    z, profile = 3.35, []
    while z < 13.2:  # seams all the way up
        profile += [(r, z), (r, z + 0.13), (r + 0.007, z + 0.137), (r + 0.007, z + 0.147), (r, z + 0.154)]
        z += 0.155
    k.lathe(profile, (x, 0, 0), 20, **ZINC)
    k.lathe([(0.31, z + 0.05), (0.0, z + 0.27)], (x, 0, 0), 20, **ZINC)
    k.lathe([(0.0, z + 0.045), (0.31, z + 0.05)], (x, 0, 0), 20, **DARK)
    for a in range(4):
        t = a * math.pi / 2
        k.sweep([(x + 0.2 * math.cos(t), 0.2 * math.sin(t), z - 0.1), (x + 0.24 * math.cos(t), 0.24 * math.sin(t), z + 0.1)], 0.008, 5, **ZINC)
    for z in np.arange(4.2, 13, 2.1):
        k.lathe([(r + 0.012, z), (r + 0.016, z + 0.002), (r + 0.016, z + 0.05), (r + 0.012, z + 0.052)], (x, 0, 0), 20, **ZINC)
        for s in (-1, 1):
            k.soft_box((x / 2, s * 0.2, z), (x, 0.03, 0.04), 0.004, **ZINC)
    k.lathe([(0.21, 0.0), (0.24, 0.0), (0.24, 0.05), (0.21, 0.05)], (0.0, 0, 2.9), 20, (1, 0, 0), **ZINC)
    return k


def umbrella(k, at, lean, color, handle):
    """A folded wet umbrella, 0.86 m"""
    a = np.array(at, "f8")
    d = np.array((math.sin(lean[0]), math.sin(lean[1]), 1.0))
    d /= np.linalg.norm(d)
    line = [a + d * t for t in (0, 0.06, 0.1, 0.35, 0.6, 0.64)]
    k.sweep(line, [0.004, 0.006, 0.016, 0.03, 0.02, 0.008], 9, **color)
    top = a + d * 0.86
    side = np.cross(d, (1, 0, 0))
    side /= np.linalg.norm(side)
    k.sweep([a + d * 0.62, a + d * 0.76], 0.005, 6, **STEEL)
    k.sweep([a + d * 0.76, top, top + side * 0.045 + d * 0.035, top + side * 0.09, top + side * 0.09 - d * 0.045], 0.0095, 8, bend=0.03, **handle)


def umbrella_stand():
    k = Kit()
    for z in (0.12, 0.5):
        for s in (-1, 1):
            k.sweep([(s * 0.13, -0.3, z), (s * 0.13, 0.3, z)], 0.008, 6, **STEEL)
            k.sweep([(-0.13, s * 0.3, z), (0.13, s * 0.3, z)], 0.008, 6, **STEEL)
    for sx in (-1, 1):
        for sy in (-1, 1):
            k.sweep([(sx * 0.13, sy * 0.3, 0), (sx * 0.13, sy * 0.3, 0.5)], 0.01, 8, **STEEL)
    for i in range(1, 4):
        k.sweep([(-0.13, -0.3 + i * 0.15, 0.5), (0.13, -0.3 + i * 0.15, 0.5)], 0.006, 6, **STEEL)
    k.soft_box((0, 0, 0.02), (0.27, 0.61, 0.03), 0.01, **DARK)
    white, clear = paint("#eef2f4", 0.15, 0, 0.1), paint("#b9c6cc", 0.1, 0.1, 0.05)
    for x, y, lean, color, handle in ((-0.05, -0.22, (0.1, 0.08), clear, white), (0.04, -0.09, (-0.12, 0.1), paint("#1a2140", 0.5, 0, 0.1), WOOD), (-0.03, 0.05, (0.1, -0.12), clear, white),
                                      (0.05, 0.19, (-0.05, -0.1), paint("#b8123a", 0.45, 0, 0.1), BLACK), (-0.06, 0.24, (0.15, 0.03), paint("#0c0c0e", 0.5, 0, 0.1), BLACK)):
        umbrella(k, (x, y, 0.05), lean, color, handle)
    return k


def news_box():
    """A rack with the evening paper, 1.15 m"""
    k = Kit()
    body = paint("#1b4f9c", 0.35, 0.1, 0.45)
    k.soft_box((0, 0, 0.0), (0.4, 0.5, 0.05), 0.012, **DARK)
    for y in (-0.2, 0.2):
        k.soft_box((-0.05, y, 0.05), (0.05, 0.05, 0.35), 0.008, **DARK)
    k.soft_box((0, 0, 0.36), (0.42, 0.52, 0.5), 0.02, **body)
    k.sign("news", (0.2125, 0, 0.42), 0.46, 0.345, 0.0, 0.5)
    stack = Kit()
    stack.soft_box((0, 0, 0), (0.3, 0.42, 0.07), 0.006, **paint("#e2dcc6", 0.8, 0, 0.2))
    stack.art("news", (0.15, 0.2, 0.071), (0.15, -0.2, 0.071), (-0.15, -0.2, 0.071), (-0.15, 0.2, 0.071), 0.0, 0.7)
    k.turned(stack, turn(pitch=-12), (0.03, 0, 0.88))
    k.soft_box((-0.2, 0, 0.36), (0.03, 0.52, 0.8), 0.01, **body)
    k.soft_box((-0.03, 0, 1.14), (0.38, 0.54, 0.02), 0.008, **body)
    for y in (-0.255, 0.255):
        k.soft_box((-0.03, y, 0.85), (0.36, 0.012, 0.3), 0.004, **body)
    return k


# ---- Bicycles and scooters ----

def strip(k, center, radius, wide, arc, **look):
    """A mudguard: a curved band around a wheel that turns around the y axis. arc in degrees, 0 is the front, 90 the top."""
    t = np.radians(np.linspace(*arc, 15))
    out = np.stack((np.cos(t), 0 * t, np.sin(t)), 1)
    for r, sign in ((radius, 1), (radius - 0.003, -1)):
        rows = [np.array(center) + out * (r - 0.006 * abs(s)) + (0, s * wide / 2, 0) for s in (-1, 0, 1)]
        n = len(t)
        quads = [q for j in range(2) for i in range(n - 1) for q in ((j * n + i, j * n + i + 1, (j + 1) * n + i + 1), (j * n + i, (j + 1) * n + i + 1, (j + 1) * n + i))]
        k.add(PAINT, np.concatenate(rows), np.concatenate((out,) * 3) * sign, (0, 0), quads, **look)
        k._face_outward(PAINT, 3 * n, quads)


def bicycle():
    """A city bicycle with a basket, 1.75 m, front to the north. Its frame takes the color of the copy."""
    k = Kit()
    wheel, back, front = 0.33, -0.55, 0.55
    chrome = paint("#b8bcbe", 0.2, 0.95, 0.3)
    for x in (back, front):
        k.ring((x, 0, wheel), (0, 1, 0), 0.313, 0.017, 36, 7, **RUBBER)
        k.ring((x, 0, wheel), (0, 1, 0), 0.292, 0.0085, 36, 5, **chrome)
        k.lathe([(0.012, -0.05), (0.028, -0.032), (0.018, -0.02), (0.018, 0.02), (0.028, 0.032), (0.012, 0.05)], (x, 0, wheel), 10, (0, 1, 0), **chrome)
        for i in range(24):
            a, s = i * math.pi / 12, 1 if i % 2 else -1
            b = a + (0.32 if i % 4 < 2 else -0.32)
            k.sweep([(x + 0.026 * math.cos(b), s * 0.03, wheel + 0.026 * math.sin(b)), (x + 0.287 * math.cos(a), 0, wheel + 0.287 * math.sin(a))], 0.0013, 3, caps=False, **chrome)
    strip(k, (back, 0, wheel), 0.352, 0.055, (38, 205), **chrome)
    strip(k, (front, 0, wheel), 0.352, 0.05, (18, 150), **chrome)
    hub, neck = (-0.06, 0, 0.29), (0.335, 0, 0.66)
    k.sweep([neck, (0.22, 0, 0.47), (0.06, 0, 0.35), hub], 0.019, 9, bend=0.1, **FREE)
    k.sweep([(0.325, 0, 0.72), (0.17, 0, 0.56), (-0.02, 0, 0.45), (-0.11, 0, 0.42)], 0.014, 8, bend=0.1, **FREE)
    k.sweep([hub, (-0.205, 0, 0.72)], 0.017, 9, **FREE)
    k.sweep([(0.355, 0, 0.60), (0.315, 0, 0.77)], 0.023, 10, **FREE)
    for s in (-1, 1):
        k.sweep([hub, (-0.2, s * 0.05, 0.30), (back, s * 0.06, wheel)], 0.0095, 6, bend=0.05, **FREE)
        k.sweep([(-0.18, 0, 0.63), (-0.26, s * 0.045, 0.58), (back, s * 0.06, wheel)], 0.008, 6, bend=0.05, **FREE)
        k.sweep([(0.355, 0, 0.61), (0.37, s * 0.04, 0.55), (0.44, s * 0.05, 0.40), (front, s * 0.055, wheel)], 0.011, 7, bend=0.05, **chrome)
        # Pedals
        c = np.array((hub[0], 0, hub[2]))
        end = c + (s * 0.13, s * 0.09, s * -0.1)
        k.sweep([c + (0, s * 0.08, 0), end], 0.009, 6, **chrome)
        k.soft_box(tuple(end + (0, s * 0.05, -0.012)), (0.085, 0.09, 0.024), 0.006, **BLACK)
        k.sweep([(back + 0.02, s * 0.075, wheel - 0.02), (back - 0.03, s * 0.13, 0.01), (back + 0.06, s * 0.15, 0.012)], 0.009, 6, bend=0.04, **chrome)
        k.sweep([(0.12, s * 0.285, 0.985), (0.02, s * 0.29, 0.975)], 0.016, 8, **BLACK)
        k.sweep([(0.1, s * 0.27, 0.965), (0.2, s * 0.235, 0.95), (0.26, s * 0.2, 0.96)], 0.005, 5, **chrome)
    k.lathe([(0.0, -0.08), (0.022, -0.08), (0.022, 0.08), (0, 0.08)], hub, 12, (0, 1, 0), **chrome)
    k.cut([[(-0.11, 0.0), (-0.09, -0.075), (0.0, -0.1), (0.5, -0.045), (0.53, 0.0), (0.5, 0.045), (0.0, 0.1), (-0.09, 0.075)]], (hub[0], 0.075, hub[2] + 0.01), (-1, 0, 0), (0, 0, 1), 0.022, **FREE)
    k.sweep([(0.12, -0.285, 0.985), (0.25, -0.24, 1.0), (0.29, -0.06, 0.965), (0.295, 0, 0.955), (0.29, 0.06, 0.965), (0.25, 0.24, 1.0), (0.12, 0.285, 0.985)], 0.0115, 8, bend=0.05, **chrome)
    k.sweep([(0.315, 0, 0.77), (0.295, 0, 0.96)], 0.012, 8, **chrome)
    k.sweep([(-0.205, 0, 0.71), (-0.235, 0, 0.84)], 0.0125, 8, **chrome)
    k.solid(lambda x, y, z: merged(egg(x, y, z, (-0.335, 0, 0.862), (0.115, 0.1, 0.04)), limb(x, y, z, (-0.27, 0, 0.862), (-0.09, 0, 0.872), 0.045, 0.022), 0.04), (-0.47, -0.12, 0.8), (-0.05, 0.12, 0.93), 0.0125, look=paint("#1a1614", 0.5, 0, 0.3))
    # Basket of wire
    x0, x1, w0, w1, z0, z1 = 0.41, 0.70, 0.13, 0.185, 0.70, 0.95
    for t in np.linspace(0, 1, 7):
        z, half, end = z0 + (z1 - z0) * t, w0 + (w1 - w0) * t, x1 - 0.05 * (1 - t)
        r = 0.004 if t in (0, 1) else 0.0018
        k.sweep([(x0, -half, z), (end, -half, z), (end, half, z), (x0, half, z)], r, 5 if r > 0.002 else 3, closed=True, **chrome)
    for t in np.linspace(-1, 1, 9):
        for x in (0, 1):
            k.sweep([((x1 - 0.05) if x else x0, t * w0, z0), (x1 if x else x0, t * w1, z1)], 0.0018, 3, caps=False, **chrome)
        k.sweep([(x0, t * w0, z0), (x1 - 0.05, t * w0, z0)], 0.0018, 3, caps=False, **chrome)
    for t in np.linspace(0.15, 0.85, 6):
        for s in (-1, 1):
            k.sweep([(x0 + (x1 - 0.05 - x0) * t, s * w0, z0), (x0 + (x1 - x0) * t, s * w1, z1)], 0.0018, 3, caps=False, **chrome)
    for s in (-1, 1):
        k.sweep([(0.50, s * 0.1, z0), (0.53, s * 0.058, 0.52), (front, s * 0.06, wheel)], 0.0045, 5, **chrome)
        k.sweep([(-0.24, s * 0.055, 0.60), (-0.36, s * 0.07, 0.71), (-0.80, s * 0.07, 0.715)], 0.006, 6, bend=0.04, **chrome)
        k.sweep([(-0.68, s * 0.07, 0.712), (back, s * 0.065, wheel)], 0.0045, 5, **chrome)
    for x in (-0.42, -0.54, -0.66, -0.80):
        k.sweep([(x, -0.07, 0.714), (x, 0.07, 0.714)], 0.005, 5, **chrome)
    k.soft_box((0.60, 0, 0.60), (0.07, 0.055, 0.06), 0.018, **BLACK)
    k.soft_box((0.637, 0, 0.61), (0.008, 0.042, 0.04), 0.004, **paint("#e8f0f4", 0.08, 0.2, 0.1))
    k.soft_box((-0.905, 0, 0.42), (0.016, 0.05, 0.05), 0.006, **paint("#d01418", 0.1, 0.1, 0.1))
    k.ring((back + 0.19, 0, wheel + 0.2), (0.6, 0, 0.8), 0.055, 0.006, 16, 5, **paint("#2050c0", 0.4, 0, 0.3))
    return k


def fallen_bicycle():
    """The bicycle on its side"""
    k = Kit()
    k.turned(bicycle(), turn(roll=-84))
    low, high = k.bounds()
    result = Kit()
    result.append(k, (0, -float(low[1] + high[1]) / 2, -float(low[2])))
    return result


def scooter():
    """A delivery scooter, 1.75 m, front to the north. Its body takes the color of the copy."""
    k = Kit()
    r, back, front = 0.215, -0.60, 0.62
    chrome = paint("#a8acae", 0.25, 0.9, 0.35)

    def shell(x, y, z):
        ay = np.abs(y)
        d = egg(x, y, z, (-0.45, 0, 0.545), (0.42, 0.165, 0.185))  # tail
        d = merged(d, egg(x, y, z, (-0.22, 0, 0.42), (0.17, 0.17, 0.22)), 0.06)
        d = np.maximum(d, -(np.sqrt((x - back) ** 2 + (z - r) ** 2) - r - 0.045))
        floor = np.maximum(np.maximum(np.abs(x - 0.09) - 0.27, ay - 0.155), np.abs(z - 0.27 - 0.25 * np.clip(x - 0.2, 0, 1)) - 0.028) - 0.012
        d = merged(d, floor, 0.04)
        # Leg shield: a curved plate that leans back
        lean = x - 0.365 + 0.23 * (z - 0.62) + 0.9 * ay ** 2
        plate = np.maximum(np.abs(lean) - 0.022, np.maximum(np.abs(z - 0.60) - 0.33, ay - (0.215 - 0.28 * np.clip(z - 0.72, 0, 1))))
        d = merged(d, plate, 0.05)
        d = merged(d, egg(x, y, z, (0.30, 0, 0.965), (0.115, 0.135, 0.075)), 0.05)  # handlebar cover
        d = merged(d, limb(x, y, z, (0.33, 0, 0.62), (0.29, 0, 0.95), 0.07, 0.055), 0.04)
        fender = np.abs(np.sqrt((x - front) ** 2 + (z - r) ** 2) - r - 0.035) - 0.010
        fender = np.maximum(np.maximum(fender, ay - 0.075), -(z - r - 0.06 + 0.35 * (x - front)))
        return merged(d, fender, 0.03)

    k.solid(shell, (-0.95, -0.26, 0.15), (0.92, 0.26, 1.08), 0.0165, look=FREE)
    k.solid(lambda x, y, z: merged(egg(x, y, z, (-0.42, 0, 0.745), (0.36, 0.135, 0.055)), egg(x, y, z, (-0.62, 0, 0.77), (0.17, 0.12, 0.05)), 0.05), (-0.84, -0.17, 0.66), (0.0, 0.17, 0.85), 0.0165, look=paint("#15120f", 0.42, 0, 0.2))
    for x in (back, front):
        k.ring((x, 0, r), (0, 1, 0), r - 0.045, 0.045, 32, 10, **RUBBER)
        k.lathe([(0, -0.032), (0.05, -0.034), (0.06, -0.02), (0.128, -0.026), (0.13, 0.026), (0.06, 0.02), (0.05, 0.034), (0, 0.032)], (x, 0, r), 20, (0, 1, 0), **chrome)
    for s in (-1, 1):
        k.sweep([(front, s * 0.06, r), (0.50, s * 0.06, 0.36), (0.40, 0, 0.55)], 0.018, 8, bend=0.05, **DARK)
        k.sweep([(0.29, s * 0.1, 0.985), (0.22, s * 0.31, 1.0)], 0.017, 9, **BLACK)
        k.sweep([(0.27, s * 0.19, 1.0), (0.24, s * 0.25, 1.17)], 0.005, 5, **BLACK)
        k.lathe([(0, -0.012), (0.05, -0.008), (0.055, 0.004), (0, 0.006)], (0.24, s * 0.27, 1.2), 16, (-1, 0, 0), **BLACK)
        k.lathe([(0, 0.0065), (0.05, 0.0062)], (0.24, s * 0.27, 1.2), 16, (-1, 0, 0), **paint("#c8d4da", 0.03, 1, 0.05))
        k.lathe([(0.03, 0), (0.03, 0.02), (0, 0.03)], (0.39, s * 0.115, 0.80), 12, (1, 0, 0), **paint("#e07808", 0.12, 0, 0.1))
        k.lathe([(0.028, 0), (0.028, 0.02), (0, 0.028)], (-0.84, s * 0.1, 0.60), 12, (-1, 0, 0), **paint("#e07808", 0.12, 0, 0.1))
    k.lathe([(0.075, 0), (0.078, 0.03), (0.06, 0.05), (0, 0.058)], (0.375, 0, 0.965), 24, (1, 0, 0.05), **paint("#dfe8ee", 0.05, 0.3, 0.05))
    k.soft_box((-0.855, 0, 0.56), (0.05, 0.13, 0.06), 0.02, **paint("#c01014", 0.1, 0.05, 0.1))
    k.soft_box((-0.885, 0, 0.38), (0.012, 0.24, 0.125), 0.004, **DARK)
    k.sign("scooter_plate", (-0.893, 0, 0.385), 0.23, 0.115, yaw=180)
    k.sweep([(-0.2, 0.11, 0.24), (-0.42, 0.14, 0.2), (-0.86, 0.15, 0.30)], [0.02, 0.035, 0.045], 12, **chrome)
    k.soft_box((-0.42, -0.02, 0.16), (0.34, 0.2, 0.2), 0.04, **DARK)
    for s in (-1, 1):
        k.sweep([(-0.3, s * 0.07, 0.2), (-0.38, s * 0.16, 0.01)], 0.012, 7, **DARK)
    # Delivery box
    k.sweep([(-0.62, 0, 0.78), (-0.72, 0, 0.8)], 0.05, 8, **DARK)
    k.soft_box((-0.72, 0, 0.815), (0.40, 0.42, 0.37), 0.035, **FREE)
    k.soft_box((-0.72, 0, 1.13), (0.415, 0.435, 0.02), 0.008, **DARK)
    return k


# ---- Buildings of the station square ----

def koban():
    """Police box, 4.4 m wide (y), 3.2 m deep, 4 m high, front to the north. Two gables like fox ears; the inside is lit and furnished."""
    k = Kit()
    wide, deep, high = 4.4, 3.2, 3.0
    tile, light = paint("#2c3c58", 0.28, 0.05, 0.35), paint("#cfd2ce", 0.4, 0, 0.45)
    f = deep / 2
    k.soft_box((0, 0, 0), (deep + 0.16, wide + 0.16, 0.12), 0.02, **GRANITE)
    k.soft_box((-f + 0.09, 0, 0.1), (0.18, wide, high), 0.012, **tile)
    for s in (-1, 1):
        k.soft_box((-0.35, s * (wide / 2 - 0.09), 0.1), (deep - 0.7, 0.18, high), 0.012, **tile)
        k.soft_box((f - 0.1, s * (wide / 2 - 0.1), 0.1), (0.2, 0.2, high), 0.012, **light)
        upright_glass(k, f - 0.7, s * (wide / 2 - 0.09), f - 0.2, s * (wide / 2 - 0.09), 0.5, 2.3)
        k.soft_box((f - 0.45, s * (wide / 2 - 0.09), 0.1), (0.5, 0.18, 0.4), 0.01, **light)
        k.soft_box((f - 0.45, s * (wide / 2 - 0.09), 2.3), (0.5, 0.18, 0.8), 0.01, **light)
    # Front: glass with a sliding door in the middle, the sign band above
    k.soft_box((f - 0.1, 0, 2.3), (0.2, wide - 0.4, 0.8), 0.012, **light)
    for y in (-0.62, 0.62):
        k.soft_box((f - 0.1, y, 0.1), (0.09, 0.07, 2.2), 0.008, **STEEL)
    for a, b in ((-2.0, -0.66), (0.66, 2.0)):
        k.soft_box((f - 0.1, (a + b) / 2, 0.1), (0.16, b - a, 0.5), 0.01, **light)
        upright_glass(k, f - 0.1, a, f - 0.1, b, 0.6, 2.3)
        k.soft_box((f - 0.1, (a + b) / 2, 0.6), (0.08, b - a, 0.04), 0.006, **STEEL)
    k.soft_box((f - 0.13, 0.0, 0.12), (0.05, 0.05, 2.18), 0.008, **STEEL)
    for y in (-0.29, 0.29):
        k.soft_box((f - 0.13, y, 0.12), (0.04, 0.56, 0.12), 0.006, **STEEL)
        k.soft_box((f - 0.13, y, 2.22), (0.04, 0.56, 0.08), 0.006, **STEEL)
        upright_glass(k, f - 0.13, y - 0.27, f - 0.13, y + 0.27, 0.24, 2.22)
        k.soft_box((f - 0.09, y * 0.3, 1.0), (0.03, 0.02, 0.3), 0.005, **STEEL)
    k.soft_box((f + 0.03, 0.0, 2.42), (0.1, 2.5, 0.56), 0.02, **DARK)
    k.sign("koban", (f + 0.0835, 0, 2.44), 2.08, 0.52, 4.0)
    k.sign("badge", (f + 0.0015, 1.62, 2.46), 0.44, 0.44, 0.3, 0.25)
    # The red lamp that every police box has
    k.sweep([(f, -1.62, 2.7), (f + 0.2, -1.62, 2.72)], 0.02, 8, **STEEL)
    k.lathe([(0.05, 2.56), (0.1, 2.6), (0.115, 2.68), (0.1, 2.76), (0.05, 2.8), (0, 2.81)], (f + 0.24, -1.62, 0), 24, material=GLOW, **shine("#ff1a10", 12))
    # Roof with the two ears
    k.soft_box((0.1, 0, high + 0.1), (deep + 0.4, wide + 0.3, 0.16), 0.03, **tile)
    k.box(GLOW, (f + 0.306, 0, high + 0.14), (0.012, wide + 0.2, 0.028), **shine("#3a8cff", 11))
    for s in (-1, 1):
        ear = [(s * 1.95, 0), (s * 0.75, 0), (s * 1.72, 0.86)]
        k.cut([ear], (f + 0.1, 0, high + 0.25), (0, -1, 0), (0, 0, 1), 1.5, **tile)
        inner = [(s * 1.80, 0.1), (s * 1.12, 0.1), (s * 1.69, 0.62)]
        k.cut([inner], (f + 0.106, 0, high + 0.25), (0, -1, 0), (0, 0, 1), 0.004, **light)
    # Inside
    floor, wall = paint("#4a4e52", 0.4, 0, 0.3), paint("#a9a79c", 0.7, 0, 0.1)
    x0, x1, y1 = -f + 0.19, f - 0.2, wide / 2 - 0.19
    k.quad(PAINT, (x1, y1, 0.13), (x1, -y1, 0.13), (x0, -y1, 0.13), (x0, y1, 0.13), **floor)
    k.quad(PAINT, (x0, y1, high), (x0, -y1, high), (x1, -y1, high), (x1, y1, high), **wall)
    k.quad(PAINT, (x0, y1, 0.13), (x0, -y1, 0.13), (x0, -y1, high), (x0, y1, high), **wall)
    k.quad(PAINT, (x1 - 0.5, y1, 0.13), (x0, y1, 0.13), (x0, y1, high), (x1 - 0.5, y1, high), **wall)
    k.quad(PAINT, (x0, -y1, 0.13), (x1 - 0.5, -y1, 0.13), (x1 - 0.5, -y1, high), (x0, -y1, high), **wall)
    for y in (-1.0, 1.0):
        k.box(GLOW, (0.0, y, high - 0.05), (1.5, 0.16, 0.04), faces="bnsew", **shine("#f2f8ff", 6))
    k.sign("map", (x0 + 0.01, 0.95, 1.05), 1.1, 1.3, 0.5, 0.4)
    k.sign("notice", (x0 + 0.01, -0.15, 1.2), 0.55, 0.73, 0.4, 0.5)
    k.sign("notice", (f - 0.06, -1.35, 0.95), 0.5, 0.667, 0.5, 0.4)
    k.soft_box((-0.35, -0.9, 0.13), (0.65, 1.5, 0.72), 0.015, **paint("#8a8f92", 0.4, 0.4, 0.2))
    k.soft_box((-0.35, -0.9, 0.85), (0.72, 1.6, 0.03), 0.008, **paint("#a58a62", 0.35, 0, 0.1))
    k.soft_box((-0.45, -1.2, 0.88), (0.05, 0.5, 0.33), 0.01, **BLACK)
    k.quad(GLOW, (-0.476, -1.42, 0.91), (-0.476, -0.98, 0.91), (-0.476, -0.98, 1.18), (-0.476, -1.42, 1.18), **shine("#58a8ff", 3))
    k.soft_box((-0.2, -0.6, 0.88), (0.2, 0.28, 0.03), 0.004, **WHITE)
    k.append(model("metal_stool_01"), (-0.95, -1.0, 0.13))
    k.soft_box((x0 + 0.25, 1.75, 0.13), (0.45, 0.5, 1.8), 0.012, **paint("#8a8f92", 0.4, 0.5, 0.2))
    return k


def subway_entrance():
    """Entrance A3 to the station: 2.7 m wide (y), 5.6 m long, the way in is at the north. The stairs lead down inside the material
    M_PropStairs, because the ground has no hole. A gate closes them: the last train has gone."""
    k = Kit()
    half, back, front, high = 1.35, -2.9, 2.7, 2.75
    frame = DARK
    x_gate, x_end = 1.55, -2.62
    # Curb, floor before the stairs, walls
    k.soft_box(((front + x_gate) / 2, 0, 0.0), (front - x_gate, half * 2, 0.14), 0.01, **GRANITE)
    k.soft_box((front - 0.28, 0, 0.14), (0.3, half * 2 - 0.5, 0.006), 0.002, **paint("#e0b400", 0.5, 0, 0.45))
    for s in (-1, 1):
        k.soft_box(((back + front) / 2 - 0.25, s * (half - 0.1), 0.0), (front - back - 0.5, 0.2, 1.05), 0.02, **GRANITE)
        k.box(GLOW, ((back + front) / 2 - 0.25, s * (half - 0.206), 0.93), (front - back - 0.6, 0.012, 0.025), **shine("#ffe9c0", 9))
        for x in (back + 0.12, -1.0, 0.9, front - 0.55):
            k.soft_box((x, s * (half - 0.1), 1.05), (0.07, 0.07, high - 1.05), 0.01, **frame)
        for a, b in ((back + 0.12, -1.0), (-1.0, 0.9), (0.9, front - 0.55)):
            upright_glass(k, a + 0.03, s * (half - 0.1), b - 0.03, s * (half - 0.1), 1.06, high - 0.02)
        k.sweep([(x_gate - 0.1, s * (half - 0.27), 0.98), (x_end, s * (half - 0.27), 0.98)], 0.02, 8, **STEEL)
    k.soft_box((back + 0.1, 0, 0.0), (0.2, half * 2, 1.05), 0.02, **GRANITE)
    k.sign("map", (back + 0.206, 0, 1.12), 1.1, 1.3, 2.4, 0.2)
    k.soft_box((back + 0.12, 0, 1.05), (0.1, half * 2 - 0.2, high - 1.05), 0.01, **frame)
    k.sign("poster_a", (back + 0.066, 0.62, 1.15), 1.0, 1.4, 3.0, 0.15, yaw=180)
    k.sign("poster_b", (back + 0.066, -0.62, 1.15), 1.0, 1.4, 3.0, 0.15, yaw=180)
    # The view down the stairs
    x0 = x_gate
    k.quad(STAIRS, (x0, half - 0.2, 0.135), (x0, -half + 0.2, 0.135), (x_end, -half + 0.2, 0.135), (x_end, half - 0.2, 0.135),
           uv=((x0, half - 0.2), (x0, -half + 0.2), (x_end, -half + 0.2), (x_end, half - 0.2)), ids=(x0, half - 0.2))
    # Roof, light and signs
    k.soft_box(((back + front) / 2 + 0.05, 0, high), (front - back + 0.3, half * 2 + 0.3, 0.12), 0.04, **frame)
    for y in (-0.62, 0.62):
        k.box(GLOW, (-0.2, y, high - 0.022), (4.2, 0.09, 0.03), faces="bnsew", **shine("#fff6e6", 14))
    k.soft_box((front + 0.12, 0, high - 0.1), (0.2, half * 2 + 0.2, 0.64), 0.03, **frame)
    k.sign("subway", (front + 0.2235, 0, high - 0.08), 2.62, 0.59, 4.2, 0.25)
    k.sign("exits", (front + 0.0185, 0, high - 0.09), 2.3, 0.26, 1.6, yaw=180)
    for s in (-1, 1):
        k.soft_box((0.4, s * (half + 0.13), high + 0.14), (2.7, 0.08, 0.64), 0.02, **frame)
        k.sign("subway", (0.4, s * (half + 0.1735), high + 0.165), 2.6, 0.585, 4.2, 0.25, yaw=90 * s)
    # Folding gate and the notice
    n = 9
    span = half * 2 - 0.46
    for i in range(n + 1):
        k.sweep([(x_gate + 0.06, -span / 2 + span * i / n, 0.16), (x_gate + 0.06, -span / 2 + span * i / n, 1.12)], 0.011, 6, **STEEL)
    for i in range(n):
        a, b = -span / 2 + span * i / n, -span / 2 + span * (i + 1) / n
        for z in (0.2, 0.65):
            k.sweep([(x_gate + 0.075, a, z), (x_gate + 0.075, b, z + 0.45)], 0.006, 4, caps=False, **STEEL)
            k.sweep([(x_gate + 0.045, b, z), (x_gate + 0.045, a, z + 0.45)], 0.006, 4, caps=False, **STEEL)
    k.soft_box((x_gate + 0.105, 0.0, 0.52), (0.02, 0.86, 0.5), 0.006, **ZINC)
    k.sign("last_train", (x_gate + 0.117, 0.0, 0.53), 0.84, 0.48, 0.9, 0.3)
    return k


def steam():
    """Two crossed sheets that the material M_PropSteam turns into rising steam, above a manhole cover"""
    k = Kit()
    k.lathe([(0, 0.004), (0.31, 0.004), (0.33, 0.0)], sides=32, **paint("#3a3b3a", 0.45, 0.7, 0.5))
    for r in (0.09, 0.17, 0.25):
        k.ring((0, 0, 0.004), (0, 0, 1), r, 0.006, 28, 4, **paint("#4a4b4a", 0.4, 0.8, 0.4))
    for yaw in (0, 60, 120):
        c, s = 0.9 * math.cos(math.radians(yaw)), 0.9 * math.sin(math.radians(yaw))
        k.quad(STEAM, (c, s, 0.02), (-c, -s, 0.02), (-c, -s, 3.2), (c, s, 3.2), uv=((0, 1), (1, 1), (1, 0), (0, 0)), ids=(yaw / 120, 0))
    return k


def fallen_leaves(seed):
    """Wet ginkgo leaves on the ground, 2.8 m across"""
    k = Kit()
    dice = np.random.default_rng(seed)
    count = 260
    a, far = dice.uniform(0, 2 * math.pi, count), 1.4 * np.sqrt(dice.uniform(0.04, 1, count))
    at = np.stack((np.cos(a) * far, np.sin(a) * far, dice.uniform(0.004, 0.012, count)), 1)
    spin = dice.uniform(0, 2 * math.pi, count)
    side = np.stack((np.cos(spin), np.sin(spin), dice.normal(0, 0.05, count)), 1)
    stem = np.stack((-np.sin(spin), np.cos(spin), dice.normal(0, 0.05, count)), 1)
    size = dice.uniform(0.05, 0.075, count)[:, None]
    shape = ((0, 0), (0.62, 0.72), (0.2, 1.0), (0, 0.82), (-0.2, 1.0), (-0.62, 0.72))
    points = np.stack([at + (side * u + stem * v) * size for u, v in shape], 1).reshape(-1, 3)
    points[:, 2] = np.maximum(points[:, 2], 0.003)
    colors = np.array([(*tint(t), 0.0) for t in ("#c9980f", "#b07c0a", "#d2ac2a", "#7c6414", "#5e4612")])[dice.integers(0, 5, count)]
    triangles = (np.arange(count)[:, None, None] * 6 + np.array(((0, 1, 2), (0, 2, 3), (0, 3, 4), (0, 4, 5)))[None]).reshape(-1, 3)
    k.add(LEAF, points, (0, 0, 1), np.tile(shape, (count, 1)), triangles, ids=(0.3, 0), tint=np.repeat(colors, 6, 0))
    k._face_outward(LEAF, len(points), triangles)
    return k


# ---- Everything ----

MESHES = {
    "SM_LampAvenue": lamp_avenue, "SM_LampShopping": lamp_shopping, "SM_SignalCar": signal_car, "SM_SignalWalk": signal_walk, "SM_GuardRail": guard_rail, "SM_Bollard": bollard,
    "SM_VendingA": lambda: vending("a"), "SM_VendingB": lambda: vending("b"), "SM_VendingC": lambda: vending("c"),
    "SM_UtilityPole": lambda: utility_pole("plain"), "SM_UtilityPolePower": lambda: utility_pole("power"), "SM_UtilityPoleLamp": lambda: utility_pole("lamp"),
    "SM_AcWall": lambda: ac_wall(False), "SM_AcWallRusted": lambda: ac_wall(True), "SM_TrashPile": trash_pile, "SM_CrateStack": crate_stack,
    "SM_GinkgoA": lambda: tree(3, "ginkgo", 9.2), "SM_GinkgoB": lambda: tree(8, "ginkgo", 8.2), "SM_GinkgoLights": lambda: tree(5, "ginkgo", 8.8, lights=True),
    "SM_ZelkovaA": lambda: tree(4, "zelkova", 9.5), "SM_ZelkovaB": lambda: tree(9, "zelkova", 8.6), "SM_Planter": planter, "SM_FoxStatue": fox_statue,
    "SM_PowerBox": power_box, "SM_Cone": lambda: cones(False), "SM_ConesBar": lambda: cones(True), "SM_FencePanel": lambda: fence(False), "SM_FencePanelSign": lambda: fence(True),
    "SM_FoxBarrier": lambda: fox_barrier(False), "SM_FoxBarrierSign": lambda: fox_barrier(True), "SM_Bench": bench, "SM_BalloonLight": balloon_light, "SM_PostBox": post_box, "SM_PhoneBox": phone_box, "SM_BusStop": bus_stop,
    "SM_BusShelter": shelter, "SM_TaxiStand": taxi_stand, "SM_Meters": meters, "SM_GasPipes": gas_pipes, "SM_DuctRound": round_duct, "SM_UmbrellaStand": umbrella_stand, "SM_NewsBox": news_box,
    "SM_Bicycle": bicycle, "SM_BicycleFallen": fallen_bicycle, "SM_Scooter": scooter, "SM_Koban": koban, "SM_SubwayEntrance": subway_entrance, "SM_SteamVent": steam,
    "SM_LeavesA": lambda: fallen_leaves(1), "SM_LeavesB": lambda: fallen_leaves(2), **make_models()}


# What you can't walk or drive through, as boxes: x, y, bottom, and the size along x, y, z. Things that aren't listed get one box around
# everything below 2.2 m, things with an empty list get none.
SOLID = {
    "SM_LampAvenue": [(0, 0, 0, 0.3, 0.3, 4)], "SM_LampShopping": [(0, 0, 0, 0.3, 0.3, 4)], "SM_SignalCar": [(0, 0, 0, 0.3, 0.3, 4)], "SM_SignalWalk": [(0, 0, 0, 0.2, 0.2, 3.3)],
    "SM_GuardRail": [(0, 0, 0, 0.1, 1.96, 0.89)], "SM_UtilityPole": [(0, 0, 0, 0.38, 0.38, 4)], "SM_UtilityPolePower": [(0, 0, 0, 0.38, 0.38, 4)], "SM_UtilityPoleLamp": [(0, 0, 0, 0.38, 0.38, 4)],
    **{f"SM_{t}": [(0, 0, 0, 0.36, 0.36, 3)] for t in ("GinkgoA", "GinkgoB", "GinkgoLights", "ZelkovaA", "ZelkovaB")}, "SM_FoxStatue": [(0, 0, 0, 1.75, 1.75, 0.2), (0, 0, 0.2, 1.2, 1.2, 2.2)],
    "SM_BusStop": [(0, 0, 0, 0.3, 0.5, 2.8)], "SM_TaxiStand": [(0, 0, 0, 0.3, 0.4, 3)], "SM_SteamVent": [], "SM_LeavesA": [], "SM_LeavesB": [], "SM_DuctRound": [], "SM_GasPipes": [],
    "SM_BusShelter": [(-0.68, 0, 0, 0.16, 4.2, 2.6), (-0.12, 2.05, 0, 0.95, 0.12, 2.6), (-0.38, -0.3, 0, 0.45, 2.9, 0.47)],
    "SM_SubwayEntrance": [(-0.35, 1.25, 0, 5.1, 0.22, 2.75), (-0.35, -1.25, 0, 5.1, 0.22, 2.75), (-2.8, 0, 0, 0.2, 2.7, 2.75), (-0.6, 0, 0, 4.4, 2.3, 2.6), (2.1, 0, 0, 1.15, 2.7, 0.14)],
    "SM_AcWall": [], "SM_AcWallRusted": [], "SM_exterior_aircon_unit": [], "SM_street_rat": [], "SM_modular_electric_cables": [], "SM_security_camera_01": [], "SM_street_lamp_02": [],
    "SM_modular_electricity_poles": [(0, 0, 0, 0.2, 0.2, 4)], "SM_modular_fire_escape": [], "SM_potted_plant_04": [], "SM_WetFloorSign_01": []}
SMALL = ("WetFloor", "cardboard", "payphone", "stool", "plastic_crate", "potted", "rat", "camera", "cables", "street_lamp", "trashbag")  # half-size pictures


def solid_boxes(name, k):
    if name in SOLID:
        return SOLID[name]
    low, high = np.full(3, 1e9), np.full(3, -1e9)
    for part in k.parts.values():
        for p in part[0]:
            p = p[p[:, 2] < 2.2]
            if len(p):
                low, high = np.minimum(low, p.min(0)), np.maximum(high, p.max(0))
    if high[0] < low[0]:  # hangs above everybody
        return []
    high[2] = max(k.bounds()[1][2], high[2]) if high[2] > 1.8 else high[2]
    return [(*((low + high) / 2)[:2].round(3).tolist(), round(float(low[2]), 3), *(high - low).round(3).tolist())]


def ray_share(name, triangles):
    """Rays see fewer triangles: all of a simple prop, a few hundred of a heavy one."""
    return round(float(np.clip(900 / max(triangles, 1), 0.012, 1)), 4)


def main(names):
    """Writes the meshes and what the importer has to know about them."""
    make_art()
    listing = OUT / "meshes.json"
    known = json.loads(listing.read_text())["meshes"] if names and listing.exists() else {}
    (OUT / "meshes").mkdir(parents=True, exist_ok=True)
    for name in names or MESHES:
        k = MESHES[name]()
        see_through = Kit()  # Nanite can't draw it, so it becomes a mesh of its own that always stands at the same place
        for material in (CLEAR, STEAM):
            if material in k.parts:
                see_through.parts[material] = k.parts.pop(material)
        if see_through.parts:
            see_through.save(OUT / "meshes" / f"{name}_Glass.glb")
            low, high = see_through.bounds()
            known[name + "_Glass"] = {"triangles": see_through.triangle_count(), "low": low.round(3).tolist(), "high": high.round(3).tolist(), "slots": sorted(see_through.parts), "solid": [], "ray": 0, "nanite": False}
        low, high = k.bounds()
        k.save(OUT / "meshes" / f"{name}.glb")
        known[name] = {"triangles": k.triangle_count(), "low": low.round(3).tolist(), "high": high.round(3).tolist(), "slots": sorted(k.parts), "solid": solid_boxes(name, k), "ray": ray_share(name, k.triangle_count())}
        if see_through.parts:
            known[name]["partner"] = name + "_Glass"
        print(f"{name:40s} {k.triangle_count():7d} triangles, {' x '.join('%.2f' % v for v in high - low)} m, {len(k.parts)} materials")
    listing.write_text(json.dumps({"meshes": known, "pictures": make_pictures()}, indent=1))


if __name__ == "__main__":
    main(sys.argv[1:])
