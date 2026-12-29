"""Builds the vehicles as .glb files, and the picture with all their lettering.

    ~/UnrealProjects/neon-assets/tools/venv/bin/python Tools/city/cars.py [names...]   (about 40 seconds for all)
    then run Tools/unreal/cars.py inside Unreal

Kitsune GT is the free model "Car Concept" by Eric Chadwick, Darmstadt Graphics Group GmbH (CC BY 4.0), without its textures,
logos and lettering, with new wheels, plates and materials. The taxi, the van, the hatchback, the police car and the truck are ours.

Origin: on the ground in the middle between the axles. x forward, y right, z up, in meters. Wheels: origin in the middle, outside at +y.
How our cars are made: a rounded box is bent into shape by curves (Skin). Windows, lamps, gaps and wheel arches are regions of that
surface. It's cut exactly along their outlines, then each region gets its own material and depth.
"""
import json
import math
import struct
import sys
from pathlib import Path

import numpy as np
from scipy.interpolate import PchipInterpolator
from shapely.geometry import Polygon

from mesh import Mesh

ASSETS = Path.home() / "UnrealProjects/neon-assets"
OUT = ASSETS / "build/cars"
PAINT, GLASS, INSIDE, TRIM, RUBBER, RIM = "M_CarPaint", "M_CarGlass", "M_CarInterior", "M_CarTrim", "M_CarRubber", "M_CarRim"
HEAD, TAIL, SIDE_LAMP, SIREN = "M_CarHead", "M_CarTail", "M_CarIndicator", "M_CarSiren"


# ---- Curves and shapes ----

def curve(*points):
    """A smooth line through (x, value) points, level outside of them."""
    x, v = np.array(points, "f8").T
    line = PchipInterpolator(x, v)
    return lambda q: line(np.clip(q, x[0], x[-1]))


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def outline(points, radius=0.0):
    """Distance to a polygon with round corners, negative inside. Works on two arrays of coordinates."""
    shape = Polygon(points)
    if radius:
        shape = shape.buffer(-radius, join_style="mitre")
    ring = np.array(shape.exterior.coords)[:-1]
    a, b = ring, np.roll(ring, -1, 0)

    def distance(u, v):
        p = np.stack((u, v), -1)[:, None, :]
        e = b - a
        w = p - a
        t = np.clip((w * e).sum(-1) / (e * e).sum(-1), 0, 1)
        d = np.linalg.norm(w - e * t[..., None], axis=-1).min(1)
        above_a, above_b = p[..., 1] >= a[:, 1], p[..., 1] < b[:, 1]
        left = e[:, 0] * w[..., 1] > e[:, 1] * w[..., 0]
        crossed = (above_a & above_b & left) | (~above_a & ~above_b & ~left)
        inside = crossed.sum(1) % 2 == 1
        return np.where(inside, -d, d) - radius

    return distance


def box2(u0, v0, u1, v1, radius=0.02):
    return outline(((u0, v0), (u1, v0), (u1, v1), (u0, v1)), radius)


class Skin:
    """The right half (y > 0) of a smooth closed surface that can be cut along curves. Everything is mirrored at the end."""

    def __init__(self, size, radius, shape, spacing=0.1, rounds=4):
        """size: length, width, height of the box before bending, its bottom at z 0. shape bends n x 3 points."""
        self.half = np.array(size, "f8") / 2
        self.radius = radius
        self.shape = shape
        lines = [self._lines(h, spacing, rounds) for h in self.half]
        inner = self.half[1] - radius
        middle = np.linspace(0, inner, int(round(inner / spacing)) + 1)
        lines[1] = np.concatenate((middle, lines[1][lines[1] > inner + 1e-9]))
        self.points, triangles = [], []
        for axis, sides in ((0, (-1, 1)), (1, (1,)), (2, (-1, 1))):
            u, v = [k for k in range(3) if k != axis]
            for side in sides:
                a, b = np.meshgrid(lines[u], lines[v], indexing="ij")
                p = np.zeros(a.shape + (3,))
                p[..., u], p[..., v], p[..., axis] = a, b, side * self.half[axis]
                start = sum(len(q) for q in self.points)
                self.points.append(p.reshape(-1, 3))
                i, j = np.meshgrid(np.arange(a.shape[0] - 1), np.arange(a.shape[1] - 1), indexing="ij")
                k = (i * a.shape[1] + j).ravel() + start
                n = a.shape[1]
                quads = np.stack((k, k + n, k + n + 1, k + 1), 1)
                triangles.append(np.concatenate((quads[:, (0, 1, 2)], quads[:, (0, 2, 3)])))
        points, triangles = np.concatenate(self.points), np.concatenate(triangles)
        _, first, back = np.unique(np.round(points, 6), axis=0, return_index=True, return_inverse=True)
        self.points, self.triangles = points[first], back.reshape(-1)[triangles]
        self.regions = []

    def _lines(self, half, spacing, rounds):
        inner = half - self.radius
        flat = np.linspace(-inner, inner, max(2, int(round(2 * inner / spacing)) + 1))
        bend = inner + self.radius * np.tan(np.linspace(0, math.pi / 4, rounds + 1)[1:])
        return np.concatenate((-bend[::-1], flat, bend))

    def round(self, points):
        """From the box to the rounded box, and the direction outward"""
        core = np.clip(points, -(self.half - self.radius), self.half - self.radius)
        out = points - core
        out /= np.linalg.norm(out, axis=1, keepdims=True)
        p = core + out * self.radius
        p[:, 2] += self.half[2]
        return p, out

    def place(self, points):
        p, out = self.round(points)
        at = self.shape(p)
        # The slope of the bending turns the directions the same way.
        step = 1e-4
        rows = np.stack([(self.shape(p + np.eye(3)[k] * step) - self.shape(p - np.eye(3)[k] * step)) / (2 * step) for k in range(3)], 2)
        normal = np.einsum("nij,nj->ni", np.linalg.inv(rows).transpose(0, 2, 1), out)
        return at, normal / np.linalg.norm(normal, axis=1, keepdims=True)

    def share(self, points):
        """-1 to 1 along the length, 0 to 1 from the middle to the side, 0 to 1 from the bottom to the top"""
        p, _ = self.round(points)
        return p[:, 0] / self.half[0], p[:, 1] / self.half[1], p[:, 2] / (2 * self.half[2])

    def _values(self, field, points, level):
        value = field(self.place(points)[0], self.share(points)) - level
        value[np.abs(value) < 2e-4] = 0
        return value

    def _split(self, pairs, where):
        """Puts a new point on each of these edges (at a share of its length) and divides the triangles beside them."""
        start = len(self.points)
        a, b = self.points[pairs[:, 0]], self.points[pairs[:, 1]]
        self.points = np.concatenate((self.points, a + (b - a) * where[:, None]))
        t = self.triangles
        size = start + 1
        keys = pairs.min(1) * size + pairs.max(1)
        order = np.argsort(keys)
        edges = np.stack([t[:, (k, (k + 1) % 3)].min(1) * size + t[:, (k, (k + 1) % 3)].max(1) for k in range(3)], 1)
        found = np.clip(np.searchsorted(keys[order], edges), 0, len(keys) - 1)
        new = np.where(keys[order][found] == edges, order[found] + start, -1)
        count = (new >= 0).sum(1)
        parts = [t[count == 0]]
        # Turn each triangle so that the case is always the same: one new point on its first edge, or none on its last edge
        for case in (1, 2, 3):
            tri, mid = t[count == case], new[count == case]
            if not len(tri):
                continue
            if case < 3:
                first = np.argmax(mid >= 0, 1) if case == 1 else (np.argmin(mid >= 0, 1) + 1) % 3
                turn = (first[:, None] + np.arange(3)) % 3
                tri, mid = np.take_along_axis(tri, turn, 1), np.take_along_axis(mid, turn, 1)
            (a, b, c), (m, n, o) = tri.T, mid.T
            pieces = {1: ((a, m, c), (m, b, c)), 2: ((b, n, m), (a, m, n), (a, n, c)), 3: ((a, m, o), (m, b, n), (n, c, o), (m, n, o))}[case]
            parts += [np.stack(piece, 1) for piece in pieces]
        self.triangles = np.concatenate(parts)

    def _edges(self):
        t = self.triangles
        return np.unique(np.sort(np.concatenate((t[:, (0, 1)], t[:, (1, 2)], t[:, (2, 0)])), 1), axis=0)

    def over(self, x, y=0.0):
        """Height of the upper side at a place"""
        p = np.zeros((400, 3))
        p[:, 0], p[:, 1], p[:, 2] = np.linspace(-1, 1, 400) * self.half[0], y / 0.85, self.half[2]
        at, _ = self.place(p)
        return float(np.interp(x, at[:, 0], at[:, 2]))

    def cut(self, field, level=0.0):
        """Splits triangles along field = level."""
        # A strip can be narrower than a triangle: look for changes of sign along the edges first.
        for _ in range(4):
            edges = self._edges()
            ends = np.sign(self._values(field, self.points, level))[edges]
            same = np.nonzero(ends[:, 0] * ends[:, 1] > 0)[0]
            hidden = np.full(len(same), np.nan)
            a, b = self.points[edges[same, 0]], self.points[edges[same, 1]]
            for share in (0.125, 0.25, 0.375, 0.5, 0.625, 0.75, 0.875):
                sign = np.sign(self._values(field, a + (b - a) * share, level))
                hidden[np.isnan(hidden) & (sign * ends[same, 0] < 0)] = share
            hit = ~np.isnan(hidden)
            if not hit.any():
                break
            self._split(edges[same[hit]], hidden[hit])
        edges = self._edges()
        ends = np.sign(self._values(field, self.points, level))[edges]
        edges = edges[ends[:, 0] * ends[:, 1] < 0]
        if not len(edges):
            return
        first = np.sign(self._values(field, self.points[edges[:, 0]], level))
        low, high = np.zeros(len(edges)), np.ones(len(edges))
        for _ in range(13):
            middle = (low + high) / 2
            v = field(*self._look(self.points[edges[:, 0]] + (self.points[edges[:, 1]] - self.points[edges[:, 0]]) * middle[:, None])) - level
            same = np.sign(v) == first
            low, high = np.where(same, middle, low), np.where(same, high, middle)
        self._split(edges, (low + high) / 2)

    def _look(self, points):
        return self.place(points)[0], self.share(points)

    def region(self, field, material=None, push=0.0, tint=None, ids=None, uv=None, level=0.0, wall=None):
        """Everything with field < level. material None removes it. push moves it outward. Later regions win over earlier ones."""
        self.cut(field, level)
        self.regions.append((lambda p, q: field(p, q) < level, material, push, tint, ids, uv, wall))

    def gap(self, field, width=0.007):
        """A thin dark line along an outline, like around a door. It's too narrow to need depth."""
        self.cut(field)
        self.region(lambda p, q: np.abs(field(p, q)) - width / 2, TRIM, 0, (0.004, 0.004, 0.004, 0))

    def frame(self, field, width, material, push=0.0, tint=None):
        """A band around an outline, on its outside"""
        self.region(lambda p, q: np.maximum(field(p, q) - width, -field(p, q)), material, push, tint)

    def build(self, mesh, material=PAINT, tint=(1, 1, 1, 0)):
        at, normal = self.place(self.points)
        t = self.triangles
        flat = np.cross(at[t[:, 1]] - at[t[:, 0]], at[t[:, 2]] - at[t[:, 0]])
        area = np.linalg.norm(flat, axis=1)
        middle = self.points[t].mean(1)
        # The middle of a triangle isn't on the box's rounding exactly, but near enough to say in which region it lies.
        p, q = self.place(middle)[0], self.share(middle)
        which = np.full(len(t), -1)
        for k, region in enumerate(self.regions):
            which[region[0](p, q)] = k
        facing = np.abs(normal[t].mean(1))
        look = np.where(facing[:, 2] > 0.62, 2, np.where(facing[:, 0] > 0.68, 0, 1))
        style = [(material, 0.0, tint, None, None, None)] + [(r[1], r[2], r[3], r[4], r[5], r[6]) for r in self.regions]
        for k, (stuff, push, color, ids, uv, _) in enumerate(style):
            if stuff is None:
                continue
            for direction in range(3):
                pick = (which == k - 1) & (look == direction) & (area > 1e-10)
                if not pick.any():
                    continue
                used, local = np.unique(t[pick], return_inverse=True)
                pos, nor = at[used] + normal[used] * push, normal[used]
                emit(mesh, stuff, pos, nor, local.reshape(-1, 3), direction, color or tint, ids, uv)
        self._walls(mesh, at, normal, which, style)

    def _walls(self, mesh, at, normal, which, style):
        """Closes the steps between regions of different depth, and gives cut-out edges a thickness."""
        t = self.triangles
        edges = np.concatenate((t[:, (0, 1)], t[:, (1, 2)], t[:, (2, 0)]))
        owner = np.tile(np.arange(len(t)), 3)
        key = np.sort(edges, 1)
        order = np.lexsort((key[:, 1], key[:, 0]))
        key, owner = key[order], owner[order]
        pair = np.nonzero((key[1:] == key[:-1]).all(1))[0]
        a, b = owner[pair], owner[pair + 1]
        middle = at[t].mean(1)
        depth = np.array([s[1] for s in style])[which + 1]
        gone = np.array([s[0] is None for s in style])[which + 1]
        for one, two, edge in zip(a, b, key[pair]):
            if which[one] == which[two] or (gone[one] and gone[two]):
                continue
            if gone[one] or (not gone[two] and depth[two] > depth[one]):
                one, two = two, one
            outer = style[which[one] + 1]
            if gone[two]:
                sink = np.array((0, -(style[which[two] + 1][5] or 0.03), 0))
                low = at[edge] + normal[edge] * depth[one] + sink
            elif depth[one] - depth[two] > 1e-6:
                low = at[edge] + normal[edge] * depth[two]
            else:
                continue
            high = at[edge] + normal[edge] * depth[one]
            along = high[1] - high[0]
            facing = middle[two] - middle[one]
            up = normal[edge].mean(0)
            facing = facing - up * (facing @ up) - along * (facing @ along) / max(along @ along, 1e-12)
            size = np.linalg.norm(facing)
            if size < 1e-9:
                continue
            tint = outer[2] or (1, 1, 1, 0)
            emit(mesh, outer[0], np.array((low[0], low[1], high[1], high[0])), np.broadcast_to(facing / size, (4, 3)), np.array(((0, 1, 2), (0, 2, 3))), 1, tint, None, None)


