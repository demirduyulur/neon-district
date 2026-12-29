"""The ground floors: every piece of wall near the crossing gets a shop, a door, a shutter or a garage with real depth.

Rebuild everything (A is ~/UnrealProjects/neon-assets, about 3 minutes, then about 8 minutes in Unreal):
    $A/tools/venv/bin/python Tools/city/shop_art.py
    $A/tools/venv/bin/python Tools/city/shops.py
    UnrealEditor-Cmd NeonDistrict.uproject -run=pythonscript -script=Tools/unreal/shops.py
This script writes to $A/build/shops/all: meshes/*.glb, meshes.json (what to import and how) and place.json.
The Unreal script copies place.json to build/shops when all meshes are in the project, because the map needs both to fit together.
    shops.py --kinds    writes one shop of each kind side by side into build/shops/test instead, to look at them

How it works: fronts.py cuts the walls into units. Each unit gets a kind that fits to its width, its depth and how busy the
street is, and a brand from names.py. A function per kind furnishes the room behind the wall. The part that all have in common
(pillars, sign band, steps) comes from dress(). The light of the ceiling lamps is worked out here for every point and stored in
the mesh, so the rooms are lit without noise and without real lamps. Neighbors are merged into meshes of up to 40 m.

What the materials read (Tools/unreal/shops.py):
    vertex color rgb  tint times the color of the light, alpha: see STYLE
    UV1.x             a random number per thing, UV1.y: light of the lamps, 0 to 1. On M_ShopLight how strongly it glows.
    M_ShopLight       UV1.x: STEADY, DYING or RUNNING
    M_ShopSign        see sign_numbers()
"""
import json
import math
import random
import sys
from collections import Counter, defaultdict
from pathlib import Path

import numpy as np
from shapely.geometry import Polygon

import base
import fronts
import names
from mesh import Mesh

OUT = Path.home() / "UnrealProjects/neon-assets/build/shops"
REACH = 330  # shops up to this distance from the crossing
TOP = fronts.SHOP_HEIGHT
DEPTHS = (1.6, 1.25, 0.9, 0.55, 0.3)  # of the rooms, the first one that fits into the building
CHUNK = 38  # meters, size of the merged meshes
LAMPS = 260
LAMP_REACH = 200  # real lamps only up to this distance
SIZE = 2048  # of the pictures

WHITE = (1.0, 1.0, 1.0)
BLACK = (0.012, 0.012, 0.014)
GOODS, PRINTS, SIGN, LIGHT, WALL, FLOOR, METAL, WOOD, GLASS = ("M_ShopGoods", "M_ShopPrints", "M_ShopSign", "M_ShopLight", "M_ShopWall", "M_ShopFloor", "M_ShopMetal", "M_ShopWood", "M_ShopGlass")
LIT = {GOODS, PRINTS, WALL, FLOOR, METAL, WOOD}  # materials that take the light of the lamps from the mesh
# Vertex alpha. Wall: which surface. Floor: likewise. Metal: 0 painted, 1 bare. Wood: 0 fine, 1 rough boards.
STYLE = {"paint": 0.0, "tiles": 0.2, "concrete": 0.4, "brick": 0.6, "stone": 0.8, "cloth": 1.0}
STEADY, DYING, RUNNING = 0.0, 0.5, 1.0  # what a lamp does


def rgb(color):
    """'#RRGGBB' or sRGB numbers as a linear color"""
    if isinstance(color, str):
        return names.linear(color)
    return tuple(c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in color)


def hue(h, s=1.0, v=1.0):
    """A strong linear color"""
    c = [min(max(abs((h + k) % 1 * 6 - 3) - 1, 0), 1) for k in (0, 2 / 3, 1 / 3)]
    return tuple(v * (1 - s + s * x) for x in c)


def mix(a, b, t):
    return tuple(x * (1 - t) + y * t for x, y in zip(a, b))


def crop(cell, shape):
    """The upper middle part of a picture that is `shape` times as wide as high"""
    x0, y0, x1, y1 = cell
    w, h = x1 - x0, y1 - y0
    if w / h > shape:
        m = (x0 + x1) / 2
        return m - h * shape / 2, y0, m + h * shape / 2, y1
    return x0, y0, x1, y0 + w / shape


class Cells:
    """Places in the pictures of shop_art.py, as (left, top, right, bottom) from 0 to 1."""

    def __init__(self, file):
        data = json.loads(Path(file).read_text())
        self.of = {}
        for sheet in ("goods", "prints"):
            for kind, cells in data[sheet].items():
                self.of[kind] = [((x0 + 1.2) / SIZE, (y0 + 1.2) / SIZE, (x1 - 1.2) / SIZE, (y1 - 1.2) / SIZE) for x0, y0, x1, y1 in cells]
        self.names = {key: tuple(v / SIZE for v in cell) for key, cell in data["names"].items()}
        self.tickers = [(y0 / SIZE, y1 / SIZE) for y0, y1 in data["tickers"]]


FACES = {  # corners as choices between low and high end of u, v, z: bottom left, bottom right, top right, top left as seen from outside
    "f": ((0, 1, 0), (1, 1, 0), (1, 1, 1), (0, 1, 1)), "k": ((1, 0, 0), (0, 0, 0), (0, 0, 1), (1, 0, 1)),
    "l": ((0, 0, 0), (0, 1, 0), (0, 1, 1), (0, 0, 1)), "r": ((1, 1, 0), (1, 0, 0), (1, 0, 1), (1, 1, 1)),
    "t": ((0, 1, 1), (1, 1, 1), (1, 0, 1), (0, 0, 1)), "b": ((0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)),
}
OUTWARD = {"f": (0, 1, 0), "k": (0, -1, 0), "l": (-1, 0, 0), "r": (1, 0, 0), "t": (0, 0, 1), "b": (0, 0, -1)}
TWO = np.array(((0, 1, 2), (0, 2, 3)), "i4")


class Kit:
    """Collects geometry. u to the right as seen from the street, v toward the street, z up, in meters.
    A row per corner: place, normal, uv, seed, light, tint, extra."""

    def __init__(self):
        self.rows, self.tris, self.count = defaultdict(list), defaultdict(list), Counter()

    def put(self, material, p, n, uv, t, light=1.0, tint=WHITE, extra=0.0, seed=0.0):
        row = np.empty((len(p), 14), "f4")
        row[:, 0:3], row[:, 3:6], row[:, 6:8], row[:, 8], row[:, 9], row[:, 10:13], row[:, 13] = p, n, uv, seed, light, tint, extra
        self.rows[material].append(row)
        self.tris[material].append(np.asarray(t, "i4") + self.count[material])
        self.count[material] += len(p)

    def boxes(self, material, low, high, faces="flrt", cell=None, light=1.0, tint=WHITE, extra=0.0, seed=0.0):
        """Many boxes at once. low, high: n x 3 corners. cell: place in the picture for the front, one or n of them.
        light, tint, seed: one for all or one per box."""
        ends = np.stack((np.atleast_2d(np.asarray(low, "f4")), np.atleast_2d(np.asarray(high, "f4"))), 1)  # n, 2, 3
        n, k = len(ends), len(faces)
        pick = np.array([FACES[f] for f in faces])  # k, 4, 3
        p = ends[:, pick, np.arange(3)]  # n, k, 4, 3
        normal = np.broadcast_to(np.array([OUTWARD[f] for f in faces], "f4")[None, :, None, :], p.shape)
        uv = np.empty((n, k, 4, 2), "f4")
        if cell is None:
            for i, f in enumerate(faces):
                a, b = {"f": (0, 2), "k": (0, 2), "l": (1, 2), "r": (1, 2), "t": (0, 1), "b": (0, 1)}[f]
                uv[:, i, :, 0], uv[:, i, :, 1] = p[:, i, :, a], -p[:, i, :, b]
        else:
            c = np.broadcast_to(np.atleast_2d(np.asarray(cell, "f4")), (n, 4))
            for i, f in enumerate(faces):
                x0, y0, x1, y1 = c.T
                if f == "l":
                    x1 = x0 + (x1 - x0) * 0.07
                elif f == "r":
                    x0 = x1 - (x1 - x0) * 0.07
                elif f == "t":
                    y1 = y0 + (y1 - y0) * 0.07
                elif f == "b":
                    y0 = y1 - (y1 - y0) * 0.07
                uv[:, i, :, 0] = np.stack((x0, x1, x1, x0), 1)
                uv[:, i, :, 1] = np.stack((y1, y1, y0, y0), 1)
        m = n * k * 4

        def each(value, width):
            value = np.asarray(value, "f4")
            if value.ndim == (1 if width == 1 else 2):
                return np.repeat(value, k * 4, 0)
            return value

        t = (np.arange(n * k)[:, None, None] * 4 + TWO[None]).reshape(-1, 3)
        self.put(material, p.reshape(m, 3), normal.reshape(m, 3), uv.reshape(m, 2), t, each(light, 1), each(tint, 3), extra, each(seed, 1))

    def box(self, material, u0, u1, v0, v1, z0, z1, faces="flrt", **more):
        self.boxes(material, (u0, v0, z0), (u1, v1, z1), faces, **more)

    def quad(self, material, a, b, c, d, cell=None, light=1.0, tint=WHITE, extra=0.0, seed=0.0):
        """Bottom left, bottom right, top right, top left as seen from the front."""
        p = np.array((a, b, c, d), "f4")
        normal = np.cross(p[3] - p[0], p[1] - p[0])
        size = np.linalg.norm(normal)
        if size < 1e-7:
            normal = np.cross(p[2] - p[0], p[1] - p[0])
            size = np.linalg.norm(normal) or 1
        if cell is None:
            w, h = np.linalg.norm(p[1] - p[0]), np.linalg.norm(p[3] - p[0])
            uv = ((0, h), (w, h), (w, 0), (0, 0))
        else:
            uv = ((cell[0], cell[3]), (cell[2], cell[3]), (cell[2], cell[1]), (cell[0], cell[1]))
        self.put(material, p, normal / size, uv, TWO, light, tint, extra, seed)

    def rings(self, material, points, radii, sides=8, cell=None, arc=(0, 2 * math.pi), caps=False, **more):
        """A tube through points. radii: one number or (across, deep) per point. arc: from where to where around the tube,
        0 is the front. cell: picture on that arc."""
        p, r = np.asarray(points, "f4"), np.asarray(radii, "f4")
        if r.ndim == 1:
            r = np.stack((r, r), 1)
        along = np.gradient(p, axis=0)
        along /= np.linalg.norm(along, axis=1)[:, None] + 1e-9
        turn = np.linspace(arc[0], arc[1], sides + 1)
        steep = abs(along[:, 2:3]) > 0.55
        x = np.where(steep, (1.0, 0, 0), np.cross(along, (0, 0, 1.0)))
        x = x - (x * along).sum(1)[:, None] * along
        x /= np.linalg.norm(x, axis=1)[:, None] + 1e-9
        y = np.cross(along, x)
        y = np.where((y * np.where(steep, (0, 1.0, 0), (0, 0, 1.0))).sum(1)[:, None] < 0, -y, y)
        s, c = np.sin(turn)[None, :, None], np.cos(turn)[None, :, None]
        out = s * x[:, None] * r[:, None, :1] + c * y[:, None] * r[:, None, 1:]
        place = (p[:, None] + out).reshape(-1, 3)
        # Slope of the surface along the tube, so that cones and shoulders are shaded right
        size = r.mean(1)
        length = np.concatenate(((0,), np.cumsum(np.linalg.norm(np.diff(p, axis=0), axis=1))))
        slope = np.gradient(size, length + np.arange(len(length)) * 1e-5)
        flat = s * x[:, None] / np.maximum(r[:, None, :1], 1e-4) + c * y[:, None] / np.maximum(r[:, None, 1:], 1e-4)
        flat /= np.linalg.norm(flat, axis=2)[:, :, None] + 1e-9
        normal = flat - along[:, None] * np.clip(slope, -4, 4)[:, None, None]
        normal = (normal / (np.linalg.norm(normal, axis=2)[:, :, None] + 1e-9)).reshape(-1, 3)
        if cell is None:
            uv = np.stack((np.tile(turn * float(size.max()), len(p)), np.repeat(-length, sides + 1)), 1)
        else:
            uv = np.stack((np.tile(np.linspace(cell[0], cell[2], sides + 1), len(p)), np.repeat(cell[3] + (cell[1] - cell[3]) * length / length[-1], sides + 1)), 1)
        i = (np.arange(len(p) - 1)[:, None] * (sides + 1) + np.arange(sides)).reshape(-1)
        j = i + sides + 1
        self.put(material, place, normal, uv, np.concatenate((np.stack((i, i + 1, j + 1), 1), np.stack((i, j + 1, j), 1))), **more)
        if caps:
            for end, sign in ((0, -1), (len(p) - 1, 1)):
                ring = place[end * (sides + 1):(end + 1) * (sides + 1) - 1]
                k = np.arange(1, len(ring) - 1)
                self.put(material, ring, along[end] * sign, uv[end * (sides + 1):(end + 1) * (sides + 1) - 1], np.stack((np.zeros_like(k), k, k + 1), 1), **more)

    def lathe(self, material, u, v, z, profile, sides=8, **more):
        """A turned shape. profile: (radius, height) from bottom to top."""
        self.rings(material, [(u, v, z + h) for _, h in profile], [max(r, 0.001) for r, _ in profile], sides, **more)

    def ball(self, material, at, radius, sides=8, layers=4, **more):
        r = np.broadcast_to(np.asarray(radius, "f4"), 3)
        a = np.linspace(-math.pi / 2, math.pi / 2, layers + 1)
        self.rings(material, [(at[0], at[1], at[2] + r[2] * math.sin(k)) for k in a], [(max(r[0] * math.cos(k), 0.001), max(r[1] * math.cos(k), 0.001)) for k in a], sides, **more)

    def add(self, other, at=(0, 0, 0), turn=0.0, scale=1.0, tilt=0.0):
        """Puts another kit in, tilted back, turned clockwise as seen from above (degrees), then moved."""
        c, s = math.cos(math.radians(turn)), math.sin(math.radians(turn))
        a, b = math.cos(math.radians(tilt)), math.sin(math.radians(tilt))
        m = np.array(((1, 0, 0), (0, a, b), (0, -b, a)), "f4") @ np.array(((c, s, 0), (-s, c, 0), (0, 0, 1)), "f4")
        for material, rows in other.rows.items():
            row = np.concatenate(rows)
            row[:, 0:3] = row[:, 0:3] * scale @ m + np.asarray(at, "f4")
            row[:, 3:6] = row[:, 3:6] @ m
            self.rows[material].append(row)
            self.tris[material].append(np.concatenate(other.tris[material]) + self.count[material])
            self.count[material] += len(row)

    def triangles(self):
        return sum(len(t) for parts in self.tris.values() for t in parts)


# ---- Furniture and people. All of it stands at u, v, z and looks toward the street. ----

def person(r, seated=False, staff=False, dummy=None):
    """A standing or sitting figure of about 350 to 700 triangles. dummy: color of a shop window doll."""
    k = Kit()
    skin = dummy or r.choice([(0.62, 0.38, 0.27), (0.5, 0.29, 0.2), (0.7, 0.47, 0.35), (0.28, 0.15, 0.09)])
    top = r.choice([(0.02, 0.02, 0.025), (0.05, 0.06, 0.1), (0.35, 0.33, 0.3), (0.3, 0.04, 0.04), (0.04, 0.1, 0.08), (0.45, 0.3, 0.05), (0.12, 0.14, 0.18), (0.5, 0.5, 0.52), (0.1, 0.05, 0.12), (0.2, 0.13, 0.07)]) if not staff else r.choice([(0.7, 0.7, 0.68), (0.02, 0.02, 0.03), (0.25, 0.02, 0.02)])
    legs = r.choice([(0.02, 0.02, 0.03), (0.03, 0.05, 0.12), (0.12, 0.1, 0.08), (0.05, 0.05, 0.05), (0.22, 0.2, 0.17)])
    hair = r.choice([(0.008, 0.007, 0.007), (0.012, 0.01, 0.009), (0.03, 0.015, 0.01), (0.12, 0.07, 0.03), (0.3, 0.28, 0.3), (0.35, 0.05, 0.15)])
    cloth = {"extra": STYLE["cloth"]}
    up = -0.13 if seated else 0.0
    if seated:
        for s in (-1, 1):
            k.rings(WALL, [(s * 0.09, 0.0, 0.75), (s * 0.12, 0.24, 0.76), (s * 0.14, 0.42, 0.74)], [0.085, 0.078, 0.062], 6, tint=legs, **cloth)
            k.rings(WALL, [(s * 0.14, 0.42, 0.76), (s * 0.13, 0.36, 0.5), (s * 0.13, 0.3, 0.32)], [0.062, 0.055, 0.045], 6, tint=legs, **cloth)
            k.box(WALL, s * 0.13 - 0.045, s * 0.13 + 0.045, 0.22, 0.46, 0.24, 0.33, "flrtkb", tint=(0.02, 0.02, 0.02), **cloth)
    else:
        step = r.uniform(-0.07, 0.07)
        shoe = dummy or r.choice([(0.02, 0.02, 0.02), (0.02, 0.02, 0.02), (0.6, 0.6, 0.6), (0.2, 0.1, 0.05)])
        for s in (-1, 1):
            q = s * step
            k.rings(WALL, [(s * 0.1, q, 0.06), (s * 0.095, 0.02 + q * 0.6, 0.47), (s * 0.085, 0, 0.88)], [(0.046, 0.055), (0.056, 0.064), (0.075, 0.085)], 7, tint=legs, **cloth)
            k.rings(WALL, [(s * 0.105, q - 0.1, 0.045), (s * 0.105, q - 0.05, 0.05), (s * 0.108, q + 0.08, 0.04), (s * 0.112, q + 0.16, 0.025)], [(0.03, 0.04), (0.042, 0.05), (0.045, 0.04), (0.02, 0.02)], 6, tint=shoe, **cloth)
    wide = r.uniform(0.9, 1.06)
    long_coat = not seated and not staff and r.random() < 0.4
    skirt = not seated and not staff and not long_coat and r.random() < 0.3
    if skirt:
        k.rings(WALL, [(0, 0, 0.5), (0, 0, 0.98)], [(0.21, 0.17), (0.14, 0.11)], 10, tint=r.choice([(0.02, 0.02, 0.03), (0.3, 0.05, 0.08), (0.25, 0.22, 0.18)]), **cloth)
    k.rings(WALL, [(0, 0, up + (0.6 if long_coat else 0.84)), (0, 0, up + 1.0), (0, 0.01, up + 1.22), (0, 0.0, up + 1.35), (0, -0.005, up + 1.42), (0, -0.01, up + 1.465)],
            [(0.2 * wide if long_coat else 0.165 * wide, 0.14 if long_coat else 0.12), (0.15 * wide, 0.11), (0.182 * wide, 0.125), (0.178 * wide, 0.108), (0.135 * wide, 0.085), (0.062, 0.06)], 11, tint=top, **cloth)
    if r.random() < 0.35 and not staff:  # hood or scarf
        k.rings(WALL, [(0, -0.03, up + 1.4), (0, -0.045, up + 1.45), (0, -0.03, up + 1.5)], [(0.1, 0.08), (0.115, 0.095), (0.08, 0.07)], 8, tint=mix(top, r.choice([WHITE, BLACK, (0.5, 0.05, 0.03)]), 0.4), **cloth)
    for s in (-1, 1):
        if seated or staff:
            elbow, hand = (s * 0.225 * wide, 0.05, up + 1.11), (s * 0.15, 0.32, up + 1.06)
        elif dummy and r.random() < 0.4:
            elbow, hand = (s * 0.33, -0.04, up + 1.16), (s * 0.18, 0.09, up + 1.0)
        elif r.random() < 0.3:
            elbow, hand = (s * 0.22 * wide, 0.02, up + 1.1), (s * 0.07, 0.24, up + 1.18)  # holds something
        else:
            elbow, hand = (s * 0.222 * wide, r.uniform(-0.05, 0.02), up + 1.12), (s * 0.215 * wide, r.uniform(0.02, 0.12), up + 0.88)
        shoulder = (s * 0.163 * wide, 0, up + 1.35)
        k.ball(WALL, shoulder, (0.053, 0.06, 0.055), 7, 4, tint=top, **cloth)
        k.rings(WALL, [shoulder, tuple((a + b) / 2 for a, b in zip(shoulder, elbow)), elbow, hand], [0.052, 0.05, 0.045, 0.034], 7, tint=top, **cloth)
        k.ball(WALL, tuple(h + (h - e) * 0.16 for h, e in zip(hand, elbow)), (0.03, 0.04, 0.042), 5, 3, tint=skin, **cloth)
    k.rings(WALL, [(0, -0.012, up + 1.43), (0, 0.003, up + 1.53)], [0.05, 0.048], 7, tint=skin, **cloth)
    k.rings(WALL, [(0, 0.03, up + 1.49), (0, 0.032, up + 1.51), (0, 0.026, up + 1.55), (0, 0.018, up + 1.61), (0, 0.012, up + 1.665), (0, 0.0, up + 1.72)], [(0.022, 0.028), (0.042, 0.055), (0.062, 0.08), (0.073, 0.09), (0.072, 0.086), (0.045, 0.055)], 10, tint=skin, **cloth)
    if not dummy:
        for s in (-1, 1):
            k.box(WALL, s * 0.028 - 0.012, s * 0.028 + 0.012, 0.09, 0.1055 - 0.004 * abs(s), up + 1.606, up + 1.615, "ft", tint=(0.01, 0.008, 0.008), **cloth)
            k.box(WALL, s * 0.029 - 0.016, s * 0.029 + 0.016, 0.085, 0.104, up + 1.632, up + 1.638, "fb", tint=hair, **cloth)
            k.ball(WALL, (s * 0.073, 0.012, up + 1.6), (0.012, 0.02, 0.03), 5, 2, tint=skin, **cloth)
        k.rings(WALL, [(0, 0.1, up + 1.615), (0, 0.118, up + 1.578), (0, 0.1, up + 1.568)], [0.006, 0.011, 0.006], 5, tint=skin, **cloth)
        k.box(WALL, -0.02, 0.02, 0.08, 0.1035, up + 1.542, up + 1.549, "ftb", tint=mix(skin, (0.35, 0.05, 0.05), 0.6), **cloth)
        low = 1.38 if r.random() < 0.4 else 1.54
        k.rings(WALL, [(0, -0.04, up + low), (0, -0.034, up + 1.58), (0, -0.022, up + 1.655), (0, -0.004, up + 1.7), (0, 0.0, up + 1.74), (0, 0.0, up + 1.757)], [(0.074, 0.06), (0.083, 0.077), (0.086, 0.09), (0.082, 0.096), (0.05, 0.062), (0.008, 0.008)], 10, tint=hair, **cloth)
        if staff:
            k.rings(WALL, [(0, 0.004, up + 1.66), (0, 0.004, up + 1.695)], [(0.088, 0.104), (0.084, 0.1)], 10, tint=(0.75, 0.72, 0.65), **cloth)
            k.box(WALL, -0.13, 0.13, 0.1, 0.135, up + 0.72, up + 1.2, "flrt", tint=r.choice([(0.02, 0.03, 0.06), (0.35, 0.03, 0.02), (0.03, 0.06, 0.04)]), **cloth)
        elif r.random() < 0.3:
            bag = r.choice([(0.02, 0.02, 0.02), (0.35, 0.2, 0.08), (0.05, 0.1, 0.25)])
            k.rings(WALL, [(0, -0.15, up + 1.0), (0, -0.16, up + 1.03), (0, -0.165, up + 1.2), (0, -0.15, up + 1.35), (0, -0.13, up + 1.39)], [(0.08, 0.05), (0.125, 0.085), (0.13, 0.09), (0.1, 0.06), (0.03, 0.02)], 9, tint=bag, **cloth)
    return k