def layout(pos, direction):
    """Places in meters for raindrops. On upright surfaces v runs down."""
    if direction == 2:
        return np.stack((pos[:, 1], -pos[:, 0]), 1)
    return np.stack((pos[:, 0] if direction == 1 else pos[:, 1], -pos[:, 2]), 1)


def emit(mesh, material, pos, nor, triangles, direction, tint, ids=None, uv=None, both=True):
    """Adds a right-hand piece and its mirror image. ids: (a, b) or a function of (positions, side) that returns a and b per point.
    Lamps without ids get the side as the first number: 0 left, 1 right."""
    for side in (1, -1) if both else (1,):
        flip = np.array((1, side, 1))
        p, n = pos * flip, nor * flip
        if ids is None:
            pair = ((side + 1) / 2, 0) if material in (HEAD, TAIL, SIDE_LAMP, SIREN) else (0, 0)
        else:
            pair = ids(p, side) if callable(ids) else ids
        place = uv(p, side) if callable(uv) else layout(p, direction)
        mesh.add(material, p, n, place, triangles, pair, tint)
        mesh._face_outward(material, len(p), triangles)


# ---- Simple parts ----

def block(mesh, material, center, size, radius=0.02, tint=(1, 1, 1, 0), bend=None, turn=(0, 0, 0), rounds=2, spacing=0.4, ids=(0, 0), both=False, uv=None):
    """A box with round edges. bend moves its points before they are turned (pitch, yaw, roll in degrees) and moved to center."""
    half = np.array(size, "f8") / 2
    radius = min(radius, half.min() * 0.98)
    skin = Skin.__new__(Skin)
    skin.half, skin.radius = half, radius
    lines = [skin._lines(h, spacing, rounds) for h in half]
    a, b, c = (math.radians(v) for v in turn)
    pitch = np.array(((math.cos(a), 0, -math.sin(a)), (0, 1, 0), (math.sin(a), 0, math.cos(a))))
    yaw = np.array(((math.cos(b), -math.sin(b), 0), (math.sin(b), math.cos(b), 0), (0, 0, 1)))
    roll = np.array(((1, 0, 0), (0, math.cos(c), -math.sin(c)), (0, math.sin(c), math.cos(c))))
    matrix = yaw @ pitch @ roll
    for axis in range(3):
        u, v = [k for k in range(3) if k != axis]
        for side in (-1, 1):
            x, y = np.meshgrid(lines[u], lines[v], indexing="ij")
            p = np.zeros(x.shape + (3,))
            p[..., u], p[..., v], p[..., axis] = x, y, side * half[axis]
            p, out = skin.round(p.reshape(-1, 3))
            p[:, 2] -= half[2]
            if bend:
                step = 1e-4
                rows = np.stack([(bend(p + np.eye(3)[k] * step) - bend(p - np.eye(3)[k] * step)) / (2 * step) for k in range(3)], 2)
                p = bend(p)
                out = np.einsum("nij,nj->ni", np.linalg.inv(rows).transpose(0, 2, 1), out)
                out /= np.linalg.norm(out, axis=1, keepdims=True)
            i, j = np.meshgrid(np.arange(x.shape[0] - 1), np.arange(x.shape[1] - 1), indexing="ij")
            k = (i * x.shape[1] + j).ravel()
            n = x.shape[1]
            triangles = np.concatenate((np.stack((k, k + n, k + n + 1), 1), np.stack((k, k + n + 1, k + 1), 1)))
            pos, nor = p @ matrix.T + np.asarray(center), out @ matrix.T
            place = uv(p, axis, side) if uv else None
            emit(mesh, material, pos, nor, triangles, {0: 0, 1: 1, 2: 2}[axis], tint, ids, (lambda q, s, place=place: place) if uv else None, both)


def lathe(mesh, material, profile, segments=48, tint=(1, 1, 1, 0), smooth_angle=35, uv_scale=1.0):
    """Turns a profile of (y, radius) points around the y axis. Corners sharper than smooth_angle stay sharp."""
    profile = np.array(profile, "f8")
    step = np.diff(profile, axis=0)
    out = np.stack((-step[:, 1], step[:, 0]), 1)  # to the left of the way: the outside, if the profile runs from -y to +y on top
    out /= np.linalg.norm(out, axis=1, keepdims=True) + 1e-12
    turn = np.linspace(0, 2 * math.pi, segments + 1)
    c, s = np.cos(turn), np.sin(turn)
    way = np.concatenate(([0], np.cumsum(np.linalg.norm(step, axis=1))))
    for k in range(len(step)):
        ends = []
        for end in (k, k + 1):
            other = k - 1 if end == k else k + 1
            n = out[k]
            if 0 <= other < len(out) and out[k] @ out[other] > math.cos(math.radians(smooth_angle)):
                n = out[k] + out[other]
                n = n / np.linalg.norm(n)
            ends.append(n)
        (y0, r0), (y1, r1) = profile[k], profile[k + 1]
        points = np.concatenate((np.stack((c * r0, np.full_like(c, y0), s * r0), 1), np.stack((c * r1, np.full_like(c, y1), s * r1), 1)))
        normals = np.concatenate((np.stack((c * ends[0][1], np.full_like(c, ends[0][0]), s * ends[0][1]), 1), np.stack((c * ends[1][1], np.full_like(c, ends[1][0]), s * ends[1][1]), 1)))
        uv = np.concatenate((np.stack((turn / (2 * math.pi), np.full_like(c, way[k] * uv_scale)), 1), np.stack((turn / (2 * math.pi), np.full_like(c, way[k + 1] * uv_scale)), 1)))
        m = segments + 1
        i = np.arange(segments)
        triangles = np.concatenate((np.stack((i, i + 1, i + m + 1), 1), np.stack((i, i + m + 1, i + m), 1)))
        mesh.add(material, points, normals, uv, triangles, (0, 0), tint)
        mesh._face_outward(material, len(points), triangles)


def quad(mesh, material, corners, ids, tint=(1, 1, 1, 0)):
    """Corners as seen from outside: bottom left, bottom right, top right, top left. ids: places in the lettering picture in the same order."""
    a, b, c, d = np.array(corners, "f8")
    normal = np.cross(d - a, b - a)
    mesh.add(material, (a, b, c, d), normal / np.linalg.norm(normal), ((0, 0.1), (0.3, 0.1), (0.3, 0), (0, 0)), ((0, 1, 2), (0, 2, 3)), ids, tint)


# ---- Lettering ----

SHEET = (2048, 1024)
PLACES = {  # x, y, width, height in pixels
    "plate_kitsune": (16, 8, 256, 128), "plate_taxi": (288, 8, 256, 128), "plate_hako": (560, 8, 256, 128), "plate_hatch": (832, 8, 256, 128),
    "plate_police": (1104, 8, 256, 128), "plate_truck": (1376, 8, 256, 128),
    "badge_kitsune": (16, 152, 320, 64), "badge_hako": (352, 152, 256, 64), "badge_hatch": (624, 152, 256, 64),
    "taxi_sign": (912, 152, 384, 144), "taxi_door": (1312, 152, 640, 160), "taxi_free": (16, 232, 192, 64),
    "police_text": (16, 312, 640, 160), "police_emblem": (672, 312, 192, 192), "police_roof": (880, 328, 384, 128),
    "truck_side": (16, 520, 1000, 488), "truck_back": (1040, 520, 480, 488),
}


def spot(name):
    """Corners of a place in the picture: u0, v0, u1, v1, slightly inside so that neighbors never bleed in"""
    x, y, w, h = PLACES[name]
    return (x + 1) / SHEET[0], (y + 1) / SHEET[1], (x + w - 1) / SHEET[0], (y + h - 1) / SHEET[1]


def corners(name):
    u0, v0, u1, v1 = spot(name)
    return ((u0, v1), (u1, v1), (u1, v0), (u0, v0))