def sneaker(r):
    """One shoe, 28 cm long, seen from its side"""
    k = Kit()
    body, sole = r.choice([hue(r.random(), 0.9, 0.7), (0.8, 0.8, 0.8), (0.02, 0.02, 0.02), hue(r.random(), 0.5, 0.9)]), r.choice([(0.85, 0.85, 0.85), (0.85, 0.85, 0.85), (0.1, 0.1, 0.1), hue(r.random(), 1, 0.9)])
    stripe = r.choice([hue(r.random(), 1, 0.9), (0.9, 0.9, 0.9), (0.02, 0.02, 0.02)])
    k.rings(WALL, [(-0.14, 0, 0.02), (-0.1, 0, 0.022), (0.05, 0, 0.018), (0.13, 0, 0.024), (0.15, 0, 0.03)], [(0.03, 0.02), (0.046, 0.024), (0.05, 0.02), (0.036, 0.02), (0.01, 0.01)], 6, tint=sole, extra=1.0)
    k.rings(WALL, [(-0.135, 0, 0.075), (-0.09, 0, 0.082), (-0.03, 0, 0.076), (0.04, 0, 0.058), (0.1, 0, 0.044), (0.143, 0, 0.034)], [(0.024, 0.05), (0.04, 0.058), (0.042, 0.05), (0.044, 0.034), (0.038, 0.024), (0.012, 0.01)], 7, tint=body, extra=1.0)
    k.quad(WALL, (-0.06, 0.047, 0.04), (0.0, 0.049, 0.035), (0.035, 0.043, 0.075), (-0.01, 0.044, 0.085), tint=stripe, extra=1.0)
    return k


def guitar(r):
    k = Kit()
    color = r.choice([(0.5, 0.02, 0.02), (0.02, 0.1, 0.35), (0.75, 0.35, 0.05), (0.8, 0.78, 0.7), (0.015, 0.015, 0.015), (0.05, 0.4, 0.35), (0.55, 0.05, 0.3)])
    outline = [(0, 0), (0.12, 0.01), (0.165, 0.08), (0.15, 0.17), (0.115, 0.215), (0.14, 0.29), (0.13, 0.37), (0.06, 0.36), (0.04, 0.32), (-0.04, 0.32), (-0.07, 0.4), (-0.135, 0.38), (-0.14, 0.29), (-0.115, 0.215), (-0.15, 0.17), (-0.165, 0.08), (-0.12, 0.01)]
    n = len(outline)
    front = [(x, 0.045, z) for x, z in outline]
    k.put(WALL, np.array([(0, 0.045, 0.19)] + front, "f4"), (0, 1, 0), (0, 0), [(0, 1 + i, 1 + (i + 1) % n) for i in range(n)], tint=color, extra=1.0)
    for i in range(n):
        a, b = outline[i], outline[(i + 1) % n]
        k.quad(WALL, (b[0], 0.0, b[1]), (b[0], 0.045, b[1]), (a[0], 0.045, a[1]), (a[0], 0.0, a[1]), tint=mix(color, BLACK, 0.4), extra=1.0)
    k.box(WALL, -0.07, 0.07, 0.045, 0.049, 0.09, 0.3, "f", tint=r.choice([(0.7, 0.7, 0.66), (0.02, 0.02, 0.02)]), extra=1.0)
    k.box(METAL, -0.045, 0.045, 0.049, 0.06, 0.1, 0.13, "flrt", extra=1.0)
    k.box(WOOD, -0.024, 0.024, 0.02, 0.055, 0.3, 0.86, "flr", tint=(0.65, 0.42, 0.2))
    k.box(WALL, -0.035, 0.035, 0.01, 0.045, 0.86, 1.0, "flrt", tint=color, extra=1.0)
    return k


def bouquet(r, size=0.16):
    """A bucket full of one sort of flowers"""
    k = Kit()
    k.lathe(METAL, 0, 0, 0, [(size * 0.62, 0), (size * 0.8, 0.26)], 8, extra=1.0, tint=(0.5, 0.52, 0.55))
    k.lathe(WALL, 0, 0, 0.26, [(size * 0.8, 0), (size * 1.0, 0.1), (size * 0.6, 0.2), (0.001, 0.22)], 7, tint=(0.008, 0.035, 0.01), extra=1.0)
    for i in range(9):  # leaves that stick out between the flowers
        a, q = i * 0.7 + r.uniform(-0.2, 0.2), size * r.uniform(1.15, 1.5)
        x, y, z = math.sin(a), math.cos(a), r.uniform(0.33, 0.5)
        side = np.array((y, -x, 0)) * 0.035
        root, tip = np.array((x * size * 0.6, y * size * 0.6, 0.32)), np.array((x * q, y * q, z))
        middle = (root + tip) / 2 + (0, 0, 0.04)
        for turn in (1, -1):
            k.quad(WALL, root, middle + side * turn, tip, middle - side * turn, tint=(0.02, r.uniform(0.07, 0.16), 0.015), extra=1.0)
    color = r.choice([(0.85, 0.02, 0.05), (0.9, 0.22, 0.4), (0.95, 0.6, 0.02), (0.9, 0.88, 0.84), (0.4, 0.08, 0.7), (0.95, 0.2, 0.02), (0.15, 0.22, 0.85), (0.85, 0.04, 0.45), (0.95, 0.5, 0.5)])
    sort = r.choice(("round", "round", "wide", "spikes", "tulips"))
    n = {"round": 15, "wide": 9, "spikes": 14, "tulips": 12}[sort]
    for i in range(n):
        a, q = i * 2.4, size * 1.25 * math.sqrt((i + 0.5) / n)
        x, y, z = math.sin(a) * q, math.cos(a) * q, 0.54 - 0.9 * q * q / size + r.uniform(-0.02, 0.04)
        c = mix(color, WHITE, r.uniform(0, 0.25))
        if sort == "round":
            k.lathe(WALL, x, y, z - 0.02, [(0.014, 0), (0.052, 0.03), (0.036, 0.056), (0.001, 0.064)], 7, tint=c, extra=1.0)
        elif sort == "wide":  # petals around a dark middle, turned to the street
            k.rings(WALL, [(x, y - 0.01, z), (x, y + 0.012, z + 0.004), (x, y + 0.02, z + 0.006)], [0.012, 0.072, 0.02], 8, tint=c, extra=1.0)
            k.ball(WALL, (x, y + 0.02, z + 0.006), (0.024, 0.014, 0.024), 5, 2, tint=(0.09, 0.04, 0.01), extra=1.0)
        elif sort == "spikes":
            k.rings(WALL, [(x, y, z - 0.12), (x * 1.1, y * 1.1, z), (x * 1.25, y * 1.25, z + 0.16)], [0.012, 0.028, 0.004], 5, tint=c, extra=1.0)
        else:
            k.lathe(WALL, x, y, z - 0.03, [(0.012, 0), (0.034, 0.025), (0.03, 0.06), (0.012, 0.085)], 6, tint=c, extra=1.0)
    return k


def plant(r, height=1.3):
    k = Kit()
    k.lathe(WALL, 0, 0, 0, [(0.13, 0), (0.18, 0.32), (0.16, 0.32), (0.15, 0.28)], 9, tint=r.choice([(0.6, 0.58, 0.54), (0.03, 0.03, 0.03), (0.35, 0.13, 0.06)]))
    green = r.choice([(0.02, 0.1, 0.025), (0.04, 0.14, 0.03), (0.02, 0.07, 0.03)])
    for i in range(16):
        a, up = i * 2.4 + r.uniform(-0.3, 0.3), r.uniform(0.45, 1.0) * height
        out = r.uniform(0.2, 0.42) * (1.25 - 0.5 * up / height)
        s, c = math.sin(a), math.cos(a)
        w = r.uniform(0.035, 0.06)
        root, mid, tip = np.array((s * 0.03, c * 0.03, 0.3)), np.array((s * out * 0.6, c * out * 0.6, up)), np.array((s * out * 1.25, c * out * 1.25, up * 0.82))
        side = np.array((c * w, -s * w, 0))
        for x, y, w0, w1 in ((root, mid, 0.25, 1.0), (mid, tip, 1.0, 0.1)):
            for flip in (1, -1):
                k.quad(WALL, x - side * w0 * flip, x + side * w0 * flip, y + side * w1 * flip, y - side * w1 * flip, tint=mix(green, (0.1, 0.25, 0.04), r.random() * 0.5), extra=1.0)
    return k


def plush(r):
    """A soft toy, 22 cm"""
    k = Kit()
    c = hue(r.random(), r.uniform(0.3, 0.85), 0.9)
    k.ball(WALL, (0, 0, 0.07), (0.08, 0.07, 0.075), 7, 3, tint=c, extra=1.0)
    k.ball(WALL, (0, 0.01, 0.17), (0.072, 0.066, 0.062), 7, 3, tint=c, extra=1.0)
    for s in (-1, 1):
        k.ball(WALL, (s * 0.05, 0, 0.225), (0.022, 0.014, 0.03), 5, 2, tint=mix(c, BLACK, 0.25), extra=1.0)
        k.box(WALL, s * 0.028 - 0.009, s * 0.028 + 0.009, 0.06, 0.08, 0.17, 0.19, "f", tint=BLACK, extra=1.0)
    return k


class Shop(Kit):
    """One unit: geometry, lamps and what belongs to it."""

    def __init__(self, art, r, width, depth, ground=(0.0, 0.0), top=TOP, slant=(0.0, 0.0), piers=(0.16, 0.16), brand=None, busy=0.5, wall="concrete", wall_tint=(0.3, 0.29, 0.28)):
        super().__init__()
        self.art, self.r, self.w, self.d, self.ground, self.top, self.slant, self.piers = art, r, width, depth, ground, top, slant, piers
        self.brand, self.busy, self.wall, self.wall_tint = brand, busy, wall, wall_tint
        self.l, self.e = piers[0], width - piers[1]  # the opening between the pillars
        self.h = min(r.uniform(2.85, 3.1), top - 0.85)  # its height
        self.glass, self.mist = Kit(), Kit()  # meshes of their own: glass isn't Nanite, and nobody bumps into steam
        self.lamps = []  # (u, v, z, strength, color)
        self.ambient = 0.16
        self.real_lamp = None  # (color, strength)
        self.overhang = 0.0  # how far an awning sticks out
        self.fog = (WHITE, 0.0)  # color and strength of the fog on the windows
        self.pillar = 0.35  # depth of the pillars. In front of a room its side walls continue them.

    def span(self, v):
        """Left and right end of the room at the depth v (0 to -d). Rooms at corners get narrower toward the back."""
        return self.l - v * self.slant[0], self.e + v * self.slant[1]

    def pick(self, kind):
        return self.r.choice(self.art.of[kind])

    # -- the room --

    def shell(self, floor=(0.5, 0.5, 0.5), floor_style=0.0, back=(0.75, 0.75, 0.75), side=None, back_style="paint", ceiling=(0.7, 0.7, 0.7), wood=False):
        d, h = self.d, self.h
        self.pillar = 0.0
        (l0, e0), (l1, e1) = self.span(0), self.span(-d)
        self.quad(FLOOR, (l0, 0.03, 0), (e0, 0.03, 0), (e1, -d, 0), (l1, -d, 0), tint=floor, extra=floor_style)
        self.quad(WALL, (l1, -d, h), (e1, -d, h), (e0, 0.03, h), (l0, 0.03, h), tint=ceiling)
        m, x = (WOOD, 1.0) if wood else (WALL, STYLE[back_style])
        self.quad(m, (l1, -d, 0), (e1, -d, 0), (e1, -d, h), (l1, -d, h), tint=back, extra=x)
        self.quad(m, (l0, 0.0, 0), (l1, -d, 0), (l1, -d, h), (l0, 0.0, h), tint=side or back, extra=x)
        self.quad(m, (e1, -d, 0), (e0, 0.0, 0), (e0, 0.0, h), (e1, -d, h), tint=side or back, extra=x)

    def panels(self, strength=0.1, color=WHITE, power=1.0, rows=1, size=(1.1, 0.22), step=1.6):
        """Glowing lamps in the ceiling. strength is the glow, power the light that falls on things."""
        l, e = self.span(-self.d * 0.55)
        n = max(1, round((e - l) / step))
        for i in range(n):
            u = l + (e - l) * (i + 0.5) / n
            for j in range(rows):
                v = -self.d * (j + 0.6) / (rows + 0.2)
                w = min(size[0], (e - l) / n * 0.8) / 2
                self.quad(LIGHT, (u - w, v - size[1] / 2, self.h - 0.012), (u + w, v - size[1] / 2, self.h - 0.012), (u + w, v + size[1] / 2, self.h - 0.012), (u - w, v + size[1] / 2, self.h - 0.012), light=strength, tint=color)
                self.lamps.append((u, v, self.h - 0.05, power / rows, color))

    def lamp(self, u, v, z, color, power):
        self.lamps.append((u, v, z, power, color))

    def spots(self, n, color=(1, 0.86, 0.68), power=0.8):
        """Small spotlights on a rail"""
        l, e = self.span(-0.4)
        self.box(METAL, l + 0.1, e - 0.1, -0.42, -0.38, self.h - 0.06, self.h - 0.02, "fb", tint=BLACK)
        for i in range(n):
            u = l + (e - l) * (i + 0.5) / n
            self.rings(METAL, [(u, -0.4, self.h - 0.06), (u, -0.5, self.h - 0.2)], [0.045, 0.05], 7, tint=BLACK)
            self.ball(LIGHT, (u, -0.505, self.h - 0.205), 0.04, 6, 3, light=0.7, tint=color)
            self.lamp(u, -0.45, self.h - 0.15, color, power)

    # -- goods --

    def goods(self, u0, u1, v, z, tall, kinds, deep=0.2, light=1.0, gap=0.012, same=(2, 4)):
        """One row of products side by side with their fronts at v. Real shops put several of the same next to each other."""
        r, u = self.r, u0
        size = {"bottle": (0.072, 0.215), "can": (0.066, 0.115), "bag": (0.17, 0.225), "cup": (0.105, 0.11), "flatbox": (0.15, 0.10), "tallbox": (0.075, 0.13), "bento": (0.21, 0.14), "riceball": (0.09, 0.09),
                "magazine": (0.21, 0.285), "record": (0.31, 0.31), "spirit": (0.08, 0.29), "phone": (0.075, 0.15)}
        low, high, cells, lights = [], [], [], []
        while u < u1 - 0.05:
            kind = r.choice(kinds)
            w, h = size[kind]
            scale = min(1.0, tall / h) * r.uniform(0.92, 1.0)
            w, h, cell = w * scale, h * scale, self.pick(kind)
            high_enough = min(int(tall / (h + 0.003)), 3 if kind in ("can", "cup", "flatbox", "tallbox", "riceball", "bento") else 1)
            stack = r.randint(max(1, high_enough - 1), max(1, high_enough))
            for _ in range(r.randint(*same)):
                if u + w > u1:
                    break
                back = r.uniform(0, 0.03) + (0.12 if r.random() < 0.06 else 0)
                if kind in ("bottle", "can", "cup", "spirit"):
                    q = w / 2
                    shape = {"bottle": [(q * 0.92, 0), (q, h * 0.08), (q, h * 0.74), (q * 0.42, h * 0.91), (q * 0.42, h)], "can": [(q, 0), (q, h)], "cup": [(q * 0.76, 0), (q, h)], "spirit": [(q, 0), (q, h * 0.62), (q * 0.36, h * 0.76), (q * 0.36, h)]}[kind]
                    for level in range(stack):
                        self.lathe(GOODS, u + q, v - q - back, z + level * h, shape, 5, cell=cell, arc=(-math.pi / 2, math.pi / 2), light=light, seed=r.random())
                    if kind in ("can", "cup"):
                        low.append((u + 0.003, v - back - w, z + stack * h - 0.004)), high.append((u + w - 0.003, v - back - 0.012, z + stack * h - 0.001)), cells.append(cell), lights.append(light)
                else:
                    for level in range(stack):
                        low.append((u, v - back - deep, z + level * h)), high.append((u + w, v - back - (r.uniform(0, 0.008) if level else 0), z + (level + 1) * h - 0.001)), cells.append(cell), lights.append(light)
                u += w + gap
            u += r.uniform(0, 0.02)
        if low:
            self.boxes(GOODS, low, high, "flrt", cell=np.array(cells), light=np.array(lights))

    def shelf(self, u0, u1, back, deep, z0, z1, rows, kinds, metal=(0.65, 0.66, 0.68), tags=True, light=1.0, lit_edge=None, wood=False, top_row=True):
        """A shelf with goods. back is the depth of its rear side, z0 the lowest board."""
        front = back + deep
        step = (z1 - z0) / rows
        m = WOOD if wood else METAL
        self.box(m, u0, u1, back, front, max(z0 - 0.1, 0), z0, "ft", tint=mix(metal, BLACK, 0.4), light=light)
        self.quad(WALL, (u0, back + 0.01, z0), (u1, back + 0.01, z0), (u1, back + 0.01, z1), (u0, back + 0.01, z1), tint=mix(metal, WHITE, 0.3), light=light * 0.8)
        for s in (u0, u1 - 0.02):
            self.box(m, s, s + 0.02, back, front, 0, z1, "flr", tint=metal, light=light)
        for i in range(rows):
            z = z0 + i * step
            if i:
                self.box(m, u0, u1, back, front, z - 0.022, z, "ftb", tint=metal, light=light)
            if tags:
                cell = self.pick("strip")
                part = min(1.0, (u1 - u0) / 4)
                x = self.r.uniform(0, 1 - part) * (cell[2] - cell[0]) + cell[0]
                self.quad(GOODS, (u0, front + 0.004, z - 0.034), (u1, front + 0.004, z - 0.034), (u1, front + 0.004, z + 0.004), (u0, front + 0.004, z + 0.004), cell=(x, cell[1], x + part * (cell[2] - cell[0]), cell[3]), light=light)
            if lit_edge:
                self.box(LIGHT, u0 + 0.02, u1 - 0.02, front - 0.05, front - 0.03, z + step - 0.04, z + step - 0.025, "fb", tint=lit_edge, light=0.25)
            # Boards above keep the light out, so lower rows are a little darker
            shade = light * (1.0 if i == rows - 1 else 0.86)
            row_kinds = kinds[i % len(kinds)] if isinstance(kinds[0], (list, tuple)) else kinds
            if i < rows - 1 or top_row:
                self.goods(u0 + 0.03, u1 - 0.03, front - 0.02, z, step - 0.05, row_kinds, deep=min(deep - 0.06, 0.2), light=shade)

    def poster(self, u, z, w, v, kind="poster", cell=None, h=None, light=1.0, thick=0.012, tint=WHITE):
        """A print on a wall or window, with its lower left corner at u, z."""
        cell = cell or self.pick(kind)
        h = h or w * (cell[3] - cell[1]) / (cell[2] - cell[0])
        self.box(PRINTS if kind in ("poster", "menu", "board", "screen", "vending", "noren", "shutter") else GOODS, u, u + w, v, v + thick, z, z + h, "flrt", cell=cell, light=light, tint=tint)
        return h

    def menus(self, u0, u1, z, h, v, light=1.0):
        """Menu boards side by side, twice as wide as high"""
        n = max(1, int((u1 - u0) / (h * 2 + 0.04)))
        w = min((u1 - u0) / n - 0.04, h * 2)
        first = self.r.randrange(3)
        for i in range(n):
            x = u0 + (u1 - u0) * (i + 0.5) / n - w / 2
            self.poster(x, z, w, v, "menu", crop(self.art.of["menu"][(first + i) % 3], w / h), h, light, 0.03)

    def screen(self, u, z, w, v, light=1.0, thick=0.05, cell=None):
        """A switched-on screen. It glows by itself, so it doesn't take the light of the room."""
        cell = cell or self.pick("screen")
        h = w * 9 / 16
        self.box(METAL, u - 0.015, u + w + 0.015, v, v + thick, z - 0.015, z + h + 0.015, "flrtb", tint=BLACK)
        self.fixed(PRINTS, u, u + w, v + thick + 0.003, z, z + h, cell, light)
        return h

    def fixed(self, material, u0, u1, v, z0, z1, cell, light, tint=WHITE):
        """A picture that glows by itself. Light above 1 marks it for bake(), which leaves it alone."""
        self.quad(material, (u0, v, z0), (u1, v, z0), (u1, v, z1), (u0, v, z1), cell=cell, light=10 + light, tint=tint)

    # -- the front --

    def pane(self, u0, u1, z0, z1, v=-0.03):
        # Alpha: how much of the glass is fogged. The color of the fog is the light behind it.
        self.glass.quad(GLASS, (u0, v, z0), (u1, v, z0), (u1, v, z1), (u0, v, z1), seed=self.r.random(), tint=self.fog[0], extra=self.fog[1])

    def frame(self, u0, u1, z0, z1, v=-0.03, bar=0.05, color=(0.05, 0.05, 0.055), bare=0.0, bars=(), light=0.25):
        """A metal frame around an opening, with upright bars at the given places."""
        for a, b, c, d in ((u0, u1, z1 - bar, z1), (u0, u1, z0, z0 + bar), (u0, u0 + bar, z0, z1), (u1 - bar, u1, z0, z1), *((x - bar / 2, x + bar / 2, z0, z1) for x in bars)):
            self.box(METAL, a, b, v - 0.035, v + 0.035, c, d, "flrtb", tint=color, extra=bare, light=light)

    def doors(self, u, w, h=2.25, color=(0.35, 0.36, 0.38), leaves=2, v=-0.05, stickers=True, wood=False, bare=1.0):
        """Closed sliding glass doors"""
        m = WOOD if wood else METAL
        step = w / leaves
        for i in range(leaves):
            a = u + i * step
            for x0, x1, z0, z1 in ((a, a + 0.05, 0, h), (a + step - 0.05, a + step, 0, h), (a, a + step, h - 0.07, h), (a, a + step, 0, 0.12)):
                self.box(m, x0, x1, v - 0.025, v + 0.025, z0, z1, "flrtb", tint=color, extra=bare, light=0.35)
            self.pane(a + 0.05, a + step - 0.05, 0.12, h - 0.07, v)
            grip = a + step - 0.12 if i % 2 == 0 else a + 0.09
            self.box(METAL, grip, grip + 0.025, v + 0.03, v + 0.06, 0.85, 1.25, "flrtb", extra=1.0, tint=(0.7, 0.7, 0.7), light=0.4)
            if stickers and self.r.random() < 0.8:
                self.poster(a + step * 0.28, 1.1 + self.r.uniform(-0.1, 0.25), 0.17, v + 0.004, "card", thick=0.003, light=0.7)
        self.box(METAL, u - 0.05, u + w + 0.05, v - 0.09, v + 0.06, h, h + 0.14, "flrtb", tint=color, extra=bare, light=0.3)

    def windows(self, u0, u1, low=0.0, base=None, color=(0.05, 0.05, 0.055), step=1.5, wood=False, top=None, v=-0.03):
        """Shop windows from u0 to u1 above a low wall"""
        if u1 - u0 < 0.25:
            return
        top = top or self.h
        n = max(1, round((u1 - u0) / step))
        if low > 0.05:
            m, tint, extra = base or (WALL, self.wall_tint, STYLE[self.wall])
            self.box(m, u0, u1, v - 0.08, v + 0.05, 0, low, "ftk", tint=tint, extra=extra, light=0.15)
        self.frame(u0, u1, low, top, v=v, color=color, bars=[u0 + (u1 - u0) * i / n for i in range(1, n)])
        self.pane(u0 + 0.05, u1 - 0.05, low + 0.05, top - 0.05, v)

    def above(self, z, color=(0.05, 0.05, 0.055)):
        """A window strip above doors, up to the sign"""
        if self.h - z > 0.12:
            self.frame(self.l, self.e, z, self.h, color=color, bar=0.04)
            self.pane(self.l + 0.04, self.e - 0.04, z + 0.04, self.h - 0.04)

    def cloth(self, u0, u1, z0, z1, v, cell, parts=4, light=0.6):
        """A noren: a short curtain cut into strips that hang a little unevenly"""
        self.rings(WOOD, [(u0 - 0.08, v, z1 + 0.02), (u1 + 0.08, v, z1 + 0.02)], [0.016, 0.016], 5, tint=(0.3, 0.18, 0.08), light=light)
        w = (u1 - u0) / parts
        for i in range(parts):
            a, b = u0 + i * w + 0.008, u0 + (i + 1) * w - 0.008
            x0, x1 = cell[0] + (cell[2] - cell[0]) * i / parts, cell[0] + (cell[2] - cell[0]) * (i + 1) / parts
            swing = self.r.uniform(-0.03, 0.05)
            for k in range(3):
                t0, t1 = k / 3, (k + 1) / 3
                bend = [swing * t * t + 0.018 * math.sin(i * 2 + t * 4) for t in (t0, t1)]
                self.quad(PRINTS, (a, v + bend[1], z1 - (z1 - z0) * t1), (b, v + bend[1] * 0.6, z1 - (z1 - z0) * t1), (b, v + bend[0] * 0.6, z1 - (z1 - z0) * t0), (a, v + bend[0], z1 - (z1 - z0) * t0),
                          cell=(x0, cell[1] + (cell[3] - cell[1]) * t0, x1, cell[1] + (cell[3] - cell[1]) * t1), light=light)

    def lantern(self, u, v, z, size=0.2, color=(1, 0.06, 0.025), glow=0.14, word="izakaya|0"):
        """A paper lantern that hangs with its middle at z. word: written on its front from top to bottom."""
        a = np.linspace(-1.15, 1.15, 11)
        points = [(u, v, z + size * 1.25 * math.sin(x) / math.sin(1.15)) for x in a]
        radii = [size * math.cos(x * 0.86) * (1.0 if i % 2 else 0.955) for i, x in enumerate(a)]
        # The bulb makes the middle brighter than both ends
        shine = [glow * (0.5 + 0.65 * math.cos(x) ** 2) for x in a]
        side = 0.75 if word else 0.0
        n = 7 if word else 10
        self.rings(LIGHT, points, radii, n, light=np.repeat(shine, n + 1), tint=color, arc=(side, 2 * math.pi - side))
        if word:
            alpha, seed, _ = sign_numbers(color, 0)
            self.rings(SIGN, points, radii, 5, cell=self.art.names[word], light=np.repeat(shine, 6), tint=(0.02, 0.008, 0.008), extra=alpha, seed=seed, arc=(-side, side))
        for s in (-1, 1):
            self.lathe(METAL, u, v, z + s * size * 1.25 - 0.02, [(size * 0.56, 0), (size * 0.56, 0.045)], 8, tint=BLACK, caps=True)
        self.rings(METAL, [(u, v, z + size * 1.25), (u, v, z + size * 1.25 + 0.16)], [0.006, 0.006], 4, tint=BLACK)

    def stool(self, u, v, h=0.72, color=(0.5, 0.03, 0.03)):
        self.lathe(METAL, u, v, 0, [(0.17, 0), (0.16, 0.02), (0.03, 0.04), (0.025, h - 0.08)], 8, extra=1.0, tint=(0.6, 0.6, 0.62))
        self.lathe(WALL, u, v, h - 0.08, [(0.15, 0), (0.17, 0.02), (0.17, 0.06), (0.14, 0.08), (0.001, 0.08)], 9, tint=color, extra=1.0)

    def counter(self, u0, u1, v0, v1, h, front=WOOD, tint=(0.3, 0.16, 0.08), top=(0.35, 0.2, 0.1), extra=0.0):
        self.box(front, u0, u1, v0, v1 - 0.05, 0, h - 0.05, "flr", tint=tint, extra=extra)
        self.box(WOOD, u0 - 0.03, u1 + 0.03, v0, v1, h - 0.05, h, "flrtb", tint=top)

    def register(self, u, v, z):
        self.box(WALL, u - 0.16, u + 0.16, v - 0.18, v + 0.12, z, z + 0.09, "flrt", tint=(0.08, 0.08, 0.09))
        self.box(METAL, u - 0.14, u + 0.14, v + 0.0, v + 0.03, z + 0.12, z + 0.32, "flrtb", tint=BLACK)
        self.fixed(PRINTS, u - 0.12, u + 0.12, v + 0.034, z + 0.14, z + 0.3, self.pick("screen"), 0.5)

    def pendant(self, u, v, z, color=(1, 0.75, 0.45), shade=(0.03, 0.03, 0.03), power=0.6, size=0.16):
        """A lamp on a cable"""
        self.rings(METAL, [(u, v, z + 0.1), (u, v, self.h)], [0.006, 0.006], 4, tint=BLACK)
        self.lathe(METAL, u, v, z - 0.05, [(size, 0), (size * 0.8, 0.09), (0.03, 0.17)], 10, tint=shade)
        self.ball(LIGHT, (u, v, z - 0.045), (size * 0.62, size * 0.62, 0.045), 8, 3, light=0.45, tint=color)
        self.lamp(u, v, z - 0.1, color, power)

    # -- signs --

    def fixed_name(self, cell, u0, u1, v, z0, z1, ink, ground, mode, glow, box=None):
        """A name on a flat piece. box: the whole piece (u0, u1, z0, z1), the name keeps its shape inside u0 to u1 and z0 to z1."""
        shape = (cell[2] - cell[0]) / (cell[3] - cell[1])
        w, h = u1 - u0, z1 - z0
        if w / h > shape:
            c, w = (u0 + u1) / 2, h * shape
            u0, u1 = c - w / 2, c + w / 2
        else:
            c, h = (z0 + z1) / 2, w / shape
            z0, z1 = c - h / 2, c + h / 2
        b = box or (u0, u1, z0, z1)
        xs, zs = [min(b[0], u0), u0, u1, max(b[1], u1)], [min(b[2], z0), z0, z1, max(b[3], z1)]
        alpha, seed, base = sign_numbers(ground, mode)
        empty = (cell[0] + 0.0008, cell[1] + 0.0008)  # a corner of the cell without letters
        for i in range(3):
            for j in range(3):
                if xs[i + 1] - xs[i] < 1e-4 or zs[j + 1] - zs[j] < 1e-4:
                    continue
                if i == j == 1:
                    uv = ((cell[0], cell[3]), (cell[2], cell[3]), (cell[2], cell[1]), (cell[0], cell[1]))
                else:
                    uv = (empty,) * 4
                # Light boxes are a little darker at their edges
                edge = [base + glow * (0.72 if (box and (x in (0, 3) or y in (0, 3))) else 1.0) for x, y in ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))]
                p = ((xs[i], v, zs[j]), (xs[i + 1], v, zs[j]), (xs[i + 1], v, zs[j + 1]), (xs[i], v, zs[j + 1]))
                self.put(SIGN, np.array(p, "f4"), (0, 1, 0), uv, TWO, np.array(edge, "f4"), ink, alpha, seed)

    def ticker(self, u0, u1, v, z0, z1, line, color):
        """An LED sign with running text. line: 0 weather, 1 sale, 2 games."""
        top, bottom = self.art.tickers[line]
        start = self.r.random()
        end = start + (u1 - u0) / (z1 - z0) * (bottom - top)
        self.box(METAL, u0, u1, v - 0.03, v, z0, z1, "flrtb", tint=BLACK, light=0.0)
        self.put(SIGN, np.array(((u0, v + 0.004, z0 + 0.01), (u1, v + 0.004, z0 + 0.01), (u1, v + 0.004, z1 - 0.01), (u0, v + 0.004, z1 - 0.01)), "f4"), (0, 1, 0),
                 ((start, bottom), (end, bottom), (end, top), (start, top)), TWO, 4.3, color)

    def hanging_sign(self, u, z, cell, ground, ink, size=(0.5, 0.7), out=0.62, glow=0.16):
        """A small light box at a right angle to the wall, printed on both sides"""
        k = Shop(self.art, self.r, 1, 1)
        w, h = size
        k.box(METAL, -w / 2 - 0.02, w / 2 + 0.02, -0.07, 0.07, 0, h, "lrtb", tint=BLACK)
        k.fixed_name(cell, -w * 0.44, w * 0.44, 0.072, h * 0.1, h * 0.9, ink, ground, 0, glow, box=(-w / 2, w / 2, 0, h))
        both = Kit()
        both.add(k)
        both.add(k, turn=180)
        self.add(both, (u, out - w / 2 - 0.04, z), turn=90)
        self.rings(METAL, [(u, 0, z + h * 0.85), (u, out - w, z + h * 0.85)], [0.015, 0.015], 5, tint=BLACK)

    def standing_board(self, u, v, turn=0.0, cell=None):
        """An A-board on the sidewalk, printed on both sides"""
        k = Kit()
        cell = cell or self.pick("board")
        for side in (1, -1):
            half = Kit()
            half.box(PRINTS, -0.27, 0.27, 0, 0.02, 0.06, 0.96, "flrt", cell=cell, light=0.5)
            half.box(METAL, -0.29, 0.29, -0.01, 0.0, 0, 1.0, "flrtk", tint=(0.06, 0.05, 0.05))
            k.add(half, (0, 0.24 * side, 0), turn=0 if side > 0 else 180, tilt=13)
        z = np.interp(u, (0, self.w), self.ground)
        self.add(k, (u, v, z), turn=turn)

    def ground_at(self, u):
        return float(np.interp(u, (0, self.w), self.ground))

    def flag(self, u, v, cell):
        """An upright flag on a pole, printed on both sides"""
        r, z = self.r, self.ground_at(u)
        self.lathe(METAL, u, v, z, [(0.16, 0), (0.15, 0.06), (0.03, 0.09)], 8, tint=(0.6, 0.6, 0.6), light=0.1)
        self.rings(METAL, [(u, v, z), (u, v, z + 2.2)], [0.013, 0.011], 5, tint=(0.7, 0.7, 0.7), light=0.1)
        self.rings(METAL, [(u, v, z + 2.17), (u + 0.5, v, z + 2.17)], [0.008, 0.008], 4, tint=(0.7, 0.7, 0.7), light=0.1)
        bend = [0.05 * r.uniform(-1, 1) + 0.05 * math.sin(i * 1.3 + r.random() * 0.4) * i / 5 for i in range(6)]
        for i in range(5):
            z0, z1 = z + 2.15 - 0.3 * (i + 1), z + 2.15 - 0.3 * i
            y0, y1 = cell[1] + (cell[3] - cell[1]) * (i + 1) / 5, cell[1] + (cell[3] - cell[1]) * i / 5
            for x0, x1, a, b, back in ((u + 0.02, u + 0.49, cell[0], cell[2], 0), (u + 0.49, u + 0.02, cell[0], cell[2], 1)):
                w0, w1 = (0, 1) if not back else (1, 0)
                self.quad(GOODS, (x0, v + bend[i + 1] * w0, z0), (x1, v + bend[i + 1] * w1, z0), (x1, v + bend[i] * w1, z1), (x0, v + bend[i] * w0, z1), cell=(a, y1, b, y0), light=10.13)

    def umbrellas(self, u, v=0.2):
        """A stand with wet umbrellas. Everybody left one at the door tonight."""
        r, z = self.r, self.ground_at(u)
        for x in (-0.2, 0.2):
            for y in (-0.08, 0.08):
                self.rings(METAL, [(u + x, v + y, z), (u + x, v + y, z + 0.5)], [0.009, 0.009], 4, extra=1.0, light=0.3)
        for h in (0.12, 0.5):
            self.box(METAL, u - 0.21, u + 0.21, v + 0.075, v + 0.09, z + h - 0.02, z + h, "ftb", extra=1.0, light=0.3)
            self.box(METAL, u - 0.21, u + 0.21, v - 0.09, v - 0.075, z + h - 0.02, z + h, "ft", extra=1.0, light=0.3)
        for i in range(r.randint(3, 7)):
            x, y = u - 0.16 + 0.32 * ((i * 0.38) % 1), v + r.uniform(-0.05, 0.05)
            lean, far = r.uniform(-0.09, 0.09), r.uniform(-0.05, 0.05)
            color = r.choice([(0.55, 0.6, 0.62), (0.55, 0.6, 0.62), (0.02, 0.02, 0.025), (0.03, 0.05, 0.15), (0.45, 0.03, 0.04), (0.05, 0.3, 0.3), (0.6, 0.4, 0.05)])
            path = [(x + lean * t, y + far * t, z + h) for t, h in ((0, 0.05), (0.15, 0.14), (0.7, 0.6), (0.75, 0.64), (1, 0.86))]
            self.rings(WALL, path[:4], [0.005, 0.018, 0.036, 0.012], 6, tint=color, extra=1.0, light=0.45)
            self.rings(WALL, [path[3], path[4], (path[4][0] + 0.03, path[4][1], path[4][2] + 0.025), (path[4][0] + 0.055, path[4][1], path[4][2] - 0.02)], [0.007, 0.008, 0.01, 0.01], 5, tint=r.choice([(0.02, 0.02, 0.02), (0.25, 0.13, 0.05), (0.6, 0.6, 0.6)]), extra=1.0, light=0.45)

    # -- finishing --

    def bake(self):
        """Works out the light of the lamps for every corner of the room."""
        lamps = np.array([(*q[:3], q[3], *q[4]) for q in self.lamps], "f4").reshape(-1, 7)
        mean = lamps[:, 4:7].mean(0) if len(lamps) else np.ones(3)
        for material in LIT & set(self.rows):
            row = np.concatenate(self.rows[material])
            glows = row[:, 9] >= 10
            total = np.repeat(mean[None] * self.ambient, len(row), 0)
            for u, v, z, power, *color in lamps:
                to = np.array((u, v, z), "f4") - row[:, 0:3]
                far = (to * to).sum(1)
                facing = np.clip((to * row[:, 3:6]).sum(1) / np.sqrt(far + 1e-6), 0, 1) * 0.8 + 0.2
                total += (power * facing / (0.45 + far * 0.8))[:, None] * np.array(color)
            total *= row[:, 9:10]
            # Nothing outside the shop window gets light from the lamps inside, except what is close to it
            total *= np.clip(1.15 - np.maximum(row[:, 1] - 0.05, 0) * 1.6, 0.0, 1)[:, None]
            brightest = np.clip(total.max(1), 1e-4, None)
            row[:, 10:13] = np.where(glows[:, None], row[:, 10:13], row[:, 10:13] * np.maximum(total / brightest[:, None], 0.02))
            row[:, 9] = np.where(glows, np.clip(row[:, 9] - 10, 0, 1), np.clip(brightest, 0, 1))
            self.rows[material] = [row]


def sign_numbers(ground, mode):
    """Packs the ground color of a sign (5, 6 and 5 bits) and its kind into the free numbers of a corner.
    mode 0: light box, 1: neon letters on a dark board, 2: letters lit from behind, 3: painted board without light,
    4: running LED text, see ticker().
    Returns alpha, seed and what to add to the light (whole part: the mode)."""
    r, g, b = (min(max(c, 0), 1) ** (1 / 2.2) for c in ground)
    bits = (round(r * 31) << 11) | (round(g * 63) << 5) | round(b * 31)
    return (bits >> 8) / 255, (bits & 255) / 255, float(mode)


# ---- The kinds ----

WARM, SOFT, COOL = (1.0, 0.62, 0.3), (1.0, 0.82, 0.6), (0.9, 0.97, 1.0)


def konbini(s):
    r, d = s.r, s.d
    s.shell(floor=(0.62, 0.62, 0.6), back=(0.85, 0.85, 0.85))
    s.panels(0.16, COOL, 0.8, rows=2)
    l, e = s.span(-d)
    s.shelf(l + 0.05, e - 0.05, -d, 0.34, 0.14, 2.15, 5, [["bottle"], ["bottle"], ["bottle", "can"], ["can"], ["bottle"]], lit_edge=WHITE)
    main, accent = rgb(s.brand.main), rgb(s.brand.accent)
    s.box(METAL, l + 0.05, e - 0.05, -d, -d + 0.3, 2.2, 2.62, "b", tint=WHITE)
    s.fixed_name(s.art.names[r.choice(("konbini/0", "konbini/1", "konbini/2"))], l + 0.4, e - 0.4, -d + 0.3, 2.27, 2.52, WHITE if brightness(main) < 0.5 else accent, main, 0, 0.075, box=(l + 0.05, e - 0.05, 2.26, 2.56))
    s.box(LIGHT, l + 0.05, e - 0.05, -d + 0.295, -d + 0.3, 2.2, 2.26, "f", light=0.075, tint=accent)
    s.box(LIGHT, l + 0.05, e - 0.05, -d + 0.295, -d + 0.3, 2.56, 2.62, "f", light=0.075, tint=accent)
    l, e = s.span(-0.75)
    till = r.random() < 0.6 and s.w > 5.2
    side = r.choice((0, 1))
    if till:
        a, b = (e - 1.7, e - 0.1) if side else (l + 0.1, l + 1.7)
        s.box(WALL, a, b, -0.95, -0.55, 0, 0.95, "flrt", tint=(0.8, 0.8, 0.8))
        s.box(PRINTS, a, b, -0.55, -0.545, 0.1, 0.8, "f", cell=s.pick("menu"))
        s.register(a + 0.4, -0.72, 0.95)
        s.box(LIGHT, a + 0.85, b - 0.05, -0.9, -0.62, 1.38, 1.41, "fb", light=0.2, tint=WARM)
        s.box(METAL, a + 0.85, b - 0.05, -0.92, -0.6, 1.41, 1.47, "flrt", extra=1.0)
        s.goods(a + 0.88, b - 0.08, -0.62, 0.97, 0.15, ["bento", "riceball"])
        s.goods(a + 0.88, b - 0.08, -0.66, 1.18, 0.15, ["bento"])
        s.lamp((a + b) / 2 + 0.3, -0.6, 1.4, WARM, 0.12)
        s.add(person(r, staff=True), (a + 0.42, -1.12, 0))
        l, e = (l, a - 0.35) if side else (b + 0.35, e)
    s.shelf(l + 0.05, e - 0.05, -0.92, 0.36, 0.14, 1.38, 4, [["bag"], ["cup", "bag"], ["riceball", "bento"], ["bag", "tallbox"]])
    # magazines along the window
    door = 1.7
    left = r.random() < 0.5 if not till else not side
    u = s.l + 0.15 if left else s.e - 0.15 - door
    a, b = (u + door + 0.12, s.e - 0.12) if left else (s.l + 0.12, u - 0.12)
    if b - a > 0.8:
        for k in range(3):
            s.goods(a, b, -0.16 - 0.07 * k, 0.42 + 0.27 * k, 0.29, ["magazine"], deep=0.02, same=(1, 2), light=0.95)
        s.box(METAL, a, b, -0.42, -0.14, 0.3, 0.42, "flrt", tint=(0.6, 0.6, 0.62))
    if r.random() < 0.7:
        s.add(person(r), (r.uniform(a + 0.3, max(b - 0.3, a + 0.31)), -0.46, 0), turn=r.choice((180, 150, 210, 20)))
    s.doors(u, door, 2.3, color=(0.7, 0.72, 0.74))
    s.windows(a - 0.12 if left else s.l, s.e if left else b + 0.12, color=(0.55, 0.57, 0.6))
    s.windows(s.l, u) if left else s.windows(u + door, s.e)
    s.above(2.44, (0.55, 0.57, 0.6))
    # offers low on the glass
    cards(s, a, b, 0.09, -0.02, 0.46, 0.42)
    s.real_lamp = (COOL, 1.0)