def draw_sheet(path):
    from PIL import Image, ImageDraw, ImageFont
    fonts = ASSETS / "fonts"

    def font(name, size, weight=None):
        f = ImageFont.truetype(str(next(fonts.glob(name + "*.ttf"))), size)
        if weight:
            f.set_variation_by_axes([weight])
        return f

    sheet = Image.new("RGBA", SHEET, (255, 255, 255, 0))

    def panel(name, color):
        x, y, w, h = PLACES[name]
        image = Image.new("RGBA", (w, h), color)
        return image, ImageDraw.Draw(image), w, h

    def done(name, image):
        sheet.paste(image, PLACES[name][:2])

    # Number plates of a city that doesn't exist: white for private cars, green for firms, yellow for small cars
    plates = {"plate_kitsune": ("天霧 330", "き", "70-88", "w"), "plate_taxi": ("天霧 500", "た", "24-61", "g"), "plate_hako": ("天霧 480", "は", "35-02", "y"),
              "plate_hatch": ("天霧 501", "ま", "19-43", "w"), "plate_police": ("天霧 800", "さ", "01-10", "w"), "plate_truck": ("天霧 100", "と", "56-90", "g")}
    looks = {"w": ((232, 234, 230, 255), (12, 74, 44, 255)), "g": ((16, 84, 52, 255), (236, 240, 236, 255)), "y": ((240, 190, 30, 255), (20, 20, 20, 255))}
    for name, (region, letter, number, kind) in plates.items():
        back, ink = looks[kind]
        image, d, w, h = panel(name, back)
        d.rounded_rectangle((3, 3, w - 4, h - 4), 8, outline=ink, width=2)
        d.text((w / 2, 24), region, font=font("notosansjp", 28, 700), fill=ink, anchor="mm")
        d.text((26, 80), letter, font=font("notosansjp", 34, 700), fill=ink, anchor="mm")
        d.text((w / 2 + 20, 82), number, font=font("rajdhani_Rajdhani-Bold", 84), fill=ink, anchor="mm")
        for x in (46, w - 46):
            d.ellipse((x - 5, 19, x + 5, 29), fill=(150, 150, 150, 255))
        done(name, image)

    for name, text, face, size in (("badge_kitsune", "KITSUNE GT", "orbitron", 44), ("badge_hako", "HAKO", "bungee", 50), ("badge_hatch", "mame", "zenmaru", 56)):
        image, d, w, h = panel(name, (205, 210, 215, 0))
        d.text((w / 2, h / 2), text, font=font(face, size, 900 if face == "orbitron" else None), fill=(205, 210, 215, 255), anchor="mm")
        done(name, image)

    def mist(d, x, y, r, color, width):
        """The crest of the city: a mountain above three bands of mist"""
        d.polygon(((x - r * 0.62, y + r * 0.1), (x - r * 0.12, y - r * 0.75), (x + r * 0.12, y - r * 0.38), (x + r * 0.3, y - r * 0.6), (x + r * 0.66, y + r * 0.1)), fill=color)
        for k, share in enumerate((0.9, 0.72, 0.45)):
            top = y + r * (0.22 + 0.24 * k)
            d.rounded_rectangle((x - r * share, top, x + r * share, top + width), width / 2, fill=color)

    image, d, w, h = panel("taxi_sign", (255, 250, 235, 255))
    d.rectangle((0, h - 34, w, h), fill=(220, 40, 20, 255))
    d.text((w / 2, 54), "TAXI", font=font("bungee", 92), fill=(15, 15, 20, 255), anchor="mm")
    d.text((w / 2, h - 18), "天霧交通", font=font("notosansjp", 28, 900), fill=(255, 255, 255, 255), anchor="mm")
    done("taxi_sign", image)

    image, d, w, h = panel("taxi_door", (250, 246, 236, 0))
    ink = (250, 246, 236, 255)
    mist(d, 78, 80, 62, ink, 9)
    d.text((160, 58), "天霧タクシー", font=font("notosansjp", 74, 900), fill=ink, anchor="lm")
    d.text((164, 126), "AMAGIRI TAXI", font=font("rajdhani_Rajdhani-Bold", 48), fill=ink, anchor="lm")
    done("taxi_door", image)

    image, d, w, h = panel("taxi_free", (6, 6, 8, 255))
    d.text((w / 2, h / 2 + 2), "空車", font=font("dotgothic", 58), fill=(255, 40, 20, 255), anchor="mm")
    done("taxi_free", image)

    image, d, w, h = panel("police_text", (12, 14, 20, 0))
    d.text((w / 2, 50), "天霧警察", font=font("notosansjp", 88, 900), fill=(12, 14, 20, 255), anchor="mm")
    d.text((w / 2, 126), "AMAGIRI POLICE", font=font("rajdhani_Rajdhani-Bold", 58), fill=(12, 14, 20, 255), anchor="mm")
    done("police_text", image)

    image, d, w, h = panel("police_emblem", (226, 190, 90, 0))
    gold = (226, 190, 90, 255)
    d.polygon(((96, 6), (180, 34), (172, 122), (96, 186), (20, 122), (12, 34)), fill=gold)
    d.polygon(((96, 18), (168, 42), (161, 116), (96, 172), (31, 116), (24, 42)), fill=(14, 24, 60, 255))
    mist(d, 96, 92, 58, gold, 9)
    done("police_emblem", image)

    image, d, w, h = panel("police_roof", (12, 14, 20, 0))
    d.text((w / 2, h / 2), "天霧 07", font=font("notosansjp", 92, 900), fill=(12, 14, 20, 255), anchor="mm")
    done("police_roof", image)

    def wings(d, x, y, size, color):
        """A falcon from three blades"""
        for k in range(3):
            s = size * (1 - 0.22 * k)
            y0 = y + size * 0.2 * k
            d.polygon(((x, y0), (x + s, y0 - s * 0.42), (x + s * 0.42, y0 + s * 0.14)), fill=color)
            d.polygon(((x, y0), (x - s * 0.46, y0 - s * 0.3), (x - s * 0.1, y0 + s * 0.12)), fill=color)

    image, d, w, h = panel("truck_side", (240, 240, 236, 0))
    blue, orange = (14, 60, 150, 255), (240, 96, 16, 255)
    d.polygon(((0, 330), (w, 250), (w, 330), (0, 410)), fill=blue)
    d.polygon(((0, 424), (w, 344), (w, 372), (0, 452)), fill=orange)
    wings(d, 170, 190, 150, orange)
    d.text((340, 130), "霧隼急便", font=font("notosansjp", 150, 900), fill=blue, anchor="lm")
    d.text((346, 236), "KIRIHAYA EXPRESS", font=font("rajdhani_Rajdhani-Bold", 76), fill=blue, anchor="lm")
    done("truck_side", image)

    image, d, w, h = panel("truck_back", (240, 240, 236, 0))
    wings(d, 200, 120, 120, orange)
    d.text((w / 2, 260), "霧隼急便", font=font("notosansjp", 96, 900), fill=blue, anchor="mm")
    d.text((w / 2, 340), "KIRIHAYA EXPRESS", font=font("rajdhani_Rajdhani-Bold", 54), fill=blue, anchor="mm")
    d.polygon(((0, 420), (w, 380), (w, 420), (0, 460)), fill=blue)
    done("truck_back", image)
    sheet.save(path)


def lettered(name, x0, x1, z0, z1):
    """Lettering on a side of the body, readable on both sides. x0 to x1 is its place along the car."""
    u0, v0, u1, v1 = spot(name)

    def ids(p, side):
        along = (p[:, 0] - x0) / (x1 - x0)
        along = along if side > 0 else 1 - along
        return np.stack((u0 + (u1 - u0) * np.clip(along, 0, 1), v1 + (v0 - v1) * np.clip((p[:, 2] - z0) / (z1 - z0), 0, 1)), 1)

    return ids


# ---- Wheels ----

def tire(mesh, radius, width, rim, segments=44, grooves=(-0.42, 0.0, 0.42)):
    w, wall = width / 2, radius - rim
    side = [(-w * 0.80, rim), (-w * 0.98, rim + wall * 0.25), (-w * 0.99, radius - wall * 0.3), (-w * 0.88, radius - wall * 0.06), (-w * 0.74, radius)]
    groove = []
    for y in grooves:
        a, b = w * y - 0.0055, w * y + 0.0055
        groove += [(a, radius), (a + 0.001, radius - 0.007), (b - 0.001, radius - 0.007), (b, radius)]
    lathe(mesh, RUBBER, side + groove + [(-y, r) for y, r in reversed(side)], segments)


def wheel(name, radius, width, rim, style, color=(0.75, 0.76, 0.78, 0)):
    """rim: radius of the metal. style: "spokes", "cap", "steel" or "twin" """
    m = Mesh()
    w = width / 2
    tire(m, radius, width, rim)
    lip = w * 0.84
    lathe(m, RIM, [(lip * 0.94, rim * 1.02), (lip * 1.02, rim * 1.0), (lip, rim * 0.965), (lip * 0.93, rim * 0.93), (lip * 0.55, rim * 0.90)], 40, color)
    lathe(m, RIM, [(lip * 0.55, rim * 0.90), (-lip, rim * 0.92)], 24, (0.12, 0.12, 0.13, 0))
    lathe(m, RIM, [(-0.012, 0.02), (0.012, 0.02), (0.012, rim * 0.72), (-0.012, rim * 0.72)][::-1], 24, (0.35, 0.34, 0.33, 0))  # brake disc
    lathe(m, TRIM, [(-0.03, 0.0), (-0.03, rim * 0.88)][::-1], 24, (0.1, 0.1, 0.1, 0))

    def ray(angle, r0, r1, w0, w1, y0, y1, thick, tint):
        """A spoke that gets narrower and leans inward"""
        def bend(p):
            t = (p[:, 0] / (r1 - r0)) + 0.5
            return np.stack((p[:, 0], p[:, 1] * thick, p[:, 2] * (w0 + (w1 - w0) * t)), 1) + np.stack((np.zeros(len(p)), y0 + (y1 - y0) * smooth(0, 1, t), np.zeros(len(p))), 1)
        block(m, RIM, (0, 0, 0), (r1 - r0, 1, 1), 0.28, tint, lambda p: _around(bend(p), (r0 + r1) / 2, angle), rounds=1, spacing=0.12 if r1 - r0 > 0.12 else 1)

    face = lip * 0.72
    if style == "spokes":
        for k in range(5):
            for split in (-0.17, 0.17):
                ray(k * math.tau / 5 + split, rim * 0.16, rim * 0.95, 0.05 * rim / 0.22, 0.03 * rim / 0.22, face * 0.8, face * 1.12, 0.022, color)
        lathe(m, RIM, [(face * 0.55, rim * 0.30), (face * 0.95, rim * 0.27), (face * 1.08, rim * 0.15), (face * 1.1, 0.0)], 30, color)
    elif style == "cap":
        lathe(m, RIM, [(face * 0.6, rim * 0.93), (face * 0.95, rim * 0.86), (face * 1.18, rim * 0.62), (face * 1.05, rim * 0.40), (face * 1.28, rim * 0.30), (face * 1.34, 0.0)], 40, color)
        for k in range(12):
            ray(k * math.tau / 12, rim * 0.48, rim * 0.80, 0.030, 0.042, face * 1.09, face * 1.08, 0.02, (0.03, 0.03, 0.03, 0))
    else:  # steel
        deep = face * (0.2 if style == "steel" else -0.2)
        lathe(m, RIM, [(deep, rim * 0.92), (deep + 0.02, rim * 0.78), (deep + 0.035, rim * 0.55), (deep, rim * 0.42), (deep + 0.03, rim * 0.34), (deep + 0.035, rim * 0.2), (deep + 0.075, rim * 0.17), (deep + 0.08, 0.0)], 36, color)
        for k in range(8):
            ray(k * math.tau / 8, rim * 0.60, rim * 0.80, 0.030, 0.036, deep + 0.028, deep + 0.022, 0.022, (0.02, 0.02, 0.02, 0))
        for k in range(6):
            angle = k * math.tau / 6 + 0.26
            m.tube(RIM, (math.cos(angle) * rim * 0.27, deep + 0.02, math.sin(angle) * rim * 0.27), (math.cos(angle) * rim * 0.27, deep + 0.055, math.sin(angle) * rim * 0.27), 0.012, 6, caps=True)
    if style == "twin":  # the second tire of a rear axle
        inner = Mesh()
        tire(inner, radius, width, rim, 32, ())
        m.append(inner, (0, -width * 1.12, 0))
    m.save(OUT / f"{name}.glb")
    return m


def _around(p, distance, angle):
    """From a bar along x to a ray of the wheel, which turns around y"""
    c, s = math.cos(angle), math.sin(angle)
    x = p[:, 0] + distance
    return np.stack((x * c - p[:, 2] * s, p[:, 1], x * s + p[:, 2] * c), 1)


# ---- Parts that our cars share ----

def seat(mesh, x, y, z, width=0.5, tint=(0.05, 0.05, 0.055, 0), height=0.62):
    """z is the floor"""
    block(mesh, INSIDE, (x + 0.06, y, z + 0.26), (0.52, width, 0.17), 0.06, tint, turn=(4, 0, 0))
    block(mesh, INSIDE, (x - 0.25, y, z + 0.30 + height / 2), (0.15, width, height), 0.06, tint, turn=(-14, 0, 0))
    block(mesh, INSIDE, (x - 0.36, y, z + 0.42 + height), (0.09, width * 0.52, 0.17), 0.04, tint, turn=(-10, 0, 0))


def steering(mesh, x, y, z, radius=0.18, lean=24):
    ring = []
    a = math.radians(lean)
    for k in range(20):
        t = k * math.tau / 20
        ring.append((x - math.sin(t) * radius * math.sin(a), y + math.cos(t) * radius, z + math.sin(t) * radius * math.cos(a)))
    for k in range(20):
        mesh.tube(INSIDE, ring[k], ring[(k + 1) % 20], 0.014, 6, tint=(0.03, 0.03, 0.03, 0))
    mesh.tube(INSIDE, (x, y, z), (x + 0.35, y, z - 0.18), 0.03, 8, tint=(0.03, 0.03, 0.03, 0))
    for t in (0.0, math.pi, -math.pi / 2):
        mesh.tube(INSIDE, (x, y, z), (x - math.sin(t) * radius * math.sin(a), y + math.cos(t) * radius, z + math.sin(t) * radius * math.cos(a)), 0.012, 6, tint=(0.05, 0.05, 0.05, 0))


def tub(mesh, x0, x1, half, z0, z1, tint=(0.035, 0.035, 0.04, 0)):
    """The inside of the cabin below the windows, seen from above"""
    a = [(x0, -half), (x1, -half), (x1, half), (x0, half)]
    mesh.flat(INSIDE, [a], z0, tint=tint)
    for (ax, ay), (bx, by) in zip(a, a[1:] + a[:1]):
        mesh.quad(INSIDE, (bx, by, z0), (ax, ay, z0), (ax, ay, z1), (bx, by, z1), tint=tint)


def arch(mesh, x, z, radius, outer, inner, bottom):
    """The dark inside of a wheel arch. The wheel turns in it."""
    low = math.asin((bottom - z) / radius)
    turn = np.linspace(low, math.pi - low, 19)
    c, s = np.cos(turn), np.sin(turn)
    rim = np.stack((x + c * radius, np.full_like(c, outer), z + s * radius), 1)
    deep = np.stack((x + c * radius, np.full_like(c, inner), z + s * radius), 1)
    normal = np.stack((-c, np.zeros_like(c), -s), 1)
    k = np.arange(len(turn) - 1)
    n = len(turn)
    emit(mesh, TRIM, np.concatenate((rim, deep)), np.concatenate((normal, normal)), np.concatenate((np.stack((k, k + 1, k + n + 1), 1), np.stack((k, k + n + 1, k + n), 1))), 1, (0.05, 0.05, 0.05, 0.5))
    middle = np.concatenate((deep, ((x, inner, z),)))
    emit(mesh, TRIM, middle, np.broadcast_to((0.0, 1.0, 0.0), (n + 1, 3)), np.stack((k, k + 1, np.full_like(k, n)), 1), 1, (0.04, 0.04, 0.04, 0.5))


def mirror(mesh, x, y, z, size=(0.10, 0.20, 0.14), arm=0.09, tint=None):
    block(mesh, PAINT, (x, y + arm + size[1] / 2, z), size, 0.045, tint or (1, 1, 1, 0), both=True)
    block(mesh, RIM, (x - size[0] / 2 - 0.001, y + arm + size[1] / 2, z), (0.006, size[1] * 0.84, size[2] * 0.8), 0.003, (0.9, 0.92, 0.95, 0), both=True, rounds=1)
    block(mesh, TRIM, (x, y + arm / 2, z - size[2] * 0.3), (0.05, arm * 1.3, 0.035), 0.012, (0.05, 0.05, 0.05, 0), both=True, rounds=1)


def plate(mesh, name, x, z, front, lean=0.0):
    w, h = 0.165, 0.0825
    turn = 1 if front else -1
    block(mesh, TRIM, (x - 0.006 * turn, 0, z), (0.012, w * 2.1, h * 2.15), 0.005, (0.05, 0.05, 0.05, 0), rounds=1)
    s = math.sin(math.radians(lean)) * h
    p = [(x + 0.002 * turn + s, w * turn, z - h), (x + 0.002 * turn + s, -w * turn, z - h), (x + 0.002 * turn - s, -w * turn, z + h), (x + 0.002 * turn - s, w * turn, z + h)]
    quad(mesh, PAINT, p, corners(name))


def handle(mesh, x, y, z, tint=(1, 1, 1, 0), size=(0.19, 0.035, 0.035)):
    block(mesh, TRIM, (x, y - 0.004, z), (size[0] * 0.9, 0.012, size[2] * 1.5), 0.005, (0.03, 0.03, 0.03, 0), both=True, rounds=1)
    block(mesh, PAINT, (x, y + 0.014, z + 0.004), size, 0.014, tint, both=True)


def wiper(mesh, a, b, tint=(0.03, 0.03, 0.03, 0)):
    a, b = np.array(a), np.array(b)
    mesh.tube(TRIM, a, b, 0.006, 5, tint=tint)
    along = (b - a) / np.linalg.norm(b - a)
    mesh.tube(RUBBER, b - along * 0.26 + (0.012, 0, 0.004), b + along * 0.22 + (0.012, 0, 0.004), 0.007, 5, tint=tint)


# ---- Bodies ----

BLACK, DARK, CHROME = (0.015, 0.015, 0.016, 0), (0.05, 0.05, 0.053, 0), (0.75, 0.77, 0.8, 0)


def form(x0, x1, width, height, bottom, top, plan, side, nose, tail, crown=0.03, arches=(), lip=0.014):
    """Bends a rounded box into a car. top and bottom: height over the length. plan: half width over the length, side: a factor
    over the height. nose and tail: how far the corners stand back, and how far the end stands back over the height."""
    middle, half = (x0 + x1) / 2, (x1 - x0) / 2

    def shape(p):
        across = p[:, 1] / (width / 2)
        x = middle + p[:, 0]
        low = bottom(x)
        z = low + (top(x) - crown * across ** 2 - low) * p[:, 2] / height
        y = across * plan(x) * side(z)
        front, back = smooth(0.5, 1, p[:, 0] / half), smooth(0.5, 1, -p[:, 0] / half)
        x = x - front * (nose[0] * across ** 2 + nose[1](z)) + back * (tail[0] * across ** 2 + tail[1](z))
        for ax, az, radius in arches:  # the metal swells a little around the wheels
            y = y + lip * across ** 6 * np.exp(-((np.hypot(x - ax, z - az) - radius) / 0.055) ** 2)
        return np.stack((x, y, z), 1)

    return shape


def from_side(field):
    return lambda p, q: np.maximum(field(p[:, 0], p[:, 2]), 0.93 - q[1])


def from_top(field, half=0.75):
    """The second coordinate follows the edge of the roof: half is at the widest line."""
    return lambda p, q: np.maximum(field(p[:, 0], q[1] * half), 0.55 - q[2])


def from_front(field, x):
    return lambda p, q: np.maximum(field(p[:, 1], p[:, 2]), x - p[:, 0])


def from_back(field, x):
    return lambda p, q: np.maximum(field(p[:, 1], p[:, 2]), p[:, 0] - x)


def side_windows(top, x0, x1, sill, drop):
    """The outline of all side windows: it follows the roof line at a distance."""
    xs = np.linspace(x0, x1, 40)
    upper = [(x, top(x) - drop) for x in xs if top(x) - drop > sill(x) + 0.012]
    lower = [(x, sill(x)) for x in xs if top(x) - drop > sill(x) + 0.012]
    return outline(upper[::-1] + lower, 0.03)


def pane(field, x0, x1, edge=0.014):
    return lambda x, z: np.maximum(np.maximum(field(x, z) + edge, x - x1), x0 - x)


def lamp_ids(second):
    return lambda p, side: ((side + 1) / 2, second)


def sedan(name, x0, x1, axle, half, wheel_radius, top, sill, plan, side, nose, tail, screens, posts, windows, bottom=0.19, tint=(1, 1, 1, 0),
          doors=(), hood=0.0, lid=0.0, spacing=0.1, edge=0.13, crown=0.035, drop=0.105, sill_tint=DARK, height=1.3):
    """Everything that a car with one smooth body has in common. Returns the mesh and the skin, still without lamps and grille."""
    arches = [(s * axle, wheel_radius, wheel_radius + 0.055) for s in (1, -1)]
    shape = form(x0, x1, half * 2, height, lambda x: np.full_like(x, bottom), top, plan, side, nose, tail, crown, arches)
    skin = Skin((x1 - x0, half * 2, height), edge, shape, spacing)
    mesh = Mesh()
    skin.cut(lambda p, q: p[:, 2] - sill(p[:, 0]) + 0.03)  # vertices along the shoulder, so that it stays a clean line
    skin.cut(lambda p, q: p[:, 2] - sill(p[:, 0]) + 0.004)
    for ax, az, radius in arches:
        skin.cut(from_side(lambda x, z, ax=ax, az=az, radius=radius: np.hypot(x - ax, z - az) - radius - 0.06))
    skin.region(lambda p, q: q[2] - 0.035, TRIM, 0, BLACK)
    skin.region(lambda p, q: np.maximum(p[:, 2] - bottom - 0.075, 0.03 - q[2]), TRIM, 0, sill_tint)
    # The windows sit in one black band, the posts between them are part of it.
    band = side_windows(top, *windows, sill, drop)
    skin.region(from_side(band), TRIM, 0, BLACK)
    for a, b in posts:
        skin.region(from_side(pane(band, a, b)), GLASS, -0.007)
    for a, b, wide in screens:
        screen = box2(min(a, b), -wide, max(a, b), wide, 0.07)
        skin.region(from_top(lambda x, y, s=screen: s(x, y) - 0.022), TRIM, 0, BLACK)
        skin.region(from_top(screen), GLASS, -0.006)
    for points in doors:
        skin.gap(from_side(outline(points, 0.06)))
    if hood:
        skin.gap(from_top(box2(hood, -0.66, 9, 0.66, 0.05)))
    if lid:
        skin.gap(from_top(box2(-9, -0.64, lid, 0.64, 0.05)))
    for ax, az, radius in arches:
        skin.region(lambda p, q, ax=ax, az=az, radius=radius: np.maximum(np.hypot(p[:, 0] - ax, p[:, 2] - az) - radius, 0.42 - p[:, 1]), None, wall=0.035)
        arch(mesh, ax, az, radius + 0.004, half - 0.05, half - 0.36, bottom)
    return mesh, skin