def eatery(s, sushi=False):
    """A counter with stools in front of an open kitchen: ramen, curry, sushi"""
    r, d = s.r, s.d
    light = SOFT if sushi else WARM
    wood = (0.55, 0.36, 0.2) if sushi else r.choice([(0.3, 0.15, 0.07), (0.2, 0.1, 0.05), (0.42, 0.24, 0.12)])
    s.shell(floor=(0.12, 0.11, 0.1), floor_style=0.5, back=(0.6, 0.55, 0.48), back_style="tiles", ceiling=(0.2, 0.15, 0.1))
    l, e = s.span(-d)
    s.ambient = 0.2
    for i in range(max(2, round((e - l) / 1.1))):
        u = l + (e - l) * (i + 0.5) / max(2, round((e - l) / 1.1))
        s.pendant(u, -0.72, 2.15, color=light, power=0.75, shade=r.choice([(0.03, 0.03, 0.03), (0.45, 0.04, 0.03)]))
    # kitchen
    s.shelf(l + 0.05, e - 0.05, -d, 0.3, 1.55, 2.1, 1 if d < 1.4 else 2, ["spirit", "cup", "bottle"], metal=(0.4, 0.4, 0.42), tags=False)
    s.menus(l + 0.1, e - 0.1, 2.18, 0.6, -d + 0.02)
    s.box(METAL, l + 0.05, e - 0.05, -d + 0.02, -d + 0.42, 0, 0.88, "ft", extra=1.0, tint=(0.6, 0.6, 0.62))
    for i in range(3):
        u = l + (e - l) * (0.18 + 0.27 * i + r.uniform(-0.04, 0.04))
        s.lathe(METAL, u, -d + 0.24, 0.88, [(0.15, 0), (0.15, 0.26), (0.157, 0.27), (0.14, 0.27), (0.13, 0.24), (0.001, 0.24)], 10, extra=1.0, tint=(0.6, 0.6, 0.62))
    s.add(person(r, staff=True), (l + (e - l) * r.uniform(0.35, 0.65), -d + 0.52, 0))
    if e - l > 4.5:
        s.add(person(r, staff=True), (l + (e - l) * r.uniform(0.1, 0.25), -d + 0.5, 0), turn=r.uniform(-40, 40))
    # counter and guests
    l, e = s.span(-0.75)
    s.counter(l + 0.05, e - 0.05, -0.98, -0.66, 1.02, tint=wood, top=mix(wood, WHITE, 0.12))
    n = int((e - l - 0.3) / 0.62)
    for i in range(n):
        u = l + 0.15 + (e - l - 0.3) * (i + 0.5) / n
        s.stool(u, -0.42)
        if r.random() < 0.55:
            s.add(person(r, seated=True), (u, -0.42, 0), turn=180 + r.uniform(-14, 14))
            s.lathe(WALL, u, -0.8, 1.02, [(0.05, 0), (0.1, 0.07), (0.09, 0.07), (0.001, 0.055)], 9, tint=r.choice([(0.5, 0.03, 0.02), (0.7, 0.7, 0.68), (0.03, 0.05, 0.2)]))
        elif r.random() < 0.7:
            s.goods(u - 0.1, u + 0.12, -0.76, 1.02, 0.18, ["can", "spirit", "bottle"], same=(1, 1))
    # front: fogged sliding doors with a curtain, windows beside them
    s.fog = (light, 0.0 if sushi else r.uniform(0.35, 0.9))
    door = min(1.8, s.e - s.l - 0.3)
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 0.5, 1.0))
    s.doors(u, door, 2.05, color=wood, wood=True, stickers=False, bare=0.0)
    for a, b in ((s.l, u), (u + door, s.e)):
        s.windows(a, b, low=0.75, base=(WOOD, wood, 0.5), color=mix(wood, BLACK, 0.3), top=2.19)
        if b - a > 0.9:
            s.poster(a + 0.1, 0.95, 0.5, -0.02, r.choice(("poster", "board")), thick=0.004, light=0.5)
    s.above(2.19, mix(wood, BLACK, 0.3))
    if s.brand.kind == "curry":
        s.awning(rgb(s.brand.main), 2.75, 0.6)
    else:
        s.cloth(u + 0.05, u + door - 0.05, 1.62, 2.12, 0.09, s.art.of["noren"][2 if sushi else 0])
    if not sushi:
        s.steam(u + door / 2, 2.0, light)
        for x in (u - 0.25, u + door + 0.25):
            if s.l + 0.2 < x < s.e - 0.2:
                s.lantern(x, 0.27, 2.15, 0.2, word=r.choice(("ramen|0", "ramen|1")) if s.brand.kind == "ramen" else None, color=r.choice(((1, 0.06, 0.025), (1, 0.5, 0.22))))
    s.standing_board(u + door + 0.45 if u + door + 0.8 < s.w else u - 0.45, 0.42, r.uniform(-20, 20), s.art.of["board"][1 if not sushi else 3])
    s.real_lamp = (light, 0.8)


def izakaya(s):
    r, d = s.r, s.d
    wood = r.choice([(0.13, 0.06, 0.03), (0.2, 0.1, 0.045), (0.08, 0.045, 0.025)])
    s.shell(floor=(0.1, 0.08, 0.06), floor_style=0.5, back=(0.4, 0.24, 0.12), ceiling=(0.15, 0.09, 0.05), wood=True)
    s.ambient = 0.22
    l, e = s.span(-d)
    n = max(2, round((e - l) / 1.3))
    for i in range(n):
        s.pendant(l + (e - l) * (i + 0.5) / n, -d * 0.5, 2.2, color=WARM, power=0.8, shade=(0.35, 0.05, 0.03), size=0.13)
    s.shelf(l + 0.05, e - 0.05, -d, 0.25, 1.1, 2.0, 3, ["spirit"], metal=(0.25, 0.13, 0.06), tags=False, wood=True)
    for i in range(int((e - l) / 0.24)):
        s.poster(l + 0.1 + i * 0.24, 2.12, 0.15, -d + 0.015, "strip", h=0.42, cell=turned(s.pick("strip"), r), light=0.9)
    lo, eo = s.span(-0.7)
    s.counter(lo + 0.05, eo - 0.05, -0.95, -0.62, 1.0, tint=wood, top=(0.36, 0.2, 0.09))
    for i in range(int((eo - lo) / 0.7)):
        u = lo + 0.4 + i * 0.7
        s.stool(u, -0.36, color=(0.25, 0.12, 0.05))
        if r.random() < 0.6:
            s.add(person(r, seated=True), (u, -0.36, 0), turn=180 + r.uniform(-18, 18))
        s.goods(u - 0.12, u + 0.12, -0.72, 1.0, 0.22, ["spirit", "can"], same=(1, 1))
    s.add(person(r, staff=True), (lo + (eo - lo) * r.uniform(0.3, 0.7), -d + 0.35, 0))
    # wooden front with lattice windows
    s.fog = (WARM, r.uniform(0.2, 0.7))
    door = min(1.7, s.e - s.l - 0.2)
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 1.0, 0.35))
    s.doors(u, door, 2.05, color=wood, wood=True, stickers=False, bare=0.0)
    for a, b in ((s.l, u), (u + door, s.e)):
        if b - a < 0.2:
            continue
        s.windows(a, b, low=0.85, base=(WOOD, wood, 1.0), color=wood, top=2.19)
        for i in range(int((b - a) / 0.13)):
            x = a + 0.08 + i * 0.13
            s.box(WOOD, x, x + 0.03, -0.02, 0.02, 0.9, 2.15, "flr", tint=wood, light=0.2)
        if b - a > 1.1:
            s.menus(a + 0.12, min(b - 0.1, a + 1.3), 1.15, 0.5, 0.025, light=0.6)
    s.above(2.19, wood)
    s.cloth(u + 0.05, u + door - 0.05, 1.5, 2.1, 0.1, s.art.of["noren"][r.choice((1, 3))])
    # a small roof with a row of lanterns under it
    s.quad(WOOD, (s.l - 0.1, 0.62, 2.5), (s.e + 0.1, 0.62, 2.5), (s.e + 0.1, 0.03, 2.86), (s.l - 0.1, 0.03, 2.86), tint=mix(wood, BLACK, 0.3), extra=1.0)
    s.quad(WOOD, (s.l - 0.1, 0.03, 2.8), (s.e + 0.1, 0.03, 2.8), (s.e + 0.1, 0.62, 2.44), (s.l - 0.1, 0.62, 2.44), tint=wood, light=0.5)
    s.box(WOOD, s.l - 0.1, s.e + 0.1, 0.6, 0.63, 2.42, 2.51, "flrb", tint=wood)
    n = max(2, int((s.e - s.l) / 0.62))
    for i in range(n):
        s.lantern(s.l + (s.e - s.l) * (i + 0.5) / n, 0.42, 2.12, 0.16, word=("izakaya|0", None, "izakaya|1", None)[i % 4])
    x, tint = r.choice((s.l + 0.1, s.e - 0.55)), r.choice([(0.5, 0.25, 0.02), (0.4, 0.03, 0.02), (0.04, 0.12, 0.3)])
    for i in range(r.randint(1, 4)):
        z = s.ground_at(x) + 0.29 * i
        for y0, y1 in ((0.0, 0.05), (0.09, 0.13), (0.24, 0.28)):  # crates are open between their ribs
            s.box(WALL, x, x + 0.44, 0.1, 0.43, z + y0, z + y1, "flrtb", tint=tint, extra=1.0)
        s.box(WALL, x + 0.02, x + 0.42, 0.12, 0.41, z, z + 0.24, "flr", tint=mix(tint, BLACK, 0.8), extra=1.0)
        for k in range(12):
            s.lathe(GOODS, x + 0.07 + 0.1 * (k % 4), 0.17 + 0.095 * (k // 4), z + 0.16, [(0.018, 0), (0.014, 0.11)], 5, cell=(0.001, 0.001, 0.002, 0.002), tint=(0.2, 0.1, 0.02))
    s.real_lamp = ((1, 0.3, 0.12), 0.7)


def turned(cell, r):
    """A narrow upright piece of a price strip"""
    x = r.uniform(cell[0], cell[2] - 0.03)
    return x, cell[1], x + 0.02, cell[3]


def claw_machine(s, u, v, w=0.86):
    """1.95 m high, its front at v"""
    r = s.r
    c = hue(r.choice((0.92, 0.5, 0.13, 0.78, 0.35, 0.0, 0.58)), 0.9)
    x0, x1, back = u - w / 2, u + w / 2, v - 0.8
    s.box(GOODS, x0, x1, back, v, 0.05, 0.62, "flr", cell=s.pick("panel"), light=0.9)
    s.box(METAL, x0, x1, v - 0.12, v + 0.12, 0.62, 0.74, "flrt", tint=mix(c, WHITE, 0.3))
    s.lathe(METAL, u - 0.2, v + 0.02, 0.74, [(0.018, 0), (0.018, 0.08)], 5, tint=BLACK)
    s.ball(WALL, (u - 0.2, v + 0.02, 0.84), 0.032, 6, 3, tint=(0.8, 0.02, 0.02), extra=1.0)
    s.lathe(LIGHT, u + 0.15, v + 0.02, 0.74, [(0.05, 0), (0.045, 0.02), (0.001, 0.025)], 8, light=0.35, tint=(1, 0.5, 0.05))
    s.box(WALL, x0 + 0.03, x1 - 0.03, back + 0.02, v - 0.12, 0.72, 0.74, "t", tint=mix(c, WHITE, 0.6))
    s.quad(WALL, (x0, back + 0.03, 0.74), (x1, back + 0.03, 0.74), (x1, back + 0.03, 1.72), (x0, back + 0.03, 1.72), tint=mix(c, WHITE, 0.35))
    for i in range(15):
        s.add(plush(r), (r.uniform(x0 + 0.12, x1 - 0.12), r.uniform(back + 0.14, v - 0.2), 0.74 + r.choice((0, 0, 0.1))), turn=r.uniform(-50, 50), scale=r.uniform(0.85, 1.15))
    s.rings(METAL, [(u + 0.1, v - 0.45, 1.72), (u + 0.1, v - 0.45, 1.42)], [0.012, 0.012], 5, extra=1.0)
    for a in (0, 2.1, 4.2):
        s.rings(METAL, [(u + 0.1, v - 0.45, 1.42), (u + 0.1 + 0.08 * math.sin(a), v - 0.45 + 0.08 * math.cos(a), 1.35), (u + 0.1 + 0.03 * math.sin(a), v - 0.45 + 0.03 * math.cos(a), 1.26)], [0.012, 0.01, 0.006], 4, extra=1.0)
    for x in (x0 + 0.015, x1 - 0.015):
        s.box(LIGHT, x - 0.018, x + 0.018, v - 0.14, v - 0.1, 0.74, 1.72, "flr", light=0.3, tint=c)
        s.pane_side(x, back, v - 0.12, 0.74, 1.72)
    s.pane(x0 + 0.03, x1 - 0.03, 0.74, 1.72, v - 0.12)
    s.box(LIGHT, x0 + 0.05, x1 - 0.05, v - 0.3, v - 0.2, 1.7, 1.715, "b", light=0.4)
    s.box(GOODS, x0, x1, back, v - 0.04, 1.72, 1.98, "flrt", cell=s.pick("panel"), light=10.55)
    s.lamp(u, v - 0.35, 1.62, mix(c, WHITE, 0.6), 0.35)


def arcade(s):
    r, d = s.r, s.d
    c = hue(r.random())
    s.shell(floor=(0.08, 0.08, 0.12), floor_style=0.25, back=(0.12, 0.05, 0.25), ceiling=(0.08, 0.05, 0.14))
    s.ambient = 0.3
    s.panels(0.16, WHITE, 0.5, step=1.8)
    l, e = s.span(-d)
    for i, z in enumerate((2.2, 2.45, 2.7)):
        s.box(LIGHT, l, e, -d, -d + 0.03, z, z + 0.05, "f", light=0.35, tint=hue(i * 0.22 + r.random() * 0.2))
    n = max(2, int((e - l) / 0.95))
    for i in range(n):
        s.screen(l + (e - l) * (i + 0.5) / n - 0.4, 1.5, 0.8, -d + 0.03, 0.95)
        s.lamp(l + (e - l) * (i + 0.5) / n, -0.9, 2.4, hue(r.random(), 0.8), 0.5)
    l, e = s.span(-0.9)
    door = 1.5
    free = e - l - door
    n = max(1, int(free / 0.95))
    left = r.random() < 0.5
    x = l + door + 0.5 if left else l + 0.5
    for i in range(n):
        claw_machine(s, x + i * (free - 0.05) / n, -0.14 if d > 1 else -0.02)
    a = l + 0.05 if left else e - door
    s.doors(a, door - 0.1, 2.3, color=(0.6, 0.6, 0.62))
    if r.random() < 0.7:
        s.add(person(r), (a + 0.7, -0.75, 0), turn=r.uniform(120, 240))
    s.frame(s.l, s.e, 2.44, s.h, color=hue(0.9, 0.7, 0.5), bar=0.04)
    s.box(LIGHT, s.l, s.e, -0.0, 0.05, s.h - 0.09, s.h - 0.03, "fb", light=0.5, tint=c, seed=RUNNING)
    for x in (s.l, s.e - 0.05):
        s.box(LIGHT, x, x + 0.05, 0.0, 0.05, 0.0, s.h, "flr", light=0.5, tint=c, seed=RUNNING)
    s.real_lamp = (mix(c, WHITE, 0.45), 1.1)


def karaoke(s):
    r, d = s.r, s.d
    a, b = hue(r.random()), hue(r.random())
    s.shell(floor=(0.16, 0.03, 0.06), floor_style=0.75, back=(0.35, 0.08, 0.3), ceiling=(0.06, 0.04, 0.1))
    s.ambient = 0.3
    s.panels(0.2, SOFT, 0.7, step=1.5, size=(0.5, 0.3))
    l, e = s.span(-d)
    for i in range(7):
        t = i / 6
        x = l + (e - l) * (0.5 + 0.48 * (1 - t * 0.55))
        y = l + (e - l) * (0.5 - 0.48 * (1 - t * 0.55))
        z = s.h - 0.25 - t * 0.7
        color = mix(a, b, t)
        v = -d + 0.03 + 0.03 * i
        s.box(LIGHT, x - 0.03, x, v, v + 0.03, 0, z, "flr", light=0.32, tint=color)
        s.box(LIGHT, y, y + 0.03, v, v + 0.03, 0, z, "flr", light=0.32, tint=color)
        s.box(LIGHT, y, x, v, v + 0.03, z - 0.03, z, "fb", light=0.32, tint=color)
    for i in range(3):
        s.lamp(l + (e - l) * (0.2 + 0.3 * i), -d * 0.6, 2.3, mix(a, b, i / 2), 0.7)
    mid = (l + e) / 2
    s.counter(mid - 0.8, mid + 0.8, -d + 0.25, -d + 0.6, 1.05, front=WALL, tint=(0.7, 0.7, 0.72), top=(0.05, 0.05, 0.05))
    s.box(LIGHT, mid - 0.78, mid + 0.78, -d + 0.555, -d + 0.57, 0.1, 0.14, "f", light=0.4, tint=b)
    s.register(mid + 0.3, -d + 0.4, 1.05)
    s.add(person(r, staff=True), (mid - 0.2, -d + 0.2, 0))
    s.screen(mid - 0.62, 1.8, 1.24, -d + 0.26, 1.0)
    door = min(1.9, s.e - s.l - 0.1)
    u = mid - door / 2
    s.doors(u, door, 2.35, color=(0.75, 0.6, 0.3))
    s.box(LIGHT, u - 0.1, u - 0.04, -0.02, 0.05, 0, 2.6, "flr", light=0.45, tint=a, seed=RUNNING)
    s.box(LIGHT, u + door + 0.04, u + door + 0.1, -0.02, 0.05, 0, 2.6, "flr", light=0.45, tint=a, seed=RUNNING)
    s.box(LIGHT, u - 0.1, u + door + 0.1, -0.02, 0.05, 2.55, 2.61, "fbt", light=0.45, tint=a, seed=RUNNING)
    for x0, x1 in ((s.l, u - 0.12), (u + door + 0.12, s.e)):
        if x1 - x0 < 0.35:
            continue
        s.box(WALL, x0, x1, -0.1, -0.02, 0, 2.6, "f", tint=(0.05, 0.03, 0.08), light=0.4)
        n = max(1, round((x1 - x0) / 0.85))
        w = (x1 - x0) / n - 0.1
        for i in range(n):
            x = x0 + 0.05 + i * (x1 - x0) / n
            cell = s.pick("poster") if i % 2 else s.art.of["poster"][8 + 9 * r.randint(0, 1)]
            h = min(w * 1.43, 2.1)
            s.box(METAL, x - 0.03, x + w + 0.03, -0.02, 0.05, 0.5, 0.56 + h, "flrtb", tint=(0.5, 0.5, 0.5), extra=1.0)
            s.fixed(PRINTS, x, x + w, 0.055, 0.53, 0.53 + h, cell, 0.75)
    s.above(2.62)
    s.standing_board(u - 0.5 if u > 1.0 else u + door + 0.4, 0.4, r.uniform(-25, 25), s.art.of["board"][3])
    s.real_lamp = (mix(a, WHITE, 0.35), 1.1)


def garments(s, u0, u1, v, z, long=0.75):
    """Clothes on hangers, seen from the side"""
    r = s.r
    s.rings(METAL, [(u0, v, z + 0.05), (u1, v, z + 0.05)], [0.012, 0.012], 5, extra=1.0)
    u = u0 + 0.05
    color = r.choice([(0.05, 0.05, 0.06), (0.5, 0.48, 0.44), hue(r.random(), 0.6, 0.4)])
    low, high, tints = [], [], []
    while u < u1 - 0.05:
        if r.random() < 0.3:
            color = r.choice([(0.03, 0.03, 0.035), (0.6, 0.58, 0.54), hue(r.random(), r.uniform(0.3, 0.8), r.uniform(0.1, 0.7)), (0.2, 0.14, 0.08)])
        t = r.uniform(0.022, 0.05)
        q = long * r.uniform(0.8, 1.05)
        low.append((u, v - 0.2, z - q)), high.append((u + t, v + 0.2, z)), tints.append(mix(color, WHITE, r.uniform(0, 0.08)))
        u += t + r.uniform(0.006, 0.02)
    s.boxes(WALL, low, high, "flrt", tint=np.array(tints), extra=1.0)


def boutique(s):
    r, d = s.r, s.d
    style = r.random()
    light = SOFT if style < 0.5 else COOL
    back = r.choice([(0.75, 0.73, 0.7), (0.05, 0.05, 0.06), (0.65, 0.35, 0.3), (0.2, 0.3, 0.28), (0.8, 0.8, 0.82)])
    s.shell(floor=r.choice([(0.5, 0.48, 0.45), (0.25, 0.15, 0.09), (0.12, 0.12, 0.13)]), floor_style=0.5, back=back, ceiling=(0.6, 0.6, 0.6))
    s.panels(0.1, light, 0.45, size=(0.6, 0.1))
    s.spots(max(3, round(s.w / 1.1)), light, 0.75)
    l, e = s.span(-d)
    x = l + 0.1
    while x < e - 0.7:
        w = min(r.uniform(1.0, 1.6), e - 0.1 - x)
        kind = r.randrange(4)
        if kind == 0:
            garments(s, x, x + w, -d + 0.26, 1.85, 1.1)
            s.box(WOOD, x, x + w, -d, -d + 0.4, 2.05, 2.08, "ftb", tint=(0.4, 0.3, 0.2))
            for i in range(int(w / 0.34)):
                s.box(WALL, x + i * 0.34, x + i * 0.34 + 0.26, -d + 0.05, -d + 0.35, 2.08, 2.08 + r.uniform(0.1, 0.24), "flrt", tint=hue(r.random(), 0.4, 0.5), extra=1.0)
        elif kind == 1:
            garments(s, x, x + w, -d + 0.26, 2.05, 0.7)
            garments(s, x, x + w, -d + 0.26, 1.1, 0.7)
        elif kind == 2:
            for z in (0.5, 0.9, 1.3, 1.7):
                s.box(WOOD, x, x + w, -d, -d + 0.36, z - 0.025, z, "ftb", tint=(0.45, 0.34, 0.24))
                for i in range(int(w / 0.33)):
                    c = hue(r.random(), r.uniform(0.1, 0.7), r.uniform(0.15, 0.8))
                    for q in range(r.randint(2, 5)):
                        s.box(WALL, x + 0.04 + i * 0.33, x + 0.31 + i * 0.33, -d + 0.05, -d + 0.33, z + q * 0.035, z + q * 0.035 + 0.032, "flrt", tint=mix(c, WHITE, 0.06 * q), extra=1.0)
        else:
            s.poster(x, 0.6, min(w, 1.1), -d + 0.02, cell=s.art.of["poster"][r.choice((3, 12, 1, 10))])
        x += w + 0.12
    door = min(1.6, (s.e - s.l) * 0.4)
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 0.5, 1.0))
    s.doors(u, door, 2.4, color=r.choice([(0.03, 0.03, 0.03), (0.6, 0.45, 0.2), (0.7, 0.7, 0.72)]), stickers=False)
    stand = r.choice([(0.7, 0.68, 0.64), (0.05, 0.05, 0.05), (0.45, 0.3, 0.18)])
    for a, b in ((s.l, u), (u + door, s.e)):
        if b - a < 0.5:
            s.windows(a, b)
            continue
        s.box(WALL, a, b, -0.8, -0.1, 0, 0.18, "ftlr", tint=stand)
        n = max(1, round((b - a) / 0.85))
        for i in range(n):
            x = a + (b - a) * (i + 0.5) / n + r.uniform(-0.08, 0.08)
            if r.random() < 0.8:
                s.add(person(r, dummy=r.choice([(0.7, 0.68, 0.65), (0.03, 0.03, 0.03), (0.5, 0.35, 0.25)])), (x, -0.46 + r.uniform(-0.12, 0.08), 0.18), turn=r.uniform(-35, 35), scale=1.04)
            else:
                z = r.uniform(0.3, 0.6)
                s.box(WALL, x - 0.2, x + 0.2, -0.65, -0.25, 0.18, 0.18 + z, "flrt", tint=stand)
                s.box(WALL, x - 0.13, x + 0.13, -0.52, -0.38, 0.18 + z, 0.18 + z + 0.22, "flrt", tint=hue(r.random(), 0.7, 0.4), extra=1.0)
                s.rings(WALL, [(x - 0.07, -0.45, 0.4 + z), (x, -0.45, 0.54 + z), (x + 0.07, -0.45, 0.4 + z)], [0.01] * 3, 4, tint=BLACK, extra=1.0)
        s.windows(a, b, step=2.4, color=(0.03, 0.03, 0.03))
    s.above(2.54, (0.03, 0.03, 0.03))
    if r.random() < 0.5:
        s.add(person(r), (u + door * 0.5, -1.0 if d > 1.2 else -0.4, 0), turn=r.uniform(0, 360))
    s.real_lamp = (light, 0.9)