def cabin(mesh, x_front, x_rear, half, floor, sill, dash):
    """Seats, dashboard and steering wheel, seen dimly through the windows"""
    tub(mesh, x_rear - 0.75, dash + 0.25, half, floor, sill)
    for y in (half * 0.52, -half * 0.52):
        seat(mesh, x_front, y, floor)
    block(mesh, INSIDE, (x_rear, 0, floor + 0.28), (0.5, half * 1.75, 0.18), 0.05, (0.05, 0.05, 0.055, 0), rounds=1, spacing=1)
    block(mesh, INSIDE, (x_rear - 0.30, 0, floor + 0.60), (0.15, half * 1.75, 0.62), 0.05, (0.05, 0.05, 0.055, 0), turn=(-14, 0, 0), rounds=1, spacing=1)
    block(mesh, INSIDE, (dash, 0, sill - 0.10), (0.5, half * 1.9, 0.22), 0.07, (0.03, 0.03, 0.033, 0), rounds=2, spacing=1)
    steering(mesh, dash - 0.36, half * 0.52, sill - 0.04)


def taxi():
    top = curve((-2.36, 0.80), (-2.24, 0.93), (-1.95, 0.972), (-1.60, 0.99), (-1.47, 1.02), (-1.08, 1.35), (-0.86, 1.435), (-0.35, 1.48), (0.05, 1.465), (0.24, 1.42), (0.86, 1.00), (1.00, 0.955), (1.6, 0.905), (2.05, 0.84), (2.22, 0.78), (2.28, 0.70))
    sill = curve((-2.4, 0.925), (0, 0.905), (2.3, 0.89))
    plan = curve((-2.36, 0.80), (-1.9, 0.855), (-0.8, 0.878), (0.6, 0.878), (1.7, 0.86), (2.28, 0.80))
    side = curve((0.18, 0.945), (0.30, 0.982), (0.52, 1.0), (0.74, 0.996), (0.86, 0.975), (0.905, 0.945), (0.94, 0.915), (1.2, 0.845), (1.40, 0.765), (1.5, 0.72))
    nose = (0.13, curve((0.18, 0.09), (0.28, 0.02), (0.36, 0.0), (0.50, 0.005), (0.56, 0.035), (0.80, 0.07)))
    tail = (0.10, curve((0.18, 0.09), (0.28, 0.02), (0.38, 0.0), (0.52, 0.005), (0.58, 0.03), (0.95, 0.06)))
    front = ((0.78, 0.26), (0.98, 0.5), (0.98, 0.93), (0.30, 1.40), (0.06, 1.42), (0.03, 0.26))
    rear = ((0.02, 0.26), (0.05, 1.42), (-0.80, 1.38), (-1.0, 1.10), (-1.0, 0.72), (-0.90, 0.55), (-0.72, 0.26))
    m, s = sedan("SM_Taxi", -2.36, 2.28, 1.35, 0.88, 0.32, top, sill, plan, side, nose, tail, ((0.27, 0.865, 0.645), (-1.055, -1.475, 0.62)),
                 ((0.08, 2), (-0.90, 0.0), (-2, -0.93)), (-1.42, 0.88), doors=(front, rear), hood=0.98, lid=-1.56)
    chrome = dict(material=TRIM, push=0.006, tint=CHROME)
    # Front: a wide grille with bars between square lamps, a black strip along the bumper
    s.region(from_front(box2(-0.76, 0.595, 0.76, 0.745, 0.02), 1.9), TRIM, 0.004, CHROME)
    s.region(from_front(box2(-0.36, 0.61, 0.36, 0.73, 0.012), 1.9), TRIM, -0.03, BLACK)
    for k in range(4):
        s.region(from_front(box2(-0.355, 0.628 + 0.026 * k, 0.355, 0.637 + 0.026 * k, 0.002), 1.9), TRIM, -0.004, CHROME)
    s.region(from_front(box2(0.375, 0.607, 0.745, 0.733, 0.02), 1.9), TRIM, -0.028, BLACK)
    s.region(from_front(box2(0.388, 0.618, 0.545, 0.722, 0.02), 1.9), HEAD, -0.012)
    s.region(from_front(box2(0.565, 0.618, 0.735, 0.722, 0.02), 1.9), HEAD, -0.012)
    s.region(from_front(box2(0.52, 0.415, 0.76, 0.475, 0.012), 1.85), SIDE_LAMP, 0.003)
    s.region(from_front(box2(-0.42, 0.27, 0.42, 0.36, 0.02), 1.9), TRIM, -0.03, BLACK)
    # Back: wide lamps, a black strip
    s.region(from_back(box2(-0.80, 0.655, 0.80, 0.84, 0.03), -2.0), TRIM, -0.006, DARK)
    s.region(from_back(box2(0.34, 0.668, 0.775, 0.827, 0.02), -2.0), TAIL, 0.004)
    s.region(from_back(box2(0.60, 0.675, 0.765, 0.745, 0.012), -2.0), SIDE_LAMP, 0.006)
    s.region(from_back(box2(0.35, 0.675, 0.47, 0.745, 0.012), -2.0), TAIL, 0.006, ids=lamp_ids(1))
    for low, high in ((0.37, 0.40), (0.505, 0.525)):
        s.region(lambda p, q, a=low, b=high: np.maximum(np.maximum(p[:, 2] - b, a - p[:, 2]), 1.75 - np.abs(p[:, 0])), TRIM, 0.008, DARK)
    s.region(from_side(box2(-0.93, 0.645, 0.93, 0.675, 0.012)), TRIM, 0.009, DARK)  # strip that protects the doors
    s.region(from_side(box2(-0.90, 0.692, 0.86, 0.85, 0.0)), PAINT, 0.0)
    x0, x1 = -0.02, 0.60
    s.region(from_side(box2(x0, 0.690, x1, 0.690 + (x1 - x0) / 4, 0.0)), PAINT, 0.0008, ids=lettered("taxi_door", x0, x1, 0.690, 0.690 + (x1 - x0) / 4))
    s.build(m)
    cabin(m, 0.12, -0.80, 0.70, 0.30, 0.88, 0.62)
    mirror(m, 0.70, 0.815, 0.965)
    for x in (0.16, -0.78):
        handle(m, x, 0.862, 0.80, CHROME)
    plate(m, "plate_taxi", 2.300, 0.46, True)
    plate(m, "plate_taxi", -2.345, 0.75, False)
    wiper(m, (0.95, 0.52, 0.985), (0.84, 0.02, 1.045)), wiper(m, (0.95, -0.12, 0.99), (0.84, -0.60, 1.035))
    # The sign on the roof: a lit box with a slanted front
    u = corners("taxi_sign")
    block(m, TRIM, (-0.20, 0, 1.485), (0.24, 0.62, 0.03), 0.012, BLACK, rounds=1, spacing=1)
    block(m, HEAD, (-0.20, 0, 1.565), (0.17, 0.52, 0.15), 0.03, (1, 0.55, 0.2, 0), lambda p: p * np.stack((1 - 1.6 * p[:, 2], np.ones(len(p)), np.ones(len(p))), 1), rounds=2, spacing=1, ids=(0.5, 1))
    for d in (1, -1):
        quad(m, HEAD, [(-0.20 + d * 0.0995, d * 0.235, 1.505), (-0.20 + d * 0.0995, -d * 0.235, 1.505), (-0.20 + d * 0.071, -d * 0.235, 1.625), (-0.20 + d * 0.071, d * 0.235, 1.625)], [(0.25 + a * 0.5, 2 + b) for a, b in u])
    m.save(OUT / "SM_Taxi.glb")
    wheel("SM_TaxiWheel", 0.32, 0.20, 0.205, "cap", (0.62, 0.63, 0.65, 0.1))
    return m


def police():
    top = curve((-2.42, 0.84), (-2.34, 0.965), (-2.05, 1.01), (-1.76, 1.03), (-1.66, 1.045), (-1.05, 1.335), (-0.72, 1.425), (-0.25, 1.465), (0.14, 1.44), (0.36, 1.385), (1.06, 0.99), (1.20, 0.945), (1.75, 0.875), (2.10, 0.785), (2.30, 0.69), (2.37, 0.60))
    sill = curve((-2.42, 0.965), (-1.0, 0.935), (0.4, 0.905), (2.37, 0.88))
    plan = curve((-2.42, 0.80), (-1.9, 0.885), (-1.3, 0.915), (0.0, 0.905), (1.3, 0.915), (1.9, 0.88), (2.37, 0.76))
    side = curve((0.17, 0.93), (0.30, 0.975), (0.50, 0.99), (0.70, 1.0), (0.80, 0.992), (0.90, 0.955), (0.94, 0.915), (1.2, 0.83), (1.38, 0.74), (1.48, 0.68))
    nose = (0.20, curve((0.17, 0.12), (0.27, 0.02), (0.40, 0.0), (0.52, 0.01), (0.60, 0.05), (0.80, 0.12)))
    tail = (0.14, curve((0.17, 0.12), (0.28, 0.03), (0.42, 0.0), (0.60, 0.02), (0.85, 0.0), (0.97, 0.02)))
    front = ((0.92, 0.26), (1.02, 0.45), (1.02, 0.92), (0.40, 1.37), (0.02, 1.40), (-0.02, 0.26))
    rear = ((-0.03, 0.26), (0.01, 1.40), (-0.70, 1.37), (-1.02, 1.12), (-1.02, 0.80), (-0.94, 0.60), (-0.80, 0.26))
    m, s = sedan("SM_Police", -2.42, 2.37, 1.40, 0.92, 0.33, top, sill, plan, side, nose, tail, ((0.38, 1.05, 0.645), (-1.06, -1.68, 0.60)),
                 ((0.03, 2), (-0.86, -0.05), (-2, -0.90)), (-1.50, 1.02), doors=(front, rear), hood=1.17, lid=-1.74, bottom=0.17)
    black = (0.012, 0.013, 0.016, 1)
    s.region(lambda p, q: p[:, 2] - 0.635 - 0.02 * p[:, 0], PAINT, 0, black)
    s.region(lambda p, q: np.maximum(p[:, 2] - 0.245, 0.03 - q[2]), TRIM, 0, DARK)
    # Front: thin lamps that run into a narrow grille, a large opening below
    lamp = outline(((0.36, 0.575), (0.95, 0.63), (0.95, 0.73), (0.80, 0.725), (0.36, 0.645)), 0.012)
    s.region(from_front(lamp, 1.72), TRIM, -0.02, BLACK)
    s.region(from_front(outline(((0.40, 0.588), (0.93, 0.639), (0.93, 0.655), (0.40, 0.604)), 0.004), 1.76), HEAD, -0.006)
    for y in (0.50, 0.62, 0.74):
        z = 0.632 + (y - 0.50) * 0.13
        s.region(from_front(box2(y - 0.040, z - 0.019, y + 0.040, z + 0.019, 0.010), 1.72), HEAD, -0.010)
    s.region(from_front(outline(((-0.34, 0.585), (0.34, 0.585), (0.34, 0.64), (-0.34, 0.64)), 0.012), 1.9), TRIM, -0.02, BLACK)
    s.region(from_front(outline(((-0.52, 0.255), (0.52, 0.255), (0.60, 0.42), (0.52, 0.49), (-0.52, 0.49), (-0.60, 0.42)), 0.025), 1.9), TRIM, -0.035, BLACK)
    for z in (0.30, 0.345, 0.39, 0.435):
        s.region(from_front(box2(-0.55, z - 0.004, 0.55, z + 0.004, 0.002), 1.9), TRIM, -0.012, DARK)
    s.region(from_front(outline(((0.66, 0.29), (0.84, 0.33), (0.84, 0.47), (0.70, 0.45)), 0.02), 1.7), TRIM, -0.03, BLACK)
    s.region(from_front(box2(0.70, 0.40, 0.83, 0.415, 0.004), 1.7), SIDE_LAMP, -0.004)
    # Back: one lamp over the whole width
    s.region(from_back(outline(((-0.95, 0.72), (0.95, 0.72), (0.95, 0.86), (0.60, 0.84), (-0.60, 0.84), (-0.95, 0.86)), 0.015), -1.9), TRIM, -0.012, BLACK)
    s.region(from_back(outline(((-0.93, 0.805), (0.93, 0.805), (0.93, 0.835), (0.60, 0.825), (-0.60, 0.825), (-0.93, 0.835)), 0.006), -1.9), TAIL, 0.002)
    s.region(from_back(box2(0.56, 0.735, 0.92, 0.79, 0.012), -1.9), TAIL, 0.002)
    s.region(from_back(box2(0.44, 0.74, 0.54, 0.785, 0.010), -1.9), TAIL, 0.002, ids=lamp_ids(1))
    s.region(from_back(box2(0.72, 0.735, 0.92, 0.755, 0.004), -1.9), SIDE_LAMP, 0.004)
    s.region(from_back(box2(-0.62, 0.23, 0.62, 0.36, 0.03), -1.9), TRIM, -0.01, BLACK)
    x0, x1 = -0.04, 0.84
    s.region(from_side(box2(x0, 0.668, x1, 0.668 + (x1 - x0) / 4, 0.0)), PAINT, 0.0008, ids=lettered("police_text", x0, x1, 0.668, 0.668 + (x1 - x0) / 4))
    s.build(m)
    cabin(m, 0.12, -0.82, 0.72, 0.29, 0.90, 0.66)
    mirror(m, 0.80, 0.84, 0.955, (0.11, 0.19, 0.12))
    for x in (0.10, -0.86):
        handle(m, x, 0.895, 0.80, (0.6, 0.6, 0.6, 1))
    plate(m, "plate_police", 2.392, 0.42, True)
    plate(m, "plate_police", -2.432, 0.56, False)
    wiper(m, (1.13, 0.56, 0.975), (1.0, 0.06, 1.045)), wiper(m, (1.13, -0.08, 0.99), (1.0, -0.56, 1.035))
    # The crest on the hood and on the trunk
    for x, d in ((1.62, 1), (-2.02, -1)):
        low, high = s.over(x + d * 0.10) + 0.003, s.over(x - d * 0.10) + 0.003
        quad(m, PAINT, [(x + d * 0.10, d * 0.10, low), (x + d * 0.10, -d * 0.10, low), (x - d * 0.10, -d * 0.10, high), (x - d * 0.10, d * 0.10, high)], corners("police_emblem"))
    # Light bar
    z = 1.475
    block(m, TRIM, (-0.12, 0, z + 0.02), (0.20, 1.10, 0.05), 0.015, BLACK, rounds=1, spacing=1)
    block(m, SIREN, (-0.12, 0.36, z + 0.085), (0.26, 0.42, 0.09), 0.035, both=True, spacing=1)
    block(m, TRIM, (-0.12, 0, z + 0.085), (0.25, 0.28, 0.095), 0.02, DARK, rounds=1, spacing=1)
    block(m, SIREN, (2.375, 0.27, 0.612), (0.02, 0.10, 0.028), 0.008, both=True, rounds=1, spacing=1)
    m.save(OUT / "SM_Police.glb")
    wheel("SM_PoliceWheel", 0.33, 0.225, 0.225, "steel", (0.10, 0.10, 0.105, 0.1))
    return m


def hatch():
    top = curve((-1.85, 1.02), (-1.80, 1.16), (-1.66, 1.33), (-1.42, 1.415), (-0.7, 1.468), (-0.05, 1.465), (0.26, 1.42), (0.44, 1.36), (1.06, 0.985), (1.18, 0.945), (1.55, 0.885), (1.82, 0.80), (1.98, 0.70), (2.04, 0.60))
    sill = curve((-1.85, 1.0), (-1.0, 0.955), (0.3, 0.905), (2.04, 0.87))
    plan = curve((-1.85, 0.76), (-1.5, 0.82), (-0.9, 0.848), (0.6, 0.845), (1.4, 0.83), (2.04, 0.72))
    side = curve((0.18, 0.94), (0.30, 0.98), (0.50, 1.0), (0.72, 0.995), (0.88, 0.965), (0.94, 0.925), (1.2, 0.855), (1.38, 0.775), (1.48, 0.72))
    nose = (0.20, curve((0.18, 0.08), (0.28, 0.01), (0.40, 0.0), (0.52, 0.01), (0.62, 0.05), (0.80, 0.12)))
    tail = (0.14, curve((0.18, 0.07), (0.28, 0.01), (0.42, 0.0), (0.58, 0.015), (0.75, 0.05), (0.98, 0.09), (1.18, 0.16), (1.36, 0.20)))
    front = ((0.78, 0.26), (0.94, 0.48), (0.94, 0.93), (0.42, 1.35), (0.0, 1.39), (-0.05, 0.26))
    rear = ((-0.06, 0.26), (-0.01, 1.39), (-0.78, 1.38), (-0.93, 1.15), (-0.88, 0.70), (-0.68, 0.26))
    m, s = sedan("SM_Hatch", -1.85, 2.04, 1.24, 0.85, 0.30, top, sill, plan, side, nose, tail, ((0.46, 1.05, 0.635),),
                 ((0.0, 2), (-0.80, -0.08), (-3, -0.85)), (-1.36, 1.0), doors=(front, rear), hood=1.15, drop=0.11)
    # The window in the tail, with a black band around it
    window = outline(((-0.62, 1.01), (0.62, 1.01), (0.53, 1.32), (-0.53, 1.32)), 0.07)
    s.region(from_back(lambda y, z: window(y, z) - 0.03, -1.3), TRIM, 0, BLACK)
    s.region(from_back(window, -1.3), GLASS, -0.007)
    s.gap(from_back(outline(((-0.70, 0.52), (0.70, 0.52), (0.70, 1.0), (0.60, 1.39), (-0.60, 1.39), (-0.70, 1.0)), 0.07), -1.2))
    # Front: big round lamps in dark pockets, a smiling lower opening
    s.region(from_front(outline(((0.40, 0.60), (0.56, 0.555), (0.80, 0.60), (0.84, 0.74), (0.70, 0.785), (0.46, 0.74)), 0.04), 1.4), TRIM, -0.025, BLACK)
    s.region(from_front(lambda y, z: np.abs(np.hypot(y - 0.61, z - 0.668) - 0.082) - 0.010, 1.4), HEAD, -0.008)
    s.region(from_front(lambda y, z: np.hypot(y - 0.61, z - 0.668) - 0.050, 1.4), HEAD, -0.014)
    s.region(from_front(box2(-0.36, 0.622, 0.36, 0.650, 0.01), 1.6), TRIM, -0.012, BLACK)
    s.region(from_front(outline(((-0.40, 0.27), (0.40, 0.27), (0.58, 0.40), (0.50, 0.47), (-0.50, 0.47), (-0.58, 0.40)), 0.03), 1.6), TRIM, -0.03, BLACK)
    for z in (0.32, 0.365, 0.41):
        s.region(from_front(box2(-0.50, z - 0.004, 0.50, z + 0.004, 0.002), 1.6), TRIM, -0.010, DARK)
    s.region(from_front(lambda y, z: np.hypot(y - 0.69, z - 0.40) - 0.036, 1.4), SIDE_LAMP, -0.004)
    # Back: upright lamps beside the window
    s.region(from_back(box2(0.615, 0.61, 0.80, 0.965, 0.085), -1.3), TRIM, 0, BLACK)
    s.region(from_back(lambda y, z: np.abs(np.hypot(y - 0.708, z - 0.872) - 0.058) - 0.013, -1.3), TAIL, 0.006)
    s.region(from_back(lambda y, z: np.hypot(y - 0.708, z - 0.872) - 0.026, -1.3), TAIL, 0.006)
    s.region(from_back(lambda y, z: np.hypot(y - 0.708, z - 0.705) - 0.048, -1.3), SIDE_LAMP, 0.006)
    s.region(from_back(box2(0.40, 0.37, 0.56, 0.405, 0.012), -1.4), TAIL, 0.003, ids=lamp_ids(1))
    s.region(from_back(box2(-0.60, 0.25, 0.60, 0.345, 0.03), -1.4), TRIM, -0.008, BLACK)
    s.build(m)
    cabin(m, 0.10, -0.76, 0.68, 0.29, 0.90, 0.66)
    mirror(m, 0.78, 0.785, 0.955, (0.10, 0.18, 0.13))
    for x in (0.09, -0.72):
        handle(m, x, 0.828, 0.81)
    plate(m, "plate_hatch", 2.052, 0.43, True)
    plate(m, "plate_hatch", -1.845, 0.62, False, 6)
    wiper(m, (1.12, 0.52, 0.975), (0.99, 0.02, 1.045)), wiper(m, (1.12, -0.10, 0.985), (0.99, -0.56, 1.035))
    z = s.over(-1.40)  # small wing above the window
    block(m, PAINT, (-1.50, 0, z - 0.004), (0.26, 1.06, 0.034), 0.016, turn=(7, 0, 0), spacing=1)
    block(m, TAIL, (-1.632, 0, z - 0.020), (0.015, 0.34, 0.016), 0.006, rounds=1, spacing=1, ids=(0.5, 0))
    u = corners("badge_hatch")
    quad(m, PAINT, [(-1.812, -0.36, 0.86), (-1.812, -0.12, 0.86), (-1.798, -0.12, 0.92), (-1.798, -0.36, 0.92)], u)
    m.save(OUT / "SM_Hatch.glb")
    wheel("SM_HatchWheel", 0.30, 0.185, 0.20, "spokes", (0.55, 0.56, 0.58, 0.1))
    return m