def sneakers(s):
    r, d = s.r, s.d
    c = hue(r.choice((0.55, 0.9, 0.33, 0.08, 0.75)))
    s.shell(floor=(0.2, 0.2, 0.21), floor_style=0.25, back=(0.08, 0.08, 0.09), ceiling=(0.1, 0.1, 0.1))
    s.panels(0.16, WHITE, 0.7, size=(1.3, 0.08), rows=2)
    l, e = s.span(-d)
    rows = 6
    for i in range(rows):
        z = 0.35 + i * 0.36
        s.box(METAL, l + 0.05, e - 0.05, -d, -d + 0.24, z - 0.03, z, "ftb", tint=(0.6, 0.6, 0.6))
        s.box(LIGHT, l + 0.05, e - 0.05, -d + 0.2, -d + 0.23, z + 0.31, z + 0.325, "fb", light=0.35, tint=mix(c, WHITE, 0.5))
        for k in range(int((e - l - 0.2) / 0.36)):
            if r.random() < 0.93:
                s.add(sneaker(r), (l + 0.27 + k * 0.36, -d + 0.13, z), turn=r.choice((0, 0, 0, 180)) + r.uniform(-12, 12))
        s.lamp(l + (e - l) * (0.25 + 0.5 * (i % 2)), -d + 0.6, z + 0.3, mix(c, WHITE, 0.7), 0.3)
    s.box(WALL, l + 0.8, e - 0.8, -0.95, -0.6, 0.0, 0.42, "flrt", tint=(0.6, 0.35, 0.1), extra=1.0)
    door = min(1.6, (s.e - s.l) * 0.4)
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 1.0))
    s.doors(u, door, 2.4, color=(0.03, 0.03, 0.03))
    for a, b in ((s.l, u), (u + door, s.e)):
        if b - a > 0.6:
            for i in range(int((b - a) / 0.55)):
                x, z = a + 0.3 + i * 0.55, r.choice((0.35, 0.6, 0.85))
                s.box(WALL, x - 0.18, x + 0.18, -0.55, -0.2, 0, z, "flrt", tint=r.choice([(0.7, 0.7, 0.7), c, (0.03, 0.03, 0.03)]))
                s.add(sneaker(r), (x, -0.36, z), turn=r.uniform(-30, 30), scale=1.05)
        s.windows(a, b, step=2.6, color=(0.03, 0.03, 0.03))
    s.above(2.54, (0.03, 0.03, 0.03))
    s.box(LIGHT, s.l, s.e, -0.0, 0.04, 2.47, 2.52, "fb", light=0.45, tint=c)
    if r.random() < 0.7:
        s.add(person(r), (s.l + (s.e - s.l) * r.uniform(0.3, 0.7), -0.75, 0), turn=180 + r.uniform(-40, 40))
    s.real_lamp = (WHITE, 1.0)


def cards(s, u0, u1, z, v, step=0.5, size=0.34):
    """Price cards that hang in a row"""
    u = u0 + s.r.uniform(0, 0.1)
    while u + size < u1:
        s.poster(u, z + s.r.uniform(-0.03, 0.03), size, v + s.r.uniform(-0.02, 0.02), "card", thick=0.004)
        u += step


def drugstore(s, fine=False):
    """fine: cosmetics instead of cheap goods"""
    r, d = s.r, s.d
    main = rgb(s.brand.main) if s.brand else (0.8, 0.6, 0.02)
    s.shell(floor=(0.6, 0.6, 0.58), back=(0.85, 0.85, 0.83))
    s.panels(0.17, COOL if not fine else (1, 0.88, 0.86), 0.85, rows=2)
    l, e = s.span(-d)
    kinds = [["tallbox"], ["flatbox", "tallbox"], ["bottle", "tallbox"], ["flatbox"], ["bag", "flatbox"], ["tallbox", "cup"]]
    s.shelf(l + 0.03, e - 0.03, -d, 0.32, 0.12, 2.3, 6 if not fine else 5, kinds, lit_edge=WHITE if fine else None)
    cards(s, l, e, 2.36, -d + 0.3, 0.42, 0.36)
    l, e = s.span(-0.7)
    gap = 0.75
    a, b = l + 0.08, e - 0.08
    if e - l > 3.4:
        m = l + (e - l) * r.uniform(0.35, 0.65)
        parts = ((a, m - gap / 2), (m + gap / 2, b))
    else:
        parts = ((a, b),)
    for a, b in parts:
        s.shelf(a, b, -0.98, 0.34, 0.1, 1.5, 4, kinds, metal=(0.75, 0.75, 0.75))
        cards(s, a, b, 1.54, -0.8, 0.5, 0.3)
    if r.random() < 0.8:
        s.add(person(r), (l + (e - l) * r.uniform(0.2, 0.8), -0.42, 0), turn=r.uniform(130, 230))
    door = min(1.7, (s.e - s.l) * 0.42)
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 0.5, 1.0))
    s.doors(u, door, 2.3, color=(0.7, 0.72, 0.74))
    for a, b in ((s.l, u), (u + door, s.e)):
        if b - a < 0.4:
            s.windows(a, b)
            continue
        # tables full of offers in front of the glass
        s.windows(a, b, color=(0.7, 0.7, 0.72))
        g = float(np.interp((a + b) / 2, (0, s.w), s.ground))
        for i, (v, z) in enumerate(((0.52, 0.42), (0.36, 0.68), (0.2, 0.94))):
            s.box(WALL, a + 0.05, b - 0.05, v - 0.18, v, g - 0.05, z - 0.02, "flrt", tint=main)
            s.goods(a + 0.07, b - 0.07, v - 0.015, z - 0.02, 0.2, kinds[(i * 2 + r.randint(0, 1)) % 6], deep=0.12, light=1.0)
            strip = s.pick("strip")
            s.quad(GOODS, (a + 0.05, v + 0.003, z - 0.07), (b - 0.05, v + 0.003, z - 0.07), (b - 0.05, v + 0.003, z - 0.022), (a + 0.05, v + 0.003, z - 0.022), cell=(strip[0], strip[1], strip[0] + min(1, (b - a) / 4) * (strip[2] - strip[0]), strip[3]))
        cards(s, a + 0.05, b - 0.05, 1.18, 0.12, 0.42, 0.28)
        s.lamp((a + b) / 2, 0.5, 2.7, COOL, 0.9)
    s.above(2.44, (0.7, 0.7, 0.72))
    cards(s, s.l + 0.05, s.e - 0.05, 2.5, 0.06, 0.46, 0.42)
    s.real_lamp = (COOL, 1.15)


def electronics(s, phones=False):
    r, d = s.r, s.d
    c = rgb(s.brand.main) if s.brand else (0, 0.2, 0.8)
    s.shell(floor=(0.5, 0.5, 0.52), back=(0.2, 0.21, 0.24), side=(0.7, 0.7, 0.72))
    s.panels(0.16, COOL, 0.8, rows=2)
    l, e = s.span(-d)
    if phones:
        s.box(LIGHT, l + 0.1, e - 0.1, -d + 0.01, -d + 0.03, 1.2, 2.2, "f", light=0.05, tint=mix(c, WHITE, 0.4))
        for i in range(int((e - l) / 1.1)):
            s.poster(l + 0.2 + i * 1.1, 1.25, 0.62, -d + 0.04, light=1.0)
    else:
        z = 0.95
        while z < 2.4:
            w = r.choice((0.75, 0.95, 1.2))
            n = int((e - l) / (w + 0.05))
            for i in range(n):
                s.screen(l + (e - l) * (i + 0.5) / n - w / 2, z, w, -d + 0.05, 0.9, cell=s.art.of["screen"][r.randrange(16)])
            z += w * 9 / 16 + 0.08
        s.shelf(l + 0.05, e - 0.05, -d, 0.4, 0.12, 0.85, 2, ["flatbox", "tallbox"], metal=(0.2, 0.2, 0.22))
    l, e = s.span(-0.75)
    s.box(WALL, l + 0.25, e - 0.25, -0.95, -0.5, 0.0, 0.82, "flrt", tint=(0.75, 0.75, 0.76))
    s.box(LIGHT, l + 0.26, e - 0.26, -0.5, -0.49, 0.74, 0.77, "f", light=0.3, tint=mix(c, WHITE, 0.2))
    for i in range(int((e - l - 0.6) / 0.28)):
        k = Kit()
        k.box(METAL, -0.04, 0.04, 0, 0.012, 0, 0.16, "flrtb", tint=BLACK)
        k.quad(GOODS, (-0.037, 0.0125, 0.004), (0.037, 0.0125, 0.004), (0.037, 0.0125, 0.156), (-0.037, 0.0125, 0.156), cell=s.pick("phone"), light=10.7)
        s.add(k, (l + 0.42 + i * 0.28, -0.66, 0.83), tilt=25)
        if i % 3 == 1:
            s.poster(l + 0.5 + i * 0.28, 0.83, 0.13, -0.8, "card", thick=0.004)
    if r.random() < 0.8:
        s.add(person(r), (l + (e - l) * r.uniform(0.25, 0.75), -0.3, 0), turn=180 + r.uniform(-25, 25))
    door = min(1.7, (s.e - s.l) * 0.42)
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 0.5, 1.0))
    s.doors(u, door, 2.3, color=(0.7, 0.72, 0.74))
    for a, b in ((s.l, u), (u + door, s.e)):
        s.windows(a, b, color=(0.6, 0.6, 0.62))
        if b - a > 0.8:
            for i in range(int((b - a) / 0.62)):
                s.poster(a + 0.1 + i * 0.62, 0.12, 0.5, -0.02, r.choice(("card", "poster")), h=0.5, thick=0.004)
    s.above(2.44, (0.6, 0.6, 0.62))
    cards(s, s.l + 0.05, s.e - 0.05, 2.5, 0.06, 0.5, 0.42)
    s.real_lamp = (COOL, 1.1)


def records(s):
    r, d = s.r, s.d
    music = r.random() < 0.55
    s.shell(floor=(0.16, 0.1, 0.06), floor_style=0.5, back=r.choice([(0.05, 0.09, 0.1), (0.12, 0.03, 0.03), (0.06, 0.06, 0.07)]) if music else (0.3, 0.17, 0.09), ceiling=(0.08, 0.07, 0.07), wood=not music)
    s.ambient = 0.2
    s.spots(max(3, round(s.w / 1.0)), SOFT, 0.95)
    l, e = s.span(-d)
    if music:
        for i in range(int((e - l - 0.2) / 0.42)):
            s.add(guitar(r), (l + 0.3 + i * 0.42, -d + 0.05, 1.32 + 0.06 * (i % 2)), scale=1.0)
        for i in range(int((e - l) / 0.8)):
            x = l + 0.45 + i * 0.8
            z = r.uniform(0.45, 0.75)
            s.box(WALL, x - 0.3, x + 0.3, -d, -d + 0.35, 0, z, "flrt", tint=(0.025, 0.025, 0.025), extra=1.0)
            s.box(WALL, x - 0.26, x + 0.26, -d + 0.35, -d + 0.355, 0.05, z - 0.14, "f", tint=(0.12, 0.1, 0.08), extra=1.0)
            s.box(METAL, x - 0.26, x + 0.26, -d + 0.35, -d + 0.357, z - 0.11, z - 0.03, "f", tint=(0.6, 0.5, 0.25), extra=1.0)
    else:
        s.shelf(l + 0.05, e - 0.05, -d, 0.2, 0.9, 2.55, 5, ["record"], metal=(0.12, 0.07, 0.04), tags=False, wood=True)
    l, e = s.span(-0.6)
    s.box(WOOD, l + 0.1, e - 0.1, -0.85, -0.3, 0, 0.72, "flr", tint=(0.35, 0.2, 0.1))
    n = int((e - l - 0.3) / 0.34)
    for i in range(n):
        x = l + 0.17 + i * (e - l - 0.3) / n
        for j in range(6):
            v, tip = -0.8 + j * 0.085, 0.08
            cell = s.pick("record")
            s.quad(GOODS, (x, v, 0.66), (x + 0.3, v, 0.66), (x + 0.3, v - tip, 0.95), (x, v - tip, 0.95), cell=cell)
        s.poster(x + 0.05, 0.97, 0.16, -0.9, "card", thick=0.004)
    if r.random() < 0.8:
        s.add(person(r), (l + (e - l) * r.uniform(0.3, 0.7), -0.98 if not music else -0.95, 0), turn=r.uniform(-30, 30))
    door = 0.95
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 1.0))
    s.doors(u, door, 2.2, leaves=1, color=(0.25, 0.04, 0.03), wood=True, bare=0.0)
    for a, b in ((s.l, u), (u + door, s.e)):
        s.windows(a, b, low=0.45, base=(WOOD, (0.2, 0.04, 0.03), 1.0), color=(0.2, 0.04, 0.03), step=2.0)
        if b - a > 1.2:
            for i in range(r.randint(1, 3)):
                s.poster(a + 0.12 + i * 0.5, 0.55 + r.uniform(0, 0.15), 0.42, -0.02, thick=0.003, light=0.6)
    s.above(2.34, (0.2, 0.04, 0.03))
    s.real_lamp = (SOFT, 0.7)


def books(s):
    r, d = s.r, s.d
    s.shell(floor=(0.3, 0.2, 0.12), floor_style=0.5, back=(0.4, 0.26, 0.15), ceiling=(0.6, 0.58, 0.54), wood=True)
    s.panels(0.14, SOFT, 0.95, rows=2)

    def rows(u0, u1, back, z0, z1, n):
        step = (z1 - z0) / n
        for i in range(n):
            z = z0 + i * step
            s.box(WOOD, u0, u1, back, back + 0.24, z - 0.025, z, "ftb", tint=(0.4, 0.26, 0.15))
            x = u0
            while x < u1 - 0.05:
                w = min(1.25, u1 - x)
                c = s.pick("spines")
                s.box(GOODS, x, x + w, back + 0.02, back + 0.2 + r.uniform(0, 0.02), z, z + step * 0.8, "ft", cell=(c[0], c[1], c[0] + (c[2] - c[0]) * w / 1.25, c[3]), light=0.95)
                x += w

    l, e = s.span(-d)
    rows(l + 0.04, e - 0.04, -d, 0.15, 2.45, 8)
    l, e = s.span(-0.7)
    rows(l + 0.4, e - 0.4, -0.95, 0.15, 1.2, 4)
    s.goods(l + 0.4, e - 0.4, -0.72, 1.2, 0.29, ["magazine"], deep=0.03, same=(1, 2))
    s.box(WOOD, l + 0.2, e - 0.2, -0.5, -0.14, 0, 0.55, "flrt", tint=(0.4, 0.26, 0.15))
    for i in range(int((e - l - 0.5) / 0.25)):
        for j in range(2):
            c, tall = s.pick("magazine"), r.uniform(0.03, 0.1)
            x = l + 0.25 + i * 0.25
            s.box(GOODS, x, x + 0.2, -0.32 + j * 0.17 - 0.15, -0.32 + j * 0.17, 0.55, 0.55 + tall, "flr", cell=(c[0], c[3] - 0.002, c[2], c[3]))
            s.quad(GOODS, (x, -0.32 + j * 0.17, 0.55 + tall), (x + 0.2, -0.32 + j * 0.17, 0.55 + tall), (x + 0.2, -0.47 + j * 0.17, 0.551 + tall), (x, -0.47 + j * 0.17, 0.551 + tall), cell=c)
    for i in range(r.randint(1, 2)):
        s.add(person(r), (l + (e - l) * r.uniform(0.15, 0.85), -0.62, 0), turn=r.uniform(130, 230))
    door = 1.5
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 0.5, 1.0))
    s.doors(u, door, 2.3, color=(0.3, 0.2, 0.12), wood=True, bare=0.0)
    for a, b in ((s.l, u), (u + door, s.e)):
        s.windows(a, b, color=(0.12, 0.1, 0.09))
        if b - a > 0.9:
            s.poster(a + 0.12, 0.4, 0.5, -0.02, thick=0.003, light=0.6)
    s.above(2.44, (0.12, 0.1, 0.09))
    s.real_lamp = (SOFT, 0.8)


def cafe(s):
    r, d = s.r, s.d
    c = r.choice([(0.05, 0.14, 0.1), (0.3, 0.17, 0.09), (0.5, 0.46, 0.4), (0.06, 0.08, 0.14)])
    s.shell(floor=(0.28, 0.17, 0.09), floor_style=0.5, back=c, ceiling=(0.3, 0.27, 0.24), back_style=r.choice(("paint", "brick", "tiles")))
    s.ambient = 0.24
    l, e = s.span(-0.8)
    n = max(3, round((e - l) / 0.95))
    for i in range(n):
        s.pendant(l + (e - l) * (i + 0.5) / n, -0.55 - 0.35 * (i % 2), 2.25 + 0.12 * (i % 3), color=(1, 0.72, 0.42), power=0.62, size=0.13, shade=r.choice([(0.4, 0.22, 0.05), (0.03, 0.03, 0.03)]))
    l, e = s.span(-d)
    m = l + (e - l) * 0.5
    w = min(m - l - 0.1, 1.8)
    s.poster(l + 0.15, 1.72, w, -d + 0.02, "menu", s.art.of["menu"][3], w / 2, thick=0.03)
    s.shelf(m + 0.1, e - 0.1, -d, 0.26, 1.35, 2.35, 3, ["cup", "spirit", "tallbox"], metal=(0.35, 0.2, 0.1), tags=False, wood=True)
    # counter with a cake display
    s.counter(l + 0.1, e - 0.1, -d + 0.55, -d + 0.95, 1.0, front=WALL, tint=mix(c, WHITE, 0.3), top=(0.4, 0.25, 0.13), extra=STYLE["tiles"])
    q = l + 0.3
    s.box(METAL, q, q + 1.1, -d + 0.58, -d + 0.93, 1.42, 1.46, "flrt", extra=1.0)
    s.box(LIGHT, q + 0.04, q + 1.06, -d + 0.86, -d + 0.9, 1.405, 1.42, "b", light=0.3, tint=SOFT)
    s.goods(q + 0.04, q + 1.06, -d + 0.88, 1.0, 0.13, ["bento"], same=(1, 2))
    s.goods(q + 0.04, q + 1.06, -d + 0.8, 1.2, 0.13, ["riceball", "bento"], same=(1, 2))
    s.box(METAL, q, q + 1.1, -d + 0.6, -d + 0.86, 1.18, 1.2, "ft", extra=1.0)
    s.register(q + 1.45, -d + 0.72, 1.0)
    s.box(METAL, e - 1.0, e - 0.4, -d + 0.58, -d + 0.86, 1.0, 1.42, "flrt", extra=1.0, tint=(0.6, 0.6, 0.62))
    s.add(person(r, staff=True), (q + 1.5, -d + 0.3, 0), turn=r.uniform(-20, 20))
    # seats at the window
    door = 1.0
    left = r.random() < 0.5
    u = s.l + 0.05 if left else s.e - 0.05 - door
    wood = r.choice([(0.04, 0.1, 0.07), (0.05, 0.05, 0.05), (0.35, 0.2, 0.1)])
    s.doors(u, door, 2.2, leaves=1, color=wood, wood=True, bare=0.0)
    a, b = (u + door, s.e) if left else (s.l, u)
    s.windows(a, b, low=0.4, base=(WOOD, wood, 1.0), color=wood)
    s.box(WOOD, a + 0.1, b - 0.1, -0.42, -0.1, 0.98, 1.02, "flrtb", tint=(0.4, 0.25, 0.13))
    for i in range(int((b - a - 0.3) / 0.7)):
        x = a + 0.45 + i * 0.7
        s.stool(x, -0.62, color=(0.3, 0.17, 0.08))
        if r.random() < 0.6:
            s.add(person(r, seated=True), (x, -0.62, 0), turn=r.uniform(-20, 20))
            s.lathe(WALL, x + 0.1, -0.25, 1.02, [(0.03, 0), (0.042, 0.08), (0.036, 0.08), (0.001, 0.07)], 8, tint=(0.75, 0.74, 0.72))
    s.above(2.34, wood)
    s.add(plant(r, 1.0), (a - 0.05 if left else b + 0.05, 0.3, float(np.interp(a if left else b, (0, s.w), s.ground))), scale=0.85)
    s.standing_board(u + door / 2 + (0.9 if left else -0.9), 0.45, r.uniform(-25, 25), s.art.of["board"][r.choice((4, 0, 5))])
    s.awning(rgb(s.brand.main) if s.brand else wood)
    s.real_lamp = (SOFT, 0.75)