def hako():
    top = curve((-1.69, 1.70), (-1.62, 1.79), (-1.35, 1.86), (-0.4, 1.89), (0.55, 1.87), (0.88, 1.82), (1.04, 1.745), (1.44, 1.09), (1.52, 1.02), (1.62, 0.965), (1.70, 0.89), (1.735, 0.80))
    sill = curve((-1.69, 1.03), (1.735, 1.02))
    plan = curve((-1.69, 0.735), (-1.3, 0.752), (1.0, 0.755), (1.735, 0.70))
    side = curve((0.18, 0.955), (0.30, 0.99), (0.55, 1.0), (0.92, 0.995), (1.0, 0.98), (1.04, 0.958), (1.5, 0.925), (1.75, 0.88), (1.9, 0.83))
    nose = (0.09, curve((0.18, 0.06), (0.28, 0.0), (0.45, 0.0), (0.55, 0.02), (0.9, 0.05)))
    tail = (0.05, curve((0.18, 0.05), (0.28, 0.0), (0.45, 0.0), (0.52, 0.02), (1.05, 0.03), (1.8, 0.10)))
    front = ((0.66, 0.27), (0.80, 0.46), (1.42, 0.62), (1.42, 1.04), (1.02, 1.72), (0.46, 1.74), (0.44, 0.27))
    slide = ((0.43, 0.27), (0.45, 1.74), (-0.50, 1.75), (-0.52, 0.27))
    m, s = sedan("SM_Hako", -1.69, 1.735, 1.18, 0.755, 0.28, top, sill, plan, side, nose, tail, ((1.055, 1.43, 0.66),), ((0.50, 2), (-0.46, 0.41), (-1.42, -0.56)),
                 (-1.46, 1.36), doors=(front, slide), edge=0.10, crown=0.025, drop=0.15, height=1.7)
    s.gap(from_side(box2(-1.60, 0.93, -0.56, 0.945, 0.0)))  # the rail of the sliding door
    window = box2(-0.56, 1.05, 0.56, 1.62, 0.06)
    s.region(from_back(lambda y, z: window(y, z) - 0.025, -1.2), TRIM, 0, BLACK)
    s.region(from_back(window, -1.2), GLASS, -0.008)
    s.gap(from_back(box2(-0.63, 0.50, 0.63, 1.76, 0.07), -1.2))
    # A friendly face: round lamps joined by a dark band
    s.region(from_front(box2(-0.56, 0.695, 0.56, 0.835, 0.06), 1.3), TRIM, -0.010, BLACK)
    s.region(from_front(lambda y, z: np.hypot(y - 0.53, z - 0.765) - 0.112, 1.3), TRIM, 0.010, CHROME)
    s.region(from_front(lambda y, z: np.hypot(y - 0.53, z - 0.765) - 0.095, 1.3), HEAD, -0.004)
    s.region(from_front(box2(0.40, 0.55, 0.64, 0.60, 0.015), 1.3), SIDE_LAMP, 0.004)
    s.region(from_front(box2(-0.40, 0.28, 0.40, 0.36, 0.02), 1.3), TRIM, -0.02, BLACK)
    s.region(lambda p, q: np.maximum(np.maximum(p[:, 2] - 0.50, 0.40 - p[:, 2]), 1.52 - np.abs(p[:, 0])), TRIM, 0.012, DARK)  # bumpers
    # Upright lamps at the back corners
    s.region(from_back(box2(0.655, 0.66, 0.75, 1.02, 0.02), -1.5), TRIM, 0.0, BLACK)
    s.region(from_back(box2(0.665, 0.84, 0.745, 1.01, 0.012), -1.5), TAIL, 0.008)
    s.region(from_back(box2(0.665, 0.755, 0.745, 0.83, 0.012), -1.5), SIDE_LAMP, 0.008)
    s.region(from_back(box2(0.665, 0.67, 0.745, 0.745, 0.012), -1.5), TAIL, 0.008, ids=lamp_ids(1))
    s.build(m)
    cabin(m, 0.72, -0.35, 0.62, 0.50, 1.0, 1.24)
    mirror(m, 1.18, 0.70, 1.16, (0.07, 0.15, 0.20), 0.08, DARK)
    for x in (0.55, 0.32):
        handle(m, x, 0.752, 0.90, DARK)
    handle(m, -1.735, 0.0, 0.92, DARK, (0.03, 0.02, 0.03))
    plate(m, "plate_hako", 1.752, 0.45, True)
    plate(m, "plate_hako", -1.70, 0.62, False)
    wiper(m, (1.50, 0.44, 1.05), (1.405, 0.0, 1.17)), wiper(m, (1.50, -0.12, 1.055), (1.405, -0.52, 1.15))
    for y in (0.50, -0.50):  # roof rack
        m.tube(TRIM, (-1.20, y, 1.915), (0.50, y, 1.915), 0.014, 6, tint=DARK, caps=True)
        for x in (-1.1, -0.35, 0.4):
            m.tube(TRIM, (x, y, 1.85), (x, y, 1.915), 0.012, 5, tint=DARK)
    for x in (-1.0, -0.35, 0.3):
        m.tube(TRIM, (x, -0.50, 1.918), (x, 0.50, 1.918), 0.012, 6, tint=DARK)
    u = corners("badge_hako")
    quad(m, PAINT, [(-1.688, -0.60, 0.78), (-1.688, -0.32, 0.78), (-1.686, -0.32, 0.85), (-1.686, -0.60, 0.85)], u)
    m.save(OUT / "SM_Hako.glb")
    wheel("SM_HakoWheel", 0.28, 0.165, 0.175, "steel", (0.72, 0.72, 0.70, 0.1))
    return m


def truck():
    m = Mesh()
    top = curve((1.24, 2.16), (1.34, 2.25), (1.8, 2.29), (2.4, 2.27), (2.92, 2.20))
    side = curve((0.44, 0.97), (0.55, 1.0), (1.15, 1.0), (1.25, 0.985), (2.0, 0.93), (2.3, 0.88))
    nose = (0.12, curve((0.44, 0.05), (0.56, 0.0), (1.15, 0.01), (1.30, 0.04), (2.05, 0.26), (2.3, 0.36)))
    flat = curve((0, 0.0), (3, 0.0))
    ax, az, radius = 1.85, 0.38, 0.465
    shape = form(1.24, 2.92, 1.96, 1.8, lambda x: np.full_like(x, 0.45), top, curve((1.24, 0.98), (2.5, 0.98), (2.92, 0.95)), side, nose, (0.0, flat), 0.02, ((ax, az, radius),), 0.02)
    s = Skin((1.68, 1.96, 1.8), 0.11, shape, 0.13)
    s.region(lambda p, q: q[2] - 0.03, TRIM, 0, BLACK)
    s.region(lambda p, q: p[:, 2] - 0.66, TRIM, 0.0, DARK)
    s.region(from_side(outline(((1.62, 1.24), (2.60, 1.20), (2.42, 1.98), (1.62, 2.0)), 0.05)), TRIM, -0.004, BLACK)
    s.region(from_side(outline(((1.65, 1.265), (2.33, 1.24), (2.33, 1.965), (1.65, 1.975)), 0.04)), GLASS, -0.010)
    s.region(from_side(outline(((2.37, 1.24), (2.56, 1.225), (2.41, 1.90), (2.37, 1.90)), 0.02)), GLASS, -0.010)
    s.gap(from_side(outline(((1.55, 0.88), (1.55, 2.06), (2.46, 2.04), (2.68, 1.18), (2.68, 0.72), (2.42, 0.70), (2.28, 0.88)), 0.05)))
    screen = outline(((-0.86, 1.29), (0.86, 1.29), (0.80, 2.02), (-0.80, 2.02)), 0.07)
    s.region(from_front(lambda y, z: screen(y, z) - 0.028, 2.0), TRIM, 0, BLACK)
    s.region(from_front(screen, 2.0), GLASS, -0.008)
    s.region(from_front(box2(-0.70, 0.98, 0.70, 1.13, 0.02), 2.4), TRIM, -0.02, BLACK)
    for z in (1.015, 1.055, 1.095):
        s.region(from_front(box2(-0.68, z - 0.007, 0.68, z + 0.007, 0.003), 2.4), TRIM, -0.004, CHROME)
    s.region(from_front(box2(0.60, 0.70, 0.93, 0.86, 0.03), 2.4), TRIM, -0.02, BLACK)
    s.region(from_front(box2(0.62, 0.715, 0.82, 0.845, 0.025), 2.4), HEAD, -0.006)
    s.region(from_front(box2(0.84, 0.715, 0.92, 0.845, 0.015), 2.3), SIDE_LAMP, -0.002)
    s.region(from_front(box2(-0.45, 0.50, 0.45, 0.60, 0.02), 2.4), TRIM, -0.02, BLACK)
    s.region(lambda p, q: np.maximum(np.hypot(p[:, 0] - ax, p[:, 2] - az) - radius, 0.5 - p[:, 1]), None, wall=0.035)
    s.build(m)
    arch(m, ax, az, radius + 0.004, 0.93, 0.55, 0.45)
    tub(m, 1.35, 2.75, 0.88, 0.95, 1.22)
    for y in (0.48, -0.48):
        seat(m, 1.98, y, 0.95)
    block(m, INSIDE, (2.58, 0, 1.16), (0.4, 1.74, 0.22), 0.07, (0.03, 0.03, 0.033, 0), spacing=1)
    steering(m, 2.36, 0.48, 1.32, 0.21, 55)
    # The box: white panels between metal corners, on a frame
    x0, x1, half, z0, z1 = -2.98, 1.12, 1.02, 0.98, 2.88
    mid, long, white, metal = (x0 + x1) / 2, x1 - x0, (0.52, 0.52, 0.50, 1), (0.45, 0.46, 0.48, 0)
    block(m, PAINT, (mid, 0, (z0 + z1) / 2), (long - 0.03, half * 2 - 0.03, z1 - z0 - 0.03), 0.01, white, rounds=1, spacing=5)
    for z in (z0 + 0.04, z1 - 0.035):
        block(m, TRIM, (mid, half - 0.02, z), (long, 0.05, 0.09), 0.012, metal, rounds=1, spacing=5, both=True)
        for x in (x0 + 0.02, x1 - 0.02):
            block(m, TRIM, (x, 0, z), (0.05, half * 2, 0.09), 0.012, metal, rounds=1, spacing=5)
    for x in (x0 + 0.03, x1 - 0.03):
        block(m, TRIM, (x, half - 0.03, (z0 + z1) / 2), (0.07, 0.07, z1 - z0), 0.02, metal, rounds=1, spacing=5, both=True)
    for y in (0.0, 0.50):  # rear doors: bars, hinges
        block(m, TRIM, (x0 - 0.012, y + 0.05 if y == 0 else y, (z0 + z1) / 2), (0.025, 0.025, z1 - z0 - 0.12), 0.01, metal, rounds=1, spacing=5, both=True)
    m.quad(TRIM, (x0 + 0.012, -0.004, z0 + 0.1), (x0 + 0.012, 0.004, z0 + 0.1), (x0 + 0.012, 0.004, z1 - 0.1), (x0 + 0.012, -0.004, z1 - 0.1), tint=BLACK)
    for z in (1.25, 1.75, 2.25, 2.65):
        block(m, TRIM, (x0 - 0.004, half - 0.09, z), (0.03, 0.14, 0.05), 0.008, metal, rounds=1, spacing=5, both=True)
    w, h = 3.4, 3.4 * 488 / 1000
    for d in (1, -1):
        quad(m, PAINT, [(mid - d * w / 2, d * (half - 0.0135), z0 + 0.12), (mid + d * w / 2, d * (half - 0.0135), z0 + 0.12), (mid + d * w / 2, d * (half - 0.0135), z0 + 0.12 + h), (mid - d * w / 2, d * (half - 0.0135), z0 + 0.12 + h)], corners("truck_side"), white)
    quad(m, PAINT, [(x0 + 0.010, -0.80, 1.13), (x0 + 0.010, 0.80, 1.13), (x0 + 0.010, 0.80, 2.70), (x0 + 0.010, -0.80, 2.70)], corners("truck_back"), white)
    for y in (0.42, -0.42):
        block(m, TRIM, (-0.45, y, 0.80), (5.0, 0.09, 0.22), 0.01, BLACK, rounds=1, spacing=5)
    block(m, TRIM, (-0.93, 0, 0.945), (4.05, 1.9, 0.06), 0.01, BLACK, rounds=1, spacing=5)
    block(m, TRIM, (0.42, 0.70, 0.66), (0.62, 0.42, 0.40), 0.05, (0.3, 0.31, 0.32, 0), spacing=5)  # tank
    block(m, TRIM, (0.42, -0.70, 0.66), (0.45, 0.42, 0.36), 0.03, DARK, rounds=1, spacing=5)
    for z in (0.56, 0.78):  # guards between the wheels
        block(m, TRIM, (-0.62, 0.97, z), (0.90, 0.03, 0.09), 0.012, metal, rounds=1, spacing=5, both=True)
        block(m, TRIM, (-2.55, 0.97, z), (0.62, 0.03, 0.09), 0.012, metal, rounds=1, spacing=5, both=True)
    m.tube(TRIM, (-1.55, -0.6, 0.38), (-1.55, 0.6, 0.38), 0.09, 10, tint=BLACK)
    block(m, TRIM, (-1.55, 0, 0.38), (0.36, 0.40, 0.34), 0.12, BLACK, spacing=5)
    block(m, TRIM, (-1.55, 0.82, 0.90), (1.02, 0.44, 0.03), 0.01, DARK, rounds=1, spacing=5, both=True)
    block(m, RUBBER, (-2.08, 0.82, 0.60), (0.02, 0.42, 0.56), 0.006, rounds=1, spacing=5, both=True)
    block(m, TRIM, (-2.93, 0, 0.60), (0.09, 1.96, 0.14), 0.02, DARK, rounds=1, spacing=5)  # rear bumper
    for y, stuff, second in ((0.90, SIDE_LAMP, 0), (0.76, TAIL, 0), (0.62, TAIL, 1)):
        block(m, stuff, (-2.985, y, 0.78), (0.05, 0.125, 0.12), 0.02, rounds=1, spacing=5, both=True, ids=lamp_ids(second))
    block(m, TRIM, (-2.955, 0.76, 0.78), (0.04, 0.46, 0.16), 0.02, BLACK, rounds=1, spacing=5, both=True)
    for y in (0.0, 0.62):
        block(m, SIDE_LAMP, (2.44, y, 2.262), (0.10, 0.09, 0.035), 0.014, rounds=1, spacing=5, both=y > 0, ids=(0.5, 1))
    mirror(m, 2.62, 0.94, 1.62, (0.08, 0.17, 0.34), 0.16, DARK)
    handle(m, 1.70, 0.978, 1.08, DARK)
    plate(m, "plate_truck", 2.928, 0.78, True)
    plate(m, "plate_truck", -2.985, 0.60, False)
    for y0, y1 in ((0.62, 0.12), (-0.02, -0.52)):
        wiper(m, (2.89, y0, 1.25), (2.845, y1, 1.36))
    m.save(OUT / "SM_Truck.glb")
    wheel("SM_TruckWheel", 0.38, 0.22, 0.225, "steel", (0.7, 0.7, 0.69, 0.1))
    wheel("SM_TruckWheelRear", 0.38, 0.22, 0.225, "twin", (0.7, 0.7, 0.69, 0.1))
    return m


# ---- The coupe ----

def read_glb(path):
    """name -> list of (material number, points, normals, triangles) in our axes. The nodes' movements are applied."""
    data = path.read_bytes()
    size = struct.unpack("<I", data[12:16])[0]
    g, blob = json.loads(data[20:20 + size]), data[28 + size:]
    kinds = {5120: "i1", 5121: "u1", 5122: "<i2", 5123: "<u2", 5125: "<u4", 5126: "<f4"}
    widths = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}

    def array(index):
        a = g["accessors"][index]
        view = g["bufferViews"][a["bufferView"]]
        kind, width = np.dtype(kinds[a["componentType"]]), widths[a["type"]]
        step = view.get("byteStride", kind.itemsize * width)
        start = view.get("byteOffset", 0) + a.get("byteOffset", 0)
        rows = np.lib.stride_tricks.as_strided(np.frombuffer(blob, "u1", (a["count"] - 1) * step + kind.itemsize * width, start), (a["count"], kind.itemsize * width), (step, 1))
        values = rows.copy().view(kind).reshape(a["count"], width).astype("f8")
        return values / {5120: 127, 5121: 255, 5122: 32767, 5123: 65535}[a["componentType"]] if a.get("normalized") else values

    def matrix(node):
        m = np.eye(4)
        if "matrix" in node:
            return np.array(node["matrix"]).reshape(4, 4).T
        x, y, z, w = node.get("rotation", (0, 0, 0, 1))
        m[:3, :3] = ((1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)), (2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)), (2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)))
        m[:3, :3] = m[:3, :3] * np.array(node.get("scale", (1, 1, 1)))
        m[:3, 3] = node.get("translation", (0, 0, 0))
        return m

    found = {}

    def walk(index, above):
        node = g["nodes"][index]
        m = above @ matrix(node)
        for part in g["meshes"][node["mesh"]]["primitives"] if "mesh" in node else ():
            points = array(part["attributes"]["POSITION"]) @ m[:3, :3].T + m[:3, 3]
            normals = array(part["attributes"]["NORMAL"]) @ np.linalg.inv(m[:3, :3])
            normals /= np.linalg.norm(normals, axis=1, keepdims=True) + 1e-12
            ours = [np.stack((v[:, 2], -v[:, 0], v[:, 1]), 1) for v in (points, normals)]
            found.setdefault(node.get("name", f"node{index}"), []).append((part["material"], *ours, array(part["indices"]).astype("i8").reshape(-1, 3)))
        for child in node.get("children", ()):
            walk(child, m)

    for root in g["scenes"][0]["nodes"]:
        walk(root, np.eye(4))
    return found


def kitsune():
    source = read_glb(ASSETS / "cars/CarConcept.glb")
    # What carries the maker's logos, or is too small to matter: plate, emblem, wipers, pedals, handles, engine
    away = ("License", "InteriorSteeringEmblem", "BodyWindshieldWipers", "InteriorPedal", "InteriorSteeringHandle", "Engine", "InteriorCage", "InteriorRearHatch", "InteriorDoorR06", "InteriorDoorL06", "BodyDoorRHandle01", "BodyDoorLHandle01", "Axles", "Wheel")
    looks = {0: (TRIM, (0.05, 0.05, 0.05, 0)), 1: (GLASS, (1, 1, 1, 0)), 2: (TRIM, BLACK), 3: (INSIDE, (0.03, 0.03, 0.033, 0)), 4: (INSIDE, (0.02, 0.02, 0.02, 0)), 5: (TRIM, (0.4, 0.4, 0.42, 0)),
             6: (INSIDE, (0.22, 0.01, 0.01, 0)), 7: (INSIDE, (0.03, 0.03, 0.033, 0)), 8: (INSIDE, (0.01, 0.01, 0.01, 0)), 10: (PAINT, (0.03, 0.03, 0.033, 1)), 11: (PAINT, (1, 1, 1, 0)),
             12: (SIDE_LAMP, (1, 1, 1, 0)), 13: (TAIL, (1, 1, 1, 0)), 14: (HEAD, (1, 1, 1, 0)), 15: (RIM, (0.9, 0.92, 0.95, 0)), 28: (INSIDE, (0.03, 0.03, 0.033, 0))}
    m = Mesh()
    move, narrow = 0.0865, 0.92

    def add(mesh, material, tint, points, normals, triangles):
        """Lays the picture out by the direction each triangle faces, and tells lamps their side."""
        facing = np.abs(normals[triangles].mean(1))
        look = np.where(facing[:, 2] > 0.62, 2, np.where(facing[:, 0] > 0.68, 0, 1))
        for direction in range(3):
            if (look == direction).any():
                used, local = np.unique(triangles[look == direction], return_inverse=True)
                p = points[used]
                ids = np.stack(((p[:, 1] > 0).astype(float), np.zeros(len(p))), 1) if material in (HEAD, TAIL, SIDE_LAMP) else (0, 0)
                mesh.add(material, p, normals[used], layout(p, direction), local.reshape(-1, 3), ids, tint)

    for name, parts in source.items():
        if name.startswith(away) or name.startswith("node"):
            continue
        for number, points, normals, triangles in parts:
            material, tint = looks[number]
            if material == TRIM and name.startswith("Interior"):
                material = INSIDE
            p = (points - (move, 0, 0)) * (1, narrow, 1)
            n = normals * (1, 1 / narrow, 1)
            add(m, material, tint, p, n / np.linalg.norm(n, axis=1, keepdims=True), triangles)
    plate(m, "plate_kitsune", -2.012, 0.315, False)
    m.save(OUT / "SM_Kitsune.glb")
    # Its own rims in our tires. The brake pads would turn with the wheel, so they stay out.
    for name, radius, width in (("SM_KitsuneWheelFront", 0.37, 0.245), ("SM_KitsuneWheelRear", 0.38, 0.285)):
        w = Mesh()
        for part, number, points, normals, triangles in [(part, *piece) for part in ("WheelRearRRim", "WheelRearRBrakeDisc") for piece in source[part]]:
            grow = np.array((radius / 0.384, width / 0.28, radius / 0.384))
            p = (points - (-1.314, 0.982, 0.384)) * grow
            n = normals / grow
            tint = {20: (0.62, 0.63, 0.66, 0), 21: (0.035, 0.035, 0.038, 0), 17: (0.35, 0.34, 0.33, 0)}[number]
            add(w, RIM, tint, p, n / np.linalg.norm(n, axis=1, keepdims=True), triangles)
        tire(w, radius, width, radius * 0.80)
        w.save(OUT / f"{name}.glb")
    return m


CARS = {"kitsune": kitsune, "taxi": taxi, "police": police, "hatch": hatch, "hako": hako, "truck": truck}



if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    draw_sheet(OUT / "T_CarArt.png")
    for name in sys.argv[1:] or CARS:
        mesh = CARS[name]()
        low, high = mesh.bounds()
        print(name, mesh.triangle_count(), "triangles", np.round(low, 3), np.round(high, 3))