def flowers(s):
    r, d = s.r, s.d
    s.shell(floor=(0.25, 0.25, 0.24), floor_style=0.25, back=(0.5, 0.36, 0.22), ceiling=(0.5, 0.5, 0.48), wood=True)
    s.panels(0.15, (1, 0.93, 0.84), 1.0, rows=2)
    l, e = s.span(-d)
    for i, (v, z) in enumerate(((-d + 0.2, 1.5), (-d + 0.45, 1.0), (-d + 0.75, 0.5))):
        a, b = s.span(v)
        s.box(WOOD, a + 0.05, b - 0.05, v - 0.2, v + 0.17, 0, z, "flrt", tint=(0.45, 0.3, 0.17))
        for k in range(int((b - a) / 0.36)):
            s.add(bouquet(r), (a + 0.24 + k * 0.36, v, z), scale=r.uniform(0.9, 1.1))
    for i in range(int((e - l) / 0.7)):
        x = l + 0.4 + i * 0.7
        s.add(plant(r, 0.7), (x, -d * 0.4, 2.35), scale=0.6)
    s.add(person(r, staff=True), (l + (e - l) * r.uniform(0.3, 0.7), -0.35, 0), turn=r.uniform(-60, 60))
    door = 1.4
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 0.5, 1.0))
    s.doors(u, door, 2.3, color=(0.75, 0.75, 0.73), wood=True, bare=0.0, stickers=False)
    for a, b in ((s.l, u), (u + door, s.e)):
        s.windows(a, b, color=(0.7, 0.7, 0.68), low=0.0)
        for v, z in ((0.18, 0.42), (0.46, 0.12)):
            for k in range(int((b - a) / 0.34)):
                x = a + 0.2 + k * 0.34
                g = float(np.interp(x, (0, s.w), s.ground))
                s.box(WOOD, x - 0.17, x + 0.17, v - 0.14, v + 0.14, g - 0.1, g + z, "flrt", tint=(0.35, 0.22, 0.12), light=0.7)
                s.add(bouquet(r), (x, v, g + z), scale=r.uniform(0.9, 1.05))
        s.lamp((a + b) / 2, 0.6, 2.5, SOFT, 0.9)
    s.above(2.44, (0.7, 0.7, 0.68))
    s.awning(rgb(s.brand.main) if s.brand else (0.1, 0.4, 0.2))
    s.real_lamp = ((1, 0.9, 0.8), 0.9)


def lobby(s):
    """Hotel, office, bank"""
    r, d = s.r, s.d
    stone = r.choice([(0.35, 0.32, 0.28), (0.07, 0.07, 0.08), (0.5, 0.48, 0.45), (0.12, 0.14, 0.13)])
    light = r.choice((SOFT, SOFT, COOL))
    s.shell(floor=mix(stone, WHITE, 0.15), floor_style=0.75, back=stone, back_style="stone", ceiling=(0.6, 0.58, 0.55))
    l, e = s.span(-d)
    for v in (-0.3, -d + 0.15):
        s.box(LIGHT, l + 0.1, e - 0.1, v - 0.06, v + 0.06, s.h - 0.03, s.h - 0.01, "fb", light=0.22, tint=light)
    for i in range(max(2, round((e - l) / 1.5))):
        s.lamp(l + (e - l) * (i + 0.5) / max(2, round((e - l) / 1.5)), -0.6, s.h - 0.15, light, 0.85)
    x = l + 0.35
    if e - l > 3.4:
        for i in range(2):
            s.box(METAL, x, x + 0.95, -d, -d + 0.05, 0, 2.2, "flrt", extra=1.0, tint=(0.5, 0.42, 0.28))
            s.box(METAL, x + 0.05, x + 0.47, -d + 0.05, -d + 0.06, 0, 2.12, "fr", extra=1.0, tint=(0.62, 0.62, 0.64))
            s.box(METAL, x + 0.48, x + 0.9, -d + 0.05, -d + 0.06, 0, 2.12, "fl", extra=1.0, tint=(0.62, 0.62, 0.64))
            s.box(LIGHT, x + 0.4, x + 0.55, -d + 0.05, -d + 0.07, 2.3, 2.36, "f", light=0.25, tint=(1, 0.35, 0.05))
            x += 1.1
        x += 0.2
    w = min(e - x - 0.3, 2.2)
    if w > 0.8:
        s.box(WALL, x, x + w, -d + 0.4, -d + 0.85, 0, 1.05, "flrt", tint=mix(stone, WHITE, 0.4), extra=STYLE["stone"])
        s.box(LIGHT, x + 0.03, x + w - 0.03, -d + 0.85, -d + 0.86, 0.06, 0.1, "f", light=0.3, tint=light)
        s.box(LIGHT, x, x + w, -d + 0.02, -d + 0.05, 1.9, 1.93, "ftb", light=0.3, tint=light)
        s.poster(x + w * 0.2, 1.3, w * 0.6, -d + 0.03, "record", h=0.5)
        s.add(person(r, staff=True), (x + w / 2, -d + 0.22, 0))
        s.lamp(x + w / 2, -d + 0.7, 2.0, light, 0.5)
    for u in (s.l + 0.45, s.e - 0.45):
        s.add(plant(r, 1.5), (u, -0.4, 0))
    door = min(2.0, s.e - s.l - 0.2)
    u = (s.l + s.e) / 2 - door / 2
    s.doors(u, door, 2.45, color=r.choice([(0.5, 0.4, 0.22), (0.04, 0.04, 0.045), (0.6, 0.6, 0.62)]), stickers=False)
    for a, b in ((s.l, u), (u + door, s.e)):
        s.windows(a, b, step=2.5)
    s.above(2.59)
    s.real_lamp = (light, 0.8)


def stairs(s, club=False):
    """A door to a bar in the basement: steps that go down, a neon arrow, posters"""
    r, d = s.r, s.d
    c = r.choice([hue(0.92), hue(0.92), hue(0.52), hue(0.0), hue(0.78), hue(0.6), hue(0.09)])
    wide = min(1.7 if club else 1.3, s.e - s.l - 0.2)
    left = r.random() < 0.5
    u0 = s.l + 0.12 if left else s.e - 0.12 - wide
    u1 = u0 + wide
    lo, eo = s.span(-d)
    a, b = max(u0, lo), min(u1, eo)
    top = 2.45
    dark = (0.06, 0.05, 0.06)
    wall = {"tint": r.choice([(0.16, 0.07, 0.05), (0.16, 0.07, 0.05), dark, (0.05, 0.08, 0.09)]), "extra": STYLE[r.choice(("brick", "brick", "tiles"))]}
    n = max(3, int(d / 0.27))
    for i in range(n):
        s.box(WALL, u0, u1, -(i + 1) * d / n, -i * d / n, -1.6, -i * 0.19, "ft", tint=(0.16, 0.15, 0.15), extra=STYLE["concrete"])
        s.box(LIGHT, u0 + 0.02, u1 - 0.02, -i * d / n - 0.004, -i * d / n + 0.004, -i * 0.19 - 0.035, -i * 0.19 - 0.015, "f", light=0.25, tint=c)
    s.quad(WALL, (a, -d, -1.6), (b, -d, -1.6), (b, -d, top), (a, -d, top), tint=(0.25, 0.05, 0.08), extra=STYLE["brick"])
    s.quad(WALL, (u0, 0, -1.6), (a, -d, -1.6), (a, -d, top), (u0, 0, top), tint=dark, extra=STYLE["brick"])
    s.quad(WALL, (b, -d, -1.6), (u1, 0, -1.6), (u1, 0, top), (b, -d, top), tint=dark, extra=STYLE["brick"])
    s.quad(WALL, (a, -d, top - 0.4), (b, -d, top - 0.4), (u1, 0, top), (u0, 0, top), tint=dark)
    s.lamp((a + b) / 2, -d * 0.7, 1.5, c, 1.0)
    s.lamp((a + b) / 2, -d * 0.4, 0.4, mix(c, WHITE, 0.3), 0.4)
    s.poster(a + 0.1, 0.35, min(b - a - 0.2, 0.75), -d + 0.02, light=1.0)
    s.rings(METAL, [(u1 - 0.06, -0.12, 0.82), (u1 - 0.06 - (u1 - b), -d, 0.82 - n * 0.17)], [0.018, 0.018], 6, extra=1.0, tint=(0.6, 0.45, 0.2))
    # posters on the side walls
    s.quad(PRINTS, (u0 + 0.01, -0.25, 0.55), (u0 + 0.01, -0.25 - 0.5, 0.45), (u0 + 0.01, -0.75, 1.2), (u0 + 0.01, -0.25, 1.3), cell=s.pick("poster"), light=0.9)
    # a rope between two posts: full for now
    for x in (u0 + 0.12, u1 - 0.12):
        s.lathe(METAL, x, 0.0, 0, [(0.14, 0), (0.13, 0.02), (0.022, 0.035), (0.022, 0.9), (0.04, 0.92), (0.035, 0.96), (0.001, 0.98)], 9, extra=1.0, tint=(0.75, 0.55, 0.22))
    s.rings(WALL, [(u0 + 0.12 + (wide - 0.24) * t, 0.0, 0.86 - 0.2 * (1 - (2 * t - 1) ** 2)) for t in np.linspace(0, 1, 9)], [0.017] * 9, 6, tint=(0.4, 0.01, 0.03), extra=1.0, light=2.0)
    s.glass_block(u0, u1, 0.0, 1.9, -0.02)
    # neon around the opening
    for x in (u0 - 0.05, u1 + 0.05):
        s.rings(LIGHT, [(x, 0.07, 0.1), (x, 0.07, top + 0.06)], [0.018, 0.018], 6, light=0.75, tint=c)
    s.rings(LIGHT, [(u0 - 0.05, 0.07, top + 0.06), (u1 + 0.05, 0.07, top + 0.06)], [0.018, 0.018], 6, light=0.75, tint=c)
    s.box(WALL, u0, u1, -0.1, 0.03, top, s.h, "fb", light=0.35, **wall)
    # the other part of the wall: bricks with a menu box and an arrow of neon
    for x0, x1 in ((s.l, u0), (u1, s.e)):
        if x1 - x0 < 0.02:
            continue
        s.box(WALL, x0, x1, -0.3, 0.03, 0, s.h, "flr", light=0.35, **wall)
        if x1 - x0 > 1.4:
            side = -1 if x0 >= u1 - 0.01 else 1
            m, z = (x0 + x1) / 2, 2.35
            arrow = [(-0.55, 0.12), (0.1, 0.12), (0.1, 0.3), (0.55, 0.0), (0.1, -0.3), (0.1, -0.12), (-0.55, -0.12), (-0.55, 0.12)]
            points = [(m + side * x, 0.09, z + y) for x, y in arrow]
            for p, q in zip(points, points[1:]):
                s.rings(LIGHT, [p, q], [0.017, 0.017], 6, light=0.85, tint=hue(0.09) if c != hue(0.09) else hue(0.92))
            s.lamp(m, 0.35, z, hue(0.09), 0.35)
            for i in range(int((x1 - x0 - 0.3) / 0.72)):
                x = x0 + 0.2 + i * 0.72
                if i % 2 == 0:
                    s.box(METAL, x, x + 0.56, 0.03, 0.1, 0.8, 1.66, "flrtb", tint=BLACK)
                    s.fixed(PRINTS, x + 0.03, x + 0.53, 0.103, 0.84, 1.62, s.art.of["board"][r.choice((0, 3))], 0.55)
                else:
                    s.poster(x, 0.75, 0.6, 0.031, thick=0.004, light=0.6)
            if s.brand:
                ink, ground = readable(s.brand)
                s.hanging_sign(x1 - 0.12 if left else x0 + 0.12, 2.0, s.art.names[s.brand.id], ground, ink, size=(0.62, 0.4))
    s.real_lamp = (c, 0.8)


def laundry(s):
    r, d = s.r, s.d
    c = r.choice([(0.55, 0.8, 0.85), (0.85, 0.75, 0.35), (0.75, 0.78, 0.8)])
    s.shell(floor=(0.5, 0.55, 0.58), floor_style=0.25, back=c, back_style="tiles")
    s.panels(0.16, COOL, 1.0, rows=2)
    l, e = s.span(-d)
    n = int((e - l - 0.2) / 0.72)
    for i in range(n):
        x = l + 0.1 + (e - l - 0.2) * i / n
        w = (e - l - 0.2) / n - 0.02
        for z in (0.06, 1.06):
            s.box(GOODS, x, x + w, -d, -d + 0.6, z, z + 0.98, "flrt", cell=s.pick("washer"))
    s.box(LIGHT, l + 0.1, e - 0.1, -d + 0.3, -d + 0.58, 2.1, 2.14, "fb", light=0.12)
    cards(s, l + 0.2, e - 0.2, 2.24, -d + 0.05, 0.5, 0.44)
    l, e = s.span(-0.5)
    s.box(WOOD, l + 0.6, e - 1.2, -0.72, -0.36, 0.38, 0.44, "flrtb", tint=(0.5, 0.35, 0.2))
    for x in (l + 0.7, e - 1.35):
        s.box(METAL, x, x + 0.05, -0.7, -0.38, 0, 0.38, "flr", extra=1.0)
    if r.random() < 0.75:
        s.add(person(r, seated=True), (l + r.uniform(0.9, max(1.0, e - l - 1.6)), -0.52, -0.3), turn=r.uniform(-30, 30))
    s.box(WALL, l + 0.8, l + 1.2, -0.68, -0.42, 0.44, 0.66, "flrt", tint=(0.1, 0.3, 0.6), extra=1.0)
    s.add(plant(r, 0.9), (e - 0.4, -0.35, 0))
    door = 1.5
    u = s.l + (s.e - s.l - door) * r.choice((0.0, 1.0))
    s.fog = (COOL, 0.5)
    s.doors(u, door, 2.3, color=(0.7, 0.72, 0.74))
    for a, b in ((s.l, u), (u + door, s.e)):
        s.windows(a, b, color=(0.7, 0.72, 0.74), low=0.3, base=(WALL, c, STYLE["tiles"]))
        if b - a > 1.0:
            s.poster(a + 0.15, 0.5, 0.42, -0.02, "poster", thick=0.003, light=0.7)
    s.above(2.44, (0.7, 0.72, 0.74))
    s.real_lamp = (COOL, 1.0)


def garage(s):
    """Entrance of a parking garage with its gate down"""
    r, d = s.r, s.d
    s.h = min(2.75, s.h)
    s.shell(floor=(0.2, 0.2, 0.2), floor_style=1.0, back=(0.3, 0.3, 0.3), back_style="concrete", ceiling=(0.25, 0.25, 0.25))
    s.ambient = 0.2
    l, e = s.span(-d)
    s.panels(0.22, (0.85, 1, 0.9), 0.5, size=(1.2, 0.06), step=2.4)
    slats(s, l + 0.05, e - 0.05, -d + 0.12, 0.02, 2.2, (0.45, 0.46, 0.47), light=1.0)
    n = max(4, int((s.e - s.l) / 0.3))
    for i in range(n):
        x = s.l + (s.e - s.l) * i / n
        s.box(WALL, x, x + (s.e - s.l) / n, -0.06, 0.06, 2.3, 2.52, "fb", tint=(0.8, 0.5, 0.01) if i % 2 else (0.02, 0.02, 0.02), light=0.7)
    s.rings(METAL, [(s.l, 0.0, 2.52), (s.l, 0.0, s.h)], [0.02, 0.02], 5)
    x = s.e - 0.75 if r.random() < 0.5 else s.l + 0.25
    s.box(WALL, x, x + 0.5, -0.75, -0.3, 0, 1.45, "flrt", tint=(0.7, 0.5, 0.02))
    s.fixed(PRINTS, x + 0.08, x + 0.42, -0.297, 1.02, 1.3, s.pick("screen"), 0.6)
    s.box(LIGHT, x + 0.1, x + 0.4, -0.3, -0.29, 0.75, 0.9, "f", light=0.12, tint=(0.1, 1, 0.3))
    s.box(LIGHT, x + 0.18, x + 0.32, -0.6, -0.46, 1.45, 1.6, "flrt", light=0.7, tint=(1, 0.35, 0.02))
    # arm of the barrier
    a, b = (s.l + 0.05, x) if x > s.w / 2 else (x + 0.5, s.e - 0.05)
    n = max(4, int((b - a) / 0.35))
    for i in range(n):
        s.box(WALL, a + (b - a) * i / n, a + (b - a) * (i + 1) / n, -0.54, -0.5, 0.95, 1.05, "ftb", tint=(0.75, 0.02, 0.02) if i % 2 else (0.8, 0.8, 0.8), light=0.9)
    s.glass_block(s.l, s.e, 0, 1.2, -0.3)
    cell = s.art.names["parking/1" if r.random() < 0.6 else "parking/0"]
    s.fixed_name(cell, s.l + 0.3, s.l + 1.4, -0.05, 2.56, s.h - 0.02, (0.1, 1, 0.3), (0.01, 0.02, 0.01), 1, 0.3)
    s.real_lamp = ((0.85, 1, 0.9), 0.6)


def slats(s, u0, u1, v, z0, z1, tint, cell=None, light=0.2, step=0.085):
    """The slats of a roller shutter, with a picture across all of them"""
    n = max(3, int((z1 - z0) / step))
    z = np.linspace(z0, z1, n + 1)
    points, normals, uv, tris = [], [], [], []
    for i in range(n):
        for a, b, out0, out1, ny in ((0.0, 0.5, 0.0, 0.016, -0.35), (0.5, 1.0, 0.016, 0.0, 0.35)):
            za, zb = z[i] + (z[i + 1] - z[i]) * a, z[i] + (z[i + 1] - z[i]) * b
            k = len(points)
            points += [(u0, v + out0, za), (u1, v + out0, za), (u1, v + out1, zb), (u0, v + out1, zb)]
            normals += [(0, 0.937, ny)] * 4
            for x, y in ((0, za), (1, za), (1, zb), (0, zb)):
                t = (y - z0) / (z1 - z0)
                uv.append((cell[0] + (cell[2] - cell[0]) * x, cell[3] + (cell[1] - cell[3]) * t) if cell else (u0 + (u1 - u0) * x, -y))
            tris += [(k, k + 1, k + 2), (k, k + 2, k + 3)]
    s.put(PRINTS if cell else METAL, np.array(points, "f4"), np.array(normals, "f4"), np.array(uv, "f4"), tris, light, tint)


def shutters(s):
    """Closed for the night"""
    r = s.r
    s.ambient = 0.03
    n = max(1, round((s.e - s.l) / 3.3))
    first = r.randrange(4)
    for i in range(n):
        a, b = s.l + (s.e - s.l) * i / n, s.l + (s.e - s.l) * (i + 1) / n
        kind = (first + i) % 4 if r.random() < 0.75 else 3
        cell = s.art.of["shutter"][kind]
        # The picture is 1.5 times as wide as high. Cut off what doesn't fit instead of stretching it.
        share = min(1.0, (b - a) / ((s.h - 0.35) * 1.49))
        m = (cell[0] + cell[2]) / 2
        half = (cell[2] - cell[0]) / 2 * share
        slats(s, a + 0.05, b - 0.05, -0.1, 0.02, s.h - 0.34, WHITE, (m - half, cell[1], m + half, cell[3]), light=1.0)
        s.lamp((a + b) / 2, 0.75, s.h + 0.15, r.choice((SOFT, COOL, WARM)), 0.42)
        s.box(METAL, a, b, -0.2, 0.06, s.h - 0.36, s.h, "flrb", tint=(0.25, 0.25, 0.26))
        s.box(METAL, a, a + 0.06, -0.14, -0.02, 0, s.h, "flr", tint=(0.2, 0.2, 0.21))
        s.box(METAL, b - 0.06, b, -0.14, -0.02, 0, s.h, "flr", tint=(0.2, 0.2, 0.21))
        s.box(METAL, (a + b) / 2 - 0.1, (a + b) / 2 + 0.1, -0.09, -0.06, 0.16, 0.2, "flrt", extra=1.0)
        s.box(METAL, a + 0.05, b - 0.05, -0.12, -0.06, 0.0, 0.07, "ft", tint=(0.15, 0.15, 0.15))
    if r.random() < 0.5:
        s.poster(s.l + 0.12 + r.random() * 0.4, 1.1, 0.4, -0.075, thick=0.003)


def steel_door(s, u, w=0.9, h=2.05, color=(0.2, 0.22, 0.22), light=0.0):
    s.box(METAL, u - 0.05, u + w + 0.05, -0.02, 0.05, 0, h + 0.05, "flrt", tint=mix(color, BLACK, 0.3), light=light)
    s.box(METAL, u, u + w, 0.05, 0.065, 0.02, h, "flrt", tint=color, light=light)
    s.box(METAL, u + 0.12, u + w - 0.12, 0.065, 0.071, h * 0.58, h - 0.15, "flrtb", tint=mix(color, WHITE, 0.05), light=light)
    s.box(METAL, u + 0.12, u + w - 0.12, 0.065, 0.071, 0.2, h * 0.48, "flrtb", tint=mix(color, WHITE, 0.05), light=light)
    s.lathe(METAL, u + w - 0.09, 0.1, 1.0, [(0.001, 0), (0.03, 0.01), (0.03, 0.04), (0.001, 0.05)], 7, extra=1.0)


def service(s):
    """The back of a building: steel doors, meters, pipes, a fan, one window"""
    r = s.r
    s.ambient = 0.04
    tint, style = r.choice([((0.28, 0.27, 0.25), "concrete"), ((0.2, 0.09, 0.06), "brick"), ((0.4, 0.4, 0.36), "tiles"), ((0.22, 0.25, 0.26), "paint"), ((0.33, 0.28, 0.2), "tiles")])
    s.box(WALL, s.l, s.e, -0.3, 0.03, 0, s.h, "f", tint=tint, extra=STYLE[style], light=0.4)
    x = s.l + 0.25
    warm = r.choice([WARM, COOL, (0.75, 1, 0.8)])
    while x < s.e - 0.75:
        kind = r.choice(("door", "meters", "window", "fan", "pipes", "box", "door", "posters"))
        room = s.e - x
        if kind == "door" and room > 1.2:
            steel_door(s, x, color=r.choice([(0.18, 0.2, 0.2), (0.25, 0.07, 0.05), (0.08, 0.14, 0.2), (0.3, 0.3, 0.28)]), light=0.8)
            s.box(METAL, x + 0.32, x + 0.58, 0.03, 0.16, 2.3, 2.36, "flrt", tint=BLACK)
            s.box(LIGHT, x + 0.34, x + 0.56, 0.05, 0.15, 2.27, 2.3, "fb", light=0.6, tint=warm, seed=DYING if r.random() < 0.25 else STEADY)
            s.lamp(x + 0.45, 0.45, 2.25, warm, 1.0)
            x += 1.35
        elif kind == "meters":
            for i in range(r.randint(1, 3)):
                for z in (0.9, 1.4):
                    a = x + i * 0.32
                    if a + 0.28 > s.e:
                        break
                    s.box(METAL, a, a + 0.24, 0.03, 0.15, z, z + 0.36, "flrtb", tint=(0.42, 0.43, 0.42), light=0.5)
                    s.box(WALL, a + 0.04, a + 0.2, 0.15, 0.155, z + 0.17, z + 0.31, "f", tint=(0.6, 0.6, 0.55), light=0.6)
                    s.rings(METAL, [(a + 0.12, 0.09, z), (a + 0.12, 0.09, 0.0)], [0.014, 0.014], 5, tint=(0.35, 0.35, 0.35))
            x += 1.05
        elif kind == "window" and room > 1.0:
            s.box(METAL, x, x + 0.9, 0.03, 0.07, 1.15, 2.05, "flrtb", tint=(0.4, 0.4, 0.4), light=0.5)
            on = r.random() < 0.65
            s.box(LIGHT, x + 0.05, x + 0.85, 0.07, 0.073, 1.2, 2.0, "f", light=0.035 if on else 0.002, tint=mix(warm, WHITE, 0.3))
            for i in range(7):
                s.box(METAL, x + 0.08 + i * 0.12, x + 0.095 + i * 0.12, 0.09, 0.105, 1.15, 2.05, "flr", tint=(0.2, 0.2, 0.2))
            if on:
                s.lamp(x + 0.45, 0.3, 1.6, warm, 0.12)
            x += 1.15
        elif kind == "fan":
            s.box(METAL, x, x + 0.5, 0.03, 0.25, 1.95, 2.45, "flrtb", tint=(0.45, 0.45, 0.44), light=0.5)
            for i in range(6):
                s.box(METAL, x + 0.03, x + 0.47, 0.25, 0.275, 1.98 + i * 0.075, 2.02 + i * 0.075, "ftb", tint=(0.2, 0.2, 0.2), light=0.4)
            if room > 0.9:
                s.box(METAL, x - 0.02, x + 0.78, 0.05, 0.36, 0.05, 0.62, "flrt", tint=(0.5, 0.5, 0.48), light=0.3)
                for i in range(9):
                    s.box(METAL, x + 0.05, x + 0.56, 0.36, 0.368, 0.1 + i * 0.055, 0.12 + i * 0.055, "ftb", tint=(0.12, 0.12, 0.12), light=0.3)
            x += 0.95
        elif kind == "pipes":
            for i in range(r.randint(2, 4)):
                a, q = x + 0.08 + i * 0.13, r.choice((0.03, 0.045, 0.055))
                turn = r.uniform(1.9, 2.8)
                c = r.choice([(0.35, 0.35, 0.34), (0.28, 0.16, 0.1), (0.12, 0.13, 0.13), (0.45, 0.44, 0.4)])
                # up to the roof, or around a corner and along the wall
                path = [(a, 0.1, -0.3), (a, 0.1, s.top)] if r.random() < 0.6 else [(a, 0.1, -0.3), (a, 0.1, turn), (a + 0.03, 0.1, turn + 0.08), (a + 0.11, 0.1, turn + 0.11), (s.e, 0.1, turn + 0.11)]
                s.rings(METAL, path, [q] * len(path), 7, tint=c, light=0.5)
                for z in (0.5, 1.5):
                    s.rings(METAL, [(a, 0.1, z), (a, 0.1, z + 0.05)], [q * 1.25] * 2, 7, tint=c, light=0.5, caps=True)
            x += 0.7
        elif kind == "posters":
            for i in range(min(3, int(room / 0.5))):
                s.poster(x + i * 0.46, 0.85 + r.uniform(-0.04, 0.04), 0.42, 0.031, thick=0.003, light=0.7)
            x += 1.5
        else:
            s.box(METAL, x, x + 0.55, 0.03, 0.2, 0.55, 1.35, "flrtb", tint=r.choice([(0.35, 0.37, 0.35), (0.42, 0.4, 0.33)]), light=0.5)
            s.box(WALL, x + 0.2, x + 0.35, 0.2, 0.203, 1.0, 1.13, "f", tint=(0.75, 0.5, 0.02), light=0.5, extra=1.0)
            s.box(WALL, x + 0.265, x + 0.285, 0.203, 0.205, 1.02, 1.11, "f", tint=BLACK, light=0.5, extra=1.0)
            x += 0.75
    if not s.lamps:
        s.lamp((s.l + s.e) / 2, 0.3, 2.6, warm, 0.3)


def snack(s):
    """Doors of tiny bars, each with its own light box"""
    r = s.r
    s.ambient = 0.04
    tint, style = r.choice([((0.2, 0.08, 0.06), "brick"), ((0.1, 0.05, 0.14), "tiles"), ((0.05, 0.12, 0.12), "tiles"), ((0.3, 0.2, 0.12), "stone"), ((0.03, 0.03, 0.035), "paint")])
    s.box(WALL, s.l, s.e, -0.3, 0.03, 0, s.h, "f", tint=tint, extra=STYLE[style], light=0.8)
    bars = names.of_kind("bar", "izakaya", "club")
    n = max(1, round((s.e - s.l) / 2.0))
    for i in range(n):
        a = s.l + (s.e - s.l) * i / n
        w = (s.e - s.l) / n
        brand = bars[r.randrange(len(bars))] if i or not s.brand else s.brand
        main, accent = rgb(brand.main), rgb(brand.accent)
        u = a + w * 0.5 - 0.45 + r.uniform(-0.1, 0.1)
        wood = r.choice([(0.2, 0.03, 0.03), (0.03, 0.08, 0.06), (0.16, 0.08, 0.04), (0.04, 0.03, 0.1)])
        s.box(WOOD, u - 0.07, u + 0.97, 0.0, 0.06, 0, 2.17, "flrt", tint=mix(wood, BLACK, 0.4))
        s.box(WOOD, u, u + 0.9, 0.06, 0.08, 0.02, 2.1, "flrt", tint=wood)
        s.box(LIGHT, u + 0.32, u + 0.58, 0.08, 0.083, 1.35, 1.75, "f", light=0.06, tint=mix(accent, WARM, 0.6))
        s.frame(u + 0.29, u + 0.61, 1.32, 1.78, v=0.09, bar=0.03, color=(0.5, 0.35, 0.12), bare=1.0, bars=(u + 0.45,), light=0.6)
        s.rings(METAL, [(u + 0.78, 0.12, 0.9), (u + 0.78, 0.12, 1.25)], [0.014, 0.014], 5, tint=(0.6, 0.45, 0.2), extra=1.0)
        # small roof with a lamp
        s.box(METAL, u - 0.12, u + 1.02, 0.03, 0.42, 2.32, 2.36, "flrtb", tint=(0.05, 0.05, 0.05))
        s.box(LIGHT, u + 0.35, u + 0.55, 0.14, 0.24, 2.31, 2.32, "b", light=0.5, tint=WARM)
        s.lamp(u + 0.45, 0.25, 2.2, WARM, 0.7)
        s.fixed_name(s.art.names[brand.id], a + 0.12, a + w - 0.12, 0.075, 2.45, min(2.9, s.h - 0.04), accent, main, 0, 0.16, box=(a + 0.08, a + w - 0.08, 2.42, min(2.93, s.h - 0.01)))
        s.box(METAL, a + 0.06, a + w - 0.06, 0.03, 0.073, 2.4, min(2.95, s.h), "flrtb", tint=BLACK)
        if w > 1.55 and r.random() < 0.8:
            s.poster(u + 1.05 if r.random() < 0.5 and u + 1.6 < a + w else u - 0.55, 1.0, 0.4, 0.031, r.choice(("poster", "board")), thick=0.02)
        x = u - 0.35
        if x > s.l:
            # light box on wheels beside the door
            g = float(np.interp(x, (0, s.w), s.ground))
            k = Shop(s.art, r, 1, 1)
            k.box(METAL, -0.24, 0.24, -0.09, 0.09, 0.06, 0.98, "lrtk", tint=(0.6, 0.6, 0.6))
            word = s.art.names[r.choice(("bar|0", "bar|1"))]
            k.fixed_name(word, -0.21, 0.21, 0.092, 0.12, 0.92, accent, main, 0, 0.15, box=(-0.24, 0.24, 0.06, 0.98))
            s.add(k, (x, 0.32, g), turn=r.uniform(-30, 30))
    s.real_lamp = (WARM, 0.5)


def drink_machine(s, x0, v, kind):
    """98 cm wide, 1.83 m high, with bottles and cans behind its window. kind: 0 red, 1 white, 2 blue"""
    cell = s.art.of["vending"][kind]
    color = ((0.55, 0.02, 0.02), (0.72, 0.72, 0.71), (0.02, 0.08, 0.42))[kind]
    x1, low, high = x0 + 0.98, 0.68, 1.83
    s.box(METAL, x0, x1, v - 0.72, v, 0, high, "lrt", tint=color)
    s.quad(PRINTS, (x0, v, 0), (x1, v, 0), (x1, v, low), (x0, v, low), cell=(cell[0], cell[1] + (cell[3] - cell[1]) * 0.63, cell[2], cell[3]))
    for a, b, c, d in ((x0, x1, high - 0.07, high), (x0, x1, low, low + 0.04), (x0, x0 + 0.045, low, high), (x1 - 0.045, x1, low, high)):
        s.box(METAL, a, b, v - 0.03, v, c, d, "flrtb", tint=color)
    s.quad(WALL, (x0, v - 0.24, low), (x1, v - 0.24, low), (x1, v - 0.24, high), (x0, v - 0.24, high), light=10.7, tint=(0.8, 0.88, 0.95))
    for i, (kinds, tall) in enumerate(((["can"], 0.15), (["bottle", "can"], 0.2), (["bottle"], 0.24))):
        z = low + 0.11 + i * 0.335
        s.goods(x0 + 0.06, x1 - 0.06, v - 0.06, z, tall, kinds, light=10.65, gap=0.022, same=(1, 2))
        s.box(METAL, x0 + 0.045, x1 - 0.045, v - 0.24, v - 0.035, z - 0.06, z, "ft", tint=(0.75, 0.76, 0.78), light=10.45)
        for k in range(9):
            s.box(LIGHT, x0 + 0.075 + k * 0.095, x0 + 0.13 + k * 0.095, v - 0.035, v - 0.031, z - 0.045, z - 0.018, "f", light=0.09, tint=(1, 0.12, 0.05) if s.r.random() < 0.3 else (0.1, 0.4, 1))
    s.pane(x0 + 0.045, x1 - 0.045, low + 0.04, high - 0.07, v - 0.012)
    s.lamp(x0 + 0.49, v + 0.25, 1.3, COOL, 0.4)


def machines(s):
    """A niche with drink machines and toy capsules"""
    r, d = s.r, s.d
    s.shell(floor=(0.25, 0.25, 0.25), floor_style=1.0, back=(0.4, 0.42, 0.45), back_style="tiles", ceiling=(0.4, 0.4, 0.4))
    s.ambient = 0.25
    s.panels(0.2, COOL, 0.8, size=(1.2, 0.08), step=2.0)
    l, e = s.span(-0.9)
    x, kind = l + 0.08, r.randrange(3)
    while x + 0.95 < e:
        if r.random() < 0.6:
            kind = (kind + r.choice((1, 2))) % 3
            drink_machine(s, x, -0.15, kind)
            x += 1.02
        else:
            for i in range(2):
                for z in (0.12, 0.92):
                    s.box(GOODS, x + i * 0.47, x + i * 0.47 + 0.45, -0.62, -0.18, z, z + 0.76, "flrt", cell=s.pick("capsules"))
            s.box(METAL, x, x + 0.94, -0.62, -0.2, 0, 0.12, "f", tint=BLACK)
            x += 0.98
    if e - x > 0.3:
        s.lathe(WALL, x + 0.2, -0.4, 0, [(0.15, 0), (0.17, 0.75), (0.15, 0.8), (0.1, 0.8), (0.1, 0.7), (0.001, 0.7)], 9, tint=(0.05, 0.2, 0.5))
    cards(s, l, e, 2.1, -0.3, 0.7, 0.4)
    s.box(LIGHT, s.l, s.e, -0.02, 0.03, s.h - 0.08, s.h - 0.03, "fb", light=0.35, tint=r.choice((hue(0.5), hue(0.92), WHITE)))
    s.real_lamp = (COOL, 1.0)


def steam(self, u, z, color):
    """Two sheets of steam that rise from a door"""
    for v, wide, x in ((0.2, 0.55, -0.1), (0.5, 0.75, 0.12)):
        self.mist.quad("M_ShopSteam", (u + x - wide, v, z), (u + x + wide, v, z), (u + x + wide * 1.3, v + 0.35, z + 2.1), (u + x - wide * 1.3, v + 0.35, z + 2.1), cell=(0, 0, 1, 1), tint=mix(color, WHITE, 0.25), seed=self.r.random())


def awning(self, color, z=None, out=0.75):
    """A cloth roof with stripes"""
    z = z or self.h - 0.12
    self.overhang = out
    n = max(4, round((self.e - self.l) / 0.32))
    stripe = mix(color, WHITE, 0.75) if self.r.random() < 0.6 else color
    for i in range(n):
        a, b = self.l + (self.e - self.l) * i / n, self.l + (self.e - self.l) * (i + 1) / n
        c = stripe if i % 2 else color
        self.quad(WALL, (a, out, z - 0.32), (b, out, z - 0.32), (b, 0.03, z), (a, 0.03, z), tint=c, extra=1.0, light=0.0)
        self.quad(WALL, (a, 0.03, z - 0.01), (b, 0.03, z - 0.01), (b, out, z - 0.33), (a, out, z - 0.33), tint=c, extra=1.0, light=0.9)
        self.quad(WALL, (a, out, z - 0.52), (b, out, z - 0.52), (b, out, z - 0.32), (a, out, z - 0.32), tint=c, extra=1.0, light=0.3)
        self.quad(WALL, (b, out - 0.005, z - 0.52), (a, out - 0.005, z - 0.52), (a, out - 0.005, z - 0.32), (b, out - 0.005, z - 0.32), tint=c, extra=1.0, light=0.6)


def glass_block(self, u0, u1, z0, z1, v):
    """An invisible wall for open entrances, so that nobody walks in"""
    self.glass.quad("M_ShopBlock", (u0, v, z0), (u1, v, z0), (u1, v, z1), (u0, v, z1))


def pane_side(self, u, v0, v1, z0, z1):
    self.glass.quad(GLASS, (u, v0, z0), (u, v1, z0), (u, v1, z1), (u, v0, z1), seed=self.r.random())


Shop.steam, Shop.awning, Shop.glass_block, Shop.pane_side = steam, awning, glass_block, pane_side


def dress(s, sign="box"):
    """What every unit has: base, pillars, lid, header and the sign band. sign: box, neon, halo, board or none."""
    r = s.r
    low = min(s.ground) - 0.45
    x = STYLE[s.wall]
    room = s.pillar == 0  # brings its own floor and ceiling
    s.box(WALL, 0, s.w, -0.35, 0.03, low, 0.0, "f" if room else "ft", tint=mix(s.wall_tint, BLACK, 0.35), extra=x, light=0.0)
    for a, b in ((0, s.l), (s.e, s.w)):
        s.box(WALL, a, b, -s.pillar, 0.03, low, s.top, "flr", tint=s.wall_tint, extra=x, light=0.0)
    s.box(WALL, 0, s.w, -s.d, 0.03, s.h, s.top, "t", tint=(0.05, 0.05, 0.05), light=0.0)
    s.box(WALL, s.l, s.e, -0.3, 0.03, s.h, s.top, "f" if room else "fb", tint=mix(s.wall_tint, BLACK, 0.2), extra=x, light=0.0)
    # a step where the ground is lower than the floor
    drop = -min(s.ground)
    if drop > 0.16:
        for i in range(int(drop / 0.17)):
            z = -(i + 1) * 0.17
            s.box(WALL, s.l, s.e, 0.0, 0.03 + 0.28 * (i + 1), low, z, "flrt", tint=(0.25, 0.25, 0.24), extra=STYLE["concrete"], light=0.0)
    if sign != "none" and s.brand:
        sign_band(s, sign)
    elif s.top - s.h > 0.9:
        clutter(s)
    # old stickers on the pillars
    for a, b in ((0, s.l), (s.e, s.w)):
        for _ in range(r.randint(0, 4) if r.random() < 0.75 - s.busy * 0.6 else 0):
            w = min(r.uniform(0.07, 0.12), (b - a) * 0.8)
            s.poster(r.uniform(a, b - w), r.uniform(0.9, 1.9), w, 0.031, r.choice(("card", "record", "flatbox")), thick=0.002, light=0.0, tint=(0.7, 0.7, 0.7))


def brightness(c):
    return 0.3 * c[0] + 0.55 * c[1] + 0.15 * c[2]


def readable(brand):
    """The two colors of a brand for small signs, first the darker one, far enough from each other to read them"""
    dark, light = sorted((rgb(brand.main), rgb(brand.accent)), key=brightness)
    if brightness(light) - brightness(dark) < 0.3:
        if brightness(light) < 0.4:
            light = mix(light, WHITE, 0.85)
        else:
            dark = mix(dark, BLACK, 0.9)
    return dark, light


def clutter(s):
    """What hangs above doors without a sign: air conditioners, a duct, cables, a lamp in a cage"""
    r = s.r
    low, high = s.h + 0.1, s.top - 0.12
    u = s.l + r.uniform(0.0, 0.5)
    while u < s.e - 0.9 and high - low > 0.7:
        kind = r.randrange(4)
        if kind < 2:
            gray = r.uniform(0.35, 0.6)
            z = low + r.uniform(0.02, high - low - 0.62)
            s.box(METAL, u, u + 0.8, 0.12, 0.42, z, z + 0.56, "flrtb", tint=(gray, gray, gray * 0.95), light=0.0)
            for i in range(9):  # grille in front of the fan
                s.box(METAL, u + 0.05, u + 0.53, 0.42, 0.428, z + 0.05 + i * 0.053, z + 0.07 + i * 0.053, "ftb", tint=(gray * 0.3,) * 3, light=0.0)
            for x in (u + 0.08, u + 0.7):
                s.box(METAL, x, x + 0.04, 0.03, 0.44, z - 0.05, z, "flrb", tint=(0.12, 0.12, 0.12), light=0.0)
            s.rings(METAL, [(u + 0.78, 0.2, z + 0.12), (u + 0.9, 0.18, z + 0.08), (u + 0.93, 0.02, z + 0.06)], [0.025, 0.025, 0.025], 6, tint=(0.4, 0.39, 0.36), light=0.0)
            u += 1.15
        elif kind == 2:
            z = high - 0.3
            s.rings(METAL, [(u, 0.17, z), (min(u + 1.5, s.e), 0.17, z)], [0.13, 0.13], 10, tint=(0.4, 0.41, 0.42), extra=1.0, light=0.0, caps=True)
            for x in np.arange(u + 0.1, min(u + 1.5, s.e), 0.45):
                s.rings(METAL, [(x, 0.17, z), (x + 0.04, 0.17, z)], [0.14, 0.14], 10, tint=(0.25, 0.25, 0.26), light=0.0)
            u += 1.8
        else:
            s.box(METAL, u + 0.1, u + 0.4, 0.03, 0.16, low + 0.2, low + 0.62, "flrtb", tint=(0.3, 0.31, 0.3), light=0.0)
            u += 0.8
    for i in range(r.randint(1, 3)):
        z, sag = high + 0.02 - i * 0.05, r.uniform(0.03, 0.1)
        s.rings(METAL, [(s.w * t, 0.05 + 0.02 * i, z - sag * (1 - (2 * t - 1) ** 2)) for t in np.linspace(0, 1, 6)], [0.009] * 6, 4, tint=BLACK, light=0.0)


def sign_band(s, sign):
    """The sign above the shop: a light box with stripes and side fields, neon letters with a frame of tubes,
    letters lit from behind, or a painted board with lamps above it."""
    r, art = s.r, s.art
    main, accent = rgb(s.brand.main), rgb(s.brand.accent)
    cell = art.names[s.brand.id]
    words = [art.names[key] for key in (f"{s.brand.kind}/{i}" for i in range(3)) if key in art.names]
    tall = min(s.top - s.h - 0.12, r.uniform(0.95, 1.2))
    if tall < 0.4:
        return
    z0 = s.h + 0.05
    z1 = z0 + tall
    a, b, out = s.l * 0.4, s.w - (s.w - s.e) * 0.4, r.choice((0.12, 0.16, 0.22))

    def name(cell, u0, u1, low, high, ink, ground, mode, glow, v=out):
        s.fixed_name(cell, u0 + 0.12, u1 - 0.12, v, low + (high - low) * 0.1, high - (high - low) * 0.1, ink, ground, mode, glow, box=(u0, u1, low, high))

    def frame(color, size=0.035, bare=0.0, light=0.0):
        for u0, u1, y0, y1 in ((a, b, z1 - size, z1), (a, b, z0, z0 + size), (a, a + size, z0, z1), (b - size, b, z0, z1)):
            s.box(METAL, u0, u1, out - 0.01, out + 0.025, y0, y1, "flrtb", tint=color, extra=bare, light=light)

    if sign == "box":
        s.box(METAL, a, b, 0.03, out, z0, z1, "lrtb", tint=r.choice([(0.05, 0.05, 0.05), (0.5, 0.5, 0.5)]), light=0.0)
        frame(r.choice([(0.04, 0.04, 0.045), (0.55, 0.55, 0.57), mix(main, BLACK, 0.5)]))
        glow = r.uniform(0.13, 0.19)
        u0, u1, low, high = a, b, z0, z1
        stripes = {"konbini": 3, "drugstore": 1, "electronics": 1}.get(s.brand.kind, r.choice((0, 0, 1, 2)))
        for i in range(stripes):
            color = [accent, WHITE, mix(main, accent, 0.5)][i]
            size = tall * (0.085 if stripes > 1 else 0.12)
            s.quad(LIGHT, (a, out, low), (b, out, low), (b, out, low + size), (a, out, low + size), tint=color, light=glow)
            low += size
        if s.busy > 0.5 and tall > 0.9 and r.random() < 0.45:
            line = {"arcade": 2, "karaoke": 2, "konbini": 0}.get(s.brand.kind, r.choice((0, 1, 1)))
            s.ticker(a, b, out + 0.03, low, low + 0.26, line, r.choice([(1, 0.2, 0.02), (1, 0.45, 0.05), (0.1, 1, 0.25), (1, 0.05, 0.03)]))
            low += 0.26
        if b - a > 4.2 and words and r.random() < 0.7:
            word = r.choice(words)
            wide = min(max((word[2] - word[0]) / (word[3] - word[1]) * tall * 0.4, tall * 0.8), (b - a) * 0.3)
            if r.random() < 0.5:
                name(word, u0, u0 + wide, low, high, main, accent if brightness(accent) > 0.05 else WHITE, 0, glow)
                u0 += wide
            else:
                name(word, u1 - wide, u1, low, high, main, accent if brightness(accent) > 0.05 else WHITE, 0, glow)
                u1 -= wide
        name(cell, u0, u1, low, high, accent, main, 0, glow)
    elif sign == "neon":
        ink = accent if brightness(accent) > 0.12 else mix(main, WHITE, 0.2)
        s.box(METAL, a, b, 0.03, out, z0, z1, "lrtb", tint=(0.02, 0.02, 0.025), light=0.0)
        name(cell, a, b, z0, z1, ink, r.choice([(0.012, 0.012, 0.018), (0.03, 0.008, 0.012), (0.006, 0.014, 0.022)]), 1, 0.55)
        other = main if brightness(main) > 0.08 else hue(r.random(), 0.9)
        for k in range(r.choice((1, 1, 2))):
            e, v = 0.06 + 0.05 * k, out + 0.03
            ring = [(a + e, v, z0 + e), (b - e, v, z0 + e), (b - e, v, z1 - e), (a + e, v, z1 - e), (a + e, v, z0 + e)]
            for p, q in zip(ring, ring[1:]):
                s.rings(LIGHT, [p, q], [0.012, 0.012], 5, tint=other if k == 0 else ink, light=0.6)
    elif sign == "halo":
        # Dark letters in front of a bright board would have no glow around them, so the board gets dark and the letters bright.
        ink = accent if brightness(accent) > 0.12 else mix(main, WHITE, 0.4)
        ground = mix(main if brightness(accent) > 0.12 else accent, BLACK, 0.6)
        s.box(METAL, a, b, 0.03, out, z0, z1, "lrtb", tint=ground, light=0.0)
        name(cell, a, b, z0, z1, ink, ground, 2, 0.34)
        s.box(LIGHT, a, b, out - 0.02, out + 0.01, z0 - 0.02, z0 - 0.005, "fb", tint=mix(ink, WHITE, 0.3), light=0.22)
    else:
        s.box(WOOD, a, b, 0.03, out, z0, z1, "lrtb", tint=mix(main, BLACK, 0.3), light=0.0)
        name(cell, a, b, z0, z1, accent, main, 3, 0.4)
        frame(r.choice([(0.2, 0.1, 0.04), (0.03, 0.03, 0.03), accent]), 0.05, light=0.35)
        n = max(2, round((b - a) / 1.3))
        for i in range(n):
            u = a + (b - a) * (i + 0.5) / n
            s.rings(METAL, [(u, out, z1 + 0.02), (u, out + 0.22, z1 + 0.14), (u, out + 0.36, z1 + 0.03)], [0.012] * 3, 5, tint=BLACK)
            s.lathe(METAL, u, out + 0.36, z1 - 0.07, [(0.07, 0), (0.03, 0.1)], 8, tint=BLACK)
            s.ball(LIGHT, (u, out + 0.36, z1 - 0.065), (0.05, 0.05, 0.02), 6, 2, light=0.5, tint=SOFT)


def sidewalk(s, key):
    """What stands and hangs in front of a shop, so that one also sees it when walking along the wall"""
    r = s.r
    if s.brand and key not in ("bar", "club") and r.random() < 0.62:
        ink, ground = readable(s.brand)
        if r.random() < 0.35:
            ink, ground = ground, ink
        u = s.l * 0.55 if r.random() < 0.5 else s.w - (s.w - s.e) * 0.55
        upright = [k for k in (f"{s.brand.kind}|{i}" for i in range(2)) if k in s.art.names]
        if upright and r.random() < 0.75:
            cell = s.art.names[r.choice(upright)]
            shape = (cell[3] - cell[1]) / (cell[2] - cell[0])
            wide = r.uniform(0.4, 0.5)
            tall = min(wide * 0.8 * shape + 0.12, 1.75)
            s.hanging_sign(u, 4.1 - tall - r.uniform(0, 0.25), cell, ground, ink, size=(wide, tall), out=0.1 + wide)
        else:
            s.hanging_sign(u, 2.5, s.art.names[s.brand.id], ground, ink, size=(0.68, 0.36), out=0.78)
    # Flags: 0 ramen, 1 sale, 2 beer, 3 open, 4 open all night, 5 newly opened, 6 new clothes, 7 roasted here, 8 freshly baked
    flags = {"ramen": (0, 0, 3, 4), "curry": (3, 4), "izakaya": (2, 2, 3, 4), "cafe": (7, 8, 3), "drugstore": (1, 5), "karaoke": (3, 4), "konbini": (1, 8, 4), "flowers": (5, 1), "boutique": (6, 1, 5)}
    left = r.random() < 0.5
    if key not in ("shutters", "service", "garage", "snack", "machines", "bar", "club") and r.random() < 0.42:
        s.umbrellas(s.l + 0.12 if left else s.e - 0.12, 0.24 if key not in ("drugstore", "cosmetics", "flowers") else 0.66)
    if key in flags and r.random() < 0.38:
        s.flag(s.e - 0.35 if left else s.l + 0.1, 0.66, s.art.of["flag"][r.choice(flags[key])])


KINDS = {
    # function, smallest width, smallest depth, kinds of brands, how often in busy, medium and quiet streets, kind of sign
    "konbini": (konbini, 4.4, 1.2, ("konbini",), (1.1, 0.9, 0.35), ("box",)),
    "ramen": (eatery, 3.2, 1.2, ("ramen",), (1.0, 1.5, 0.7), ("board", "box", "halo")),
    "curry": (eatery, 3.2, 1.2, ("curry",), (0.4, 0.7, 0.2), ("box", "board")),
    "sushi": (lambda s: eatery(s, True), 3.2, 1.2, ("sushi",), (0.6, 0.8, 0.2), ("board", "halo", "box")),
    "izakaya": (izakaya, 3.0, 1.2, ("izakaya",), (0.7, 1.7, 1.3), ("board", "board", "box", "neon")),
    "arcade": (arcade, 4.2, 1.2, ("arcade",), (1.2, 0.35, 0.05), ("box", "neon")),
    "karaoke": (karaoke, 3.8, 1.2, ("karaoke",), (1.0, 0.6, 0.1), ("neon", "box")),
    "boutique": (boutique, 3.0, 0.9, ("fashion", "fashion", "watch", "beauty"), (2.0, 1.1, 0.25), ("halo", "halo", "box", "neon")),
    "sneakers": (sneakers, 3.2, 0.9, ("sneakers",), (1.0, 0.4, 0.05), ("halo", "neon", "box")),
    "drugstore": (drugstore, 3.4, 1.2, ("drugstore",), (1.2, 0.6, 0.1), ("box",)),
    "cosmetics": (lambda s: drugstore(s, True), 3.4, 1.2, ("cosmetics",), (0.8, 0.3, 0.0), ("box", "halo")),
    "electronics": (electronics, 3.4, 0.9, ("electronics",), (0.9, 0.5, 0.1), ("box",)),
    "phones": (lambda s: electronics(s, True), 3.4, 0.9, ("telecom",), (0.7, 0.3, 0.0), ("box",)),
    "records": (records, 3.0, 1.2, ("records",), (0.4, 0.9, 0.25), ("neon", "board", "halo")),
    "books": (books, 3.4, 1.2, ("books",), (0.5, 0.6, 0.2), ("box", "board")),
    "cafe": (cafe, 3.6, 1.2, ("cafe",), (1.1, 1.3, 0.4), ("board", "halo", "neon")),
    "flowers": (flowers, 2.8, 1.2, ("flowers",), (0.4, 0.55, 0.15), ("board", "halo")),
    "lobby": (lobby, 3.4, 0.9, ("hotel", "hotel", "finance"), (0.7, 0.9, 0.7), ("halo", "neon", "halo")),
    "bar": (stairs, 2.4, 0.9, ("bar",), (0.4, 1.1, 1.0), ("neon",)),
    "club": (lambda s: stairs(s, True), 2.8, 0.9, ("club",), (0.4, 0.5, 0.3), ("neon",)),
    "laundry": (laundry, 3.4, 1.2, ("laundry",), (0.0, 0.5, 0.8), ("box",)),
    "garage": (garage, 4.0, 0.9, ("parking",), (0.05, 0.45, 0.9), ("box",)),
    "machines": (machines, 2.4, 0.9, (), (0.3, 0.7, 0.9), ("none",)),
    "shutters": (shutters, 1.5, 0.0, ("fashion", "books", "electronics", "ramen", "beauty", "watch"), (0.06, 0.9, 2.4), ("board",)),
    "service": (service, 1.2, 0.0, (), (0.02, 0.8, 2.8), ("none",)),
    "snack": (snack, 1.8, 0.0, ("bar",), (0.1, 1.1, 2.4), ("none",)),
}


def choose(r, width, depth, rank, recent):
    """A kind for a unit that fits and that none of the neighbors has"""
    quiet, busy = np.clip((0.45 - rank) / 0.25, 0, 1), np.clip((rank - 0.4) / 0.3, 0, 1)
    weights = {}
    for key, (_, w, d, _, (often, medium, seldom), _) in KINDS.items():
        if width >= w and depth >= d:
            weights[key] = (often * busy + seldom * quiet + medium * (1 - busy - quiet)) * (0.02 if key in recent else 1)
    keys = list(weights)
    return r.choices(keys, [weights[k] + 1e-6 for k in keys])[0]


WALLS = [("concrete", (0.3, 0.29, 0.28)), ("tiles", (0.42, 0.4, 0.36)), ("stone", (0.3, 0.27, 0.23)), ("paint", (0.06, 0.06, 0.065)), ("brick", (0.2, 0.09, 0.06)), ("stone", (0.09, 0.09, 0.1)), ("paint", (0.4, 0.39, 0.37)), ("tiles", (0.1, 0.13, 0.15))]


def corner_slants(front, building):
    """How the rooms at both ends of a front have to lean so that they don't run into the walls around the corner."""
    a, b, out = np.array(front["a"]), np.array(front["b"]), np.array(front["out"])
    along = (b - a) / front["length"]
    result = []
    for corner, inward in ((a, along), (b, -along)):
        best = 0.0
        for part in building["shape"].geoms:
            ring = [np.array(p[:2]) for p in part.exterior.coords[:-1]]
            for i, p in enumerate(ring):
                if np.hypot(*(p - corner)) > 0.06:
                    continue
                for q in (ring[i - 1], ring[(i + 1) % len(ring)]):
                    side = q - p
                    size = np.hypot(*side)
                    if size < 0.05:
                        continue
                    side /= size
                    if abs(side @ out) < 0.08:
                        continue  # the front itself
                    if side @ out < 0:
                        # The angle inside the building between the front and the next wall. The rooms of both meet in its middle.
                        angle = math.acos(np.clip(side @ inward, -1, 1))
                        best = max(best, 1 / math.tan(max(angle / 2, 0.2)))
        result.append(best)
    return result


def build_units(plan, art):
    """Yields a finished Shop for every unit, with its place in the world."""
    recent, used = [], []
    taken = defaultdict(list)
    for f in fronts.make_fronts(plan):
        if f["near"] >= REACH:
            continue
        building = plan["buildings"][f["building"]]
        a, out = np.array(f["a"]), np.array(f["out"])
        along = (np.array(f["b"]) - a) / f["length"]
        style = random.Random(f["building"] * 7 + 3)
        wall, wall_tint = style.choice(WALLS)
        wall_tint = mix(wall_tint, WHITE, style.uniform(0, 0.08))
        slants = corner_slants(f, building)
        shape = building["shape"].buffer(0.03)
        for index, unit in enumerate(f["units"]):
            r = random.Random(unit["seed"])
            s0, s1 = unit["s0"], unit["s1"]
            width = s1 - s0
            first, last = index == 0, index == len(f["units"]) - 1
            heights = [f["za"] + (f["zb"] - f["za"]) * s / f["length"] for s in (s0, s1)]
            floor = max(heights) + 0.015
            ground = tuple(z - floor for z in heights)
            top = f["z"] + TOP - floor
            slant = (slants[0] if first else 0.0, slants[1] if last else 0.0)
            # The deepest room that stays in the building and out of the other rooms
            depth, lean, piers = 0.0, (0.0, 0.0), (0.2, 0.2)
            for d in DEPTHS:
                lean = tuple(min(q, 1.0) for q in slant)
                piers = tuple(min((0.45 if q else r.uniform(0.12, 0.2)) + max(q - 1.0, 0) * d, width * 0.3) for q in slant)
                l, e = piers[0], width - piers[1]
                corners = [(s0 + l, 0.0), (s0 + e, 0.0), (s0 + e - d * lean[1], -d), (s0 + l + d * lean[0], -d)]
                if corners[2][0] - corners[3][0] < 1.0:
                    continue
                zone = Polygon([a + along * u + out * v for u, v in corners])
                if zone.within(shape) and all(zone.intersection(q).area < 0.03 for q in taken[f["building"]]):
                    depth = d
                    taken[f["building"]].append(zone)
                    break
            else:
                lean = (0.0, 0.0)
                piers = (min(0.15, width * 0.1),) * 2
            key = choose(r, width, depth, f["rank"], recent[-3:]) if top > 3.4 else "service"
            recent.append(key)
            make, _, _, brand_kinds, _, signs = KINDS[key]
            brand = None
            if brand_kinds:
                here = a + along * (s0 + s1) / 2
                options = names.of_kind(r.choice(brand_kinds))

                def loneliness(b):
                    return min((np.hypot(*(here - at)) for i, at in used if i == b.id), default=1000) + r.random() * 25

                brand = max(options, key=loneliness)
                used.append((brand.id, here))
            s = Shop(art, r, width, max(depth, 0.12), ground, top, lean, piers, brand, f["rank"], wall, wall_tint)
            make(s)
            dress(s, r.choice(signs))
            sidewalk(s, key)
            s.bake()
            origin = (*(a + along * s0), floor)
            yield {"shop": s, "kind": key, "origin": origin, "along": along, "out": out, "front": f, "unit": unit, "rank": f["rank"], "near": f["near"]}


def to_world(rows, unit):
    """From the unit's own axes to north, east, up"""
    m = np.array(((*unit["along"], 0), (*unit["out"], 0), (0, 0, 1)))
    return rows[:, 0:3] @ m + np.array(unit["origin"]), rows[:, 3:6] @ m


def write_mesh(kits, origin, yaw, path):
    """Merges the units into one file, turned so that the walls run along its axes. Lumen needs that for its cards."""
    c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    back = np.array(((c, -s, 0), (s, c, 0), (0, 0, 1)))
    mesh = Mesh()
    for unit, kit in kits:
        for material, rows in kit.rows.items():
            row = np.concatenate(rows).astype("f8")
            t = np.concatenate(kit.tris[material])
            p, n = to_world(row, unit)
            p, n = (p - origin) @ back, n @ back
            # Corners have to run counterclockwise as seen from the side of the normal
            turned_away = np.einsum("ij,ij->i", np.cross(p[t[:, 2]] - p[t[:, 0]], p[t[:, 1]] - p[t[:, 0]]), n[t].sum(1)) < 0
            t[turned_away] = t[turned_away][:, (0, 2, 1)]
            mesh.add(material, p, n, row[:, 6:8], t, row[:, 8:10], row[:, 10:14])
    mesh.save(path)
    return mesh.triangle_count(), {m: sum(len(t) for t in mesh.parts[m][5]) for m in mesh.parts}


def group(units, size):
    """Joins neighbors with walls in about the same direction (or at right angles) until the group is `size` meters long."""
    groups = []
    for u in units:
        yaw = math.degrees(math.atan2(u["out"][1], u["out"][0]))
        middle = np.array(u["origin"][:2]) + u["along"] * u["shop"].w / 2
        best = None
        for g in groups[-60:]:
            turn = (yaw - g["yaw"] + 45) % 90 - 45
            low, high = np.minimum(g["low"], middle), np.maximum(g["high"], middle)
            if abs(turn) < 14 and np.hypot(*(high - low)) < size:
                far = np.hypot(*(middle - (g["low"] + g["high"]) / 2))
                if best is None or far < best[0]:
                    best = (far, g, low, high)
        if best:
            _, g, g["low"], g["high"] = best
            g["units"].append(u)
        else:
            groups.append({"yaw": yaw, "low": middle, "high": middle, "units": [u]})
    return groups


def lamps(units):
    """Real lamps for the busiest places: they throw the light of the shop onto the wet sidewalk."""
    wanted = [u for u in units if u["shop"].real_lamp and u["near"] < LAMP_REACH]
    wanted.sort(key=lambda u: -(u["rank"] * u["shop"].real_lamp[1] + 0.25 * u["shop"].w / 6 - u["near"] / 500))
    result = []
    for u in wanted[:LAMPS]:
        s = u["shop"]
        color, strength = s.real_lamp
        # In front of the awning if there is one, else it would only light up the cloth
        at = np.array(u["origin"]) + np.append(u["along"] * s.w / 2 + u["out"] * (s.overhang + 0.28), s.h - 0.1 - s.overhang * 0.6)
        yaw = math.degrees(math.atan2(u["out"][1], u["out"][0]))
        result.append({"kind": "rect", "at": [round(float(v) * 100, 1) for v in at], "turn": [-52, round(yaw, 2), 0], "color": [round(c, 3) for c in color],
                       "candela": round(26 * strength * min(s.w / 5, 1.3), 1), "reach": 800, "size": [round(min(s.w - 0.8, 5) * 100), 30], "shadow": False, "fog": 0.5})
    return result


def write(units, folder, path):
    """All meshes, meshes.json for the import and place.json for the map"""
    folder.mkdir(parents=True, exist_ok=True)
    for old in folder.glob("*.glb"):
        old.unlink()
    meshes, place, total, by_material = [], [], 0, Counter()
    for name, size, part in (("Shops", CHUNK, "shop"), ("Glass", CHUNK * 1.8, "glass"), ("Steam", CHUNK * 3, "mist")):
        chosen = [u for u in units if part == "shop" or getattr(u["shop"], part).rows]
        for i, g in enumerate(group(chosen, size)):
            low = min(u["origin"][2] for u in g["units"])
            origin = np.append((g["low"] + g["high"]) / 2, low)
            yaw = g["yaw"]
            asset = f"SM_{name}_{i:03d}"
            count, parts = write_mesh([(u, u["shop"] if part == "shop" else getattr(u["shop"], part)) for u in g["units"]], origin, yaw, folder / f"{asset}.glb")
            near = min(u["near"] for u in g["units"])
            meshes.append({"name": asset, "nanite": part == "shop", "triangles": count, "near": round(near)})
            place.append({"mesh": f"{path}/{asset}", "at": [[*(round(float(v) * 100, 2) for v in origin), round(yaw, 3), 1]], "collision": part != "mist", "shadow": part == "shop", "cull": 0 if part == "shop" else 9000})
            if part == "shop":
                total += count
                by_material.update(parts)
    light = lamps(units)
    (folder.parent / "meshes.json").write_text(json.dumps(meshes))
    (folder.parent / "place.json").write_text(json.dumps({"meshes": place, "lights": light}))
    print(len(units), "units,", sum(m["nanite"] for m in meshes), "meshes and", sum(not m["nanite"] for m in meshes), "of glass and steam,", f"{total:,} triangles,", len(light), "lamps")
    print("triangles per material", dict(by_material.most_common()))


def samples(art):
    """One of each kind side by side, for pictures"""
    x, units = 0.0, []
    for i, (key, (make, wide, _, brand_kinds, _, signs)) in enumerate(KINDS.items()):
        r = random.Random(i * 11 + 5)
        width = max(wide + 1.2, 5.6)
        brand = r.choice(names.of_kind(r.choice(brand_kinds))) if brand_kinds else None
        s = Shop(art, r, width, 1.6, brand=brand, busy=0.9, wall=WALLS[i % len(WALLS)][0], wall_tint=WALLS[i % len(WALLS)][1])
        make(s)
        dress(s, signs[0])
        sidewalk(s, key)
        s.bake()
        # Rows of nine shops that look north, 14 m apart
        row, column = divmod(i, 9)
        units.append({"shop": s, "kind": key, "origin": (row * 16.0, 30 - column * 7.0, 0.0), "along": np.array((0.0, -1.0)), "out": np.array((1.0, 0.0)), "rank": 1, "near": 10})
        print(key, "row", row, "middle at", round(30 - column * 7.0 - width / 2, 1), f"{s.triangles():,} triangles")
    return units


def main():
    art = Cells(OUT / "cells.json")
    if "--kinds" in sys.argv:
        write(samples(art), OUT / "test/meshes", "/Game/Lab/shops")
        return
    units = list(build_units(base.load(), art))
    print(Counter(u["kind"] for u in units).most_common())
    write(units, OUT / "all/meshes", "/Game/City/Shops")


if __name__ == "__main__":
    main()
