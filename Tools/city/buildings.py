"""All buildings of the district, made from the outlines and roofs of the official city model.

Rebuild everything (A is ~/UnrealProjects/neon-assets, about 1 minute, then about 5 minutes in Unreal):
    $A/tools/venv/bin/python Tools/city/buildings.py
    UnrealEditor-Cmd NeonDistrict.uproject -run=pythonscript -script=Tools/unreal/buildings.py
The first command writes $A/build/buildings: meshes, styles.json (window layout for the material), meshes.json, placement.json.

How it works: every building becomes a stack of steps (outline, bottom, top). The straight edges of the steps become walls.
A wall is divided into cells, one per bay and floor. The material draws the window of each cell from UV0, which counts bays and
floors, so a far wall is one flat rectangle. Near the crossing the same cells also get real depth.

Small things such as ledges, rails, pipes and air conditioners go into separate meshes (SM_Trim_...) that rays don't see.

What the material reads: UV0 = bays, floors (y below 0: wall without windows). UV1.x = style + 16 if flat, and the building's
random number in the fraction. UV1.y = size of a cell, see pack_size. Vertex color = wall color, alpha = dirt. On glass with real
depth the vertex color is the letter on the pane instead: its color, alpha = number of the letter + 1 in 255ths, 0 for none.
"""
import json
import math
import random
import time
from pathlib import Path

import numpy as np
from mapbox_earcut import triangulate_float64
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import distance_transform_edt
from shapely import STRtree, make_valid, points, union_all
from shapely.geometry import MultiPoint, MultiPolygon, Point, Polygon

import base
import fronts
from mesh import Mesh

ASSETS = Path.home() / "UnrealProjects/neon-assets"
OUT = ASSETS / "build/buildings"
NEAR = 260  # real depth and one mesh per building up to this distance from the crossing
SOLID = 330  # shops and collision up to here
BLOCK = 100  # farther away, one mesh per square of this size
TRIM = 65  # size of the squares for small things near the crossing
SHOP = fronts.SHOP_HEIGHT
MITRE = {"join_style": "mitre"}
WALL, GLASS, PART = "M_Facade", "M_GlassTower", "M_Roof"
NO_WINDOW = (0.0, -5.0)

# bay: width in meters, floor: height, rect: the window in its cell (left, bottom, right, top), panes: columns and rows,
# frame: half width of a bar in meters, recess: meters, rooms: cells per room, lit: share of lit rooms,
# kinds: share of offices, of bars and restaurants, the rest are flats. skin: see facade.hlsl. colors: linear.
STYLES = [
    dict(name="pencil", bay=1.9, floor=(3.2, 3.7), rect=(0.03, 0.05, 0.97, 0.84), panes=(1, 1), frame=0.035, recess=0.16, rooms=40, depth=7, lit=0.55, kinds=(0.35, 0.6), skin=0,
         colors=((0.34, 0.32, 0.30), (0.10, 0.10, 0.11), (0.58, 0.56, 0.52), (0.16, 0.16, 0.17), (0.36, 0.18, 0.13), (0.64, 0.64, 0.63))),
    dict(name="balconies", bay=3.4, floor=(3.0, 3.3), rect=(0.10, 0.02, 0.90, 0.72), panes=(2, 1), frame=0.03, recess=0.12, rooms=1, depth=6, lit=0.42, kinds=(0.0, 0.03), skin=1,
         colors=((0.58, 0.46, 0.33), (0.70, 0.67, 0.60), (0.34, 0.19, 0.12), (0.46, 0.46, 0.46), (0.62, 0.52, 0.44), (0.72, 0.72, 0.70))),
    dict(name="ribbon", bay=1.6, floor=(3.6, 4.0), rect=(0.0, 0.26, 1.0, 0.80), panes=(1, 1), frame=0.03, recess=0.14, rooms=5, depth=9, lit=0.40, kinds=(0.95, 0.03), skin=4,
         colors=((0.44, 0.44, 0.44), (0.60, 0.57, 0.51), (0.22, 0.24, 0.27), (0.38, 0.33, 0.28), (0.68, 0.67, 0.65))),
    dict(name="curtain", bay=1.5, floor=(3.8, 4.2), rect=(0.0, 0.0, 1.0, 1.0), panes=(1, 1), frame=0.03, recess=0.0, rooms=6, depth=10, lit=0.42, kinds=(0.95, 0.03), skin=5,
         colors=((0.06, 0.08, 0.10), (0.05, 0.07, 0.075), (0.09, 0.09, 0.10))),
    dict(name="concrete", bay=2.4, floor=(3.2, 3.6), rect=(0.26, 0.28, 0.74, 0.74), panes=(2, 1), frame=0.03, recess=0.18, rooms=1, depth=5, lit=0.38, kinds=(0.35, 0.05), skin=0,
         colors=((0.48, 0.48, 0.46), (0.36, 0.36, 0.36), (0.62, 0.59, 0.53), (0.26, 0.27, 0.28), (0.66, 0.66, 0.64))),
    dict(name="store", bay=3.0, floor=(4.0, 4.2), rect=(0.0, 0.0, 0.0, 0.0), panes=(1, 1), frame=0.03, recess=0.0, rooms=8, depth=8, lit=0.9, kinds=(0.0, 1.0), skin=6,
         colors=((0.66, 0.65, 0.62), (0.15, 0.15, 0.16), (0.50, 0.44, 0.38), (0.30, 0.34, 0.40))),
    dict(name="metal", bay=2.7, floor=(3.3, 3.8), rect=(0.10, 0.26, 0.90, 0.80), panes=(2, 1), frame=0.03, recess=0.10, rooms=2, depth=7, lit=0.42, kinds=(0.7, 0.2), skin=3,
         colors=((0.36, 0.39, 0.42), (0.16, 0.18, 0.21), (0.54, 0.54, 0.52), (0.24, 0.15, 0.12), (0.13, 0.18, 0.20), (0.62, 0.63, 0.64))),
    dict(name="brick", bay=2.6, floor=(3.3, 3.7), rect=(0.24, 0.22, 0.76, 0.82), panes=(2, 2), frame=0.035, recess=0.22, rooms=1, depth=6, lit=0.42, kinds=(0.3, 0.4), skin=2,
         colors=((0.34, 0.14, 0.09), (0.26, 0.15, 0.10), (0.40, 0.23, 0.15), (0.20, 0.12, 0.10), (0.46, 0.36, 0.27))),
    dict(name="stairs", bay=2.6, floor=(3.2, 3.6), rect=(0.16, 0.24, 0.84, 0.80), panes=(2, 1), frame=0.03, recess=0.15, rooms=2, depth=6, lit=0.45, kinds=(0.35, 0.5), skin=0,
         colors=((0.42, 0.40, 0.37), (0.27, 0.27, 0.28), (0.46, 0.38, 0.30), (0.17, 0.20, 0.20), (0.62, 0.61, 0.58))),
    dict(name="grid", bay=3.2, floor=(3.7, 4.1), rect=(0.09, 0.10, 0.91, 0.90), panes=(2, 1), frame=0.035, recess=0.45, rooms=3, depth=9, lit=0.42, kinds=(0.85, 0.1), skin=4,
         colors=((0.68, 0.66, 0.61), (0.55, 0.55, 0.56), (0.18, 0.18, 0.19), (0.56, 0.45, 0.36))),
    dict(name="fins", bay=1.4, floor=(3.5, 4.0), rect=(0.14, 0.03, 0.86, 0.97), panes=(1, 1), frame=0.03, recess=0.22, rooms=6, depth=8, lit=0.5, kinds=(0.5, 0.45), skin=3,
         colors=((0.12, 0.11, 0.10), (0.36, 0.29, 0.19), (0.08, 0.08, 0.09), (0.45, 0.45, 0.45))),
    dict(name="side", bay=3.6, floor=(3.2, 3.6), rect=(0.36, 0.40, 0.64, 0.70), panes=(2, 1), frame=0.03, recess=0.10, rooms=1, depth=4, lit=0.28, kinds=(0.2, 0.0), skin=0, colors=()),
    dict(name="ground", bay=5.0, floor=(4.2, 4.2), rect=(0.03, 0.03, 0.97, 0.66), panes=(3, 1), frame=0.035, recess=0.25, rooms=1, depth=7, lit=0.6, kinds=(0.1, 0.8), skin=0, colors=()),
]
INDEX = {s["name"]: i for i, s in enumerate(STYLES)}
# The buildings right at the crossing, picked by hand so that every corner looks different (index in plan["buildings"])
CHOSEN = {2585: "grid", 2750: "fins", 2137: "curtain", 2622: "store", 1780: "ribbon", 1904: "grid", 2776: "metal", 2254: "pencil", 2485: "stairs", 1552: "pencil", 1300: "brick"}

# What tenants paste on their windows and simple shops write above the door: only what they offer, no names
WORDS = [
    ("notosansjp_NotoSansJP[wght].ttf", "歯科 学習塾 美容室 法律相談 整体 不動産 英会話 旅行 会計 薬局 書店 眼科 鍼灸 写真 音楽 貸会議室 空室 珈琲"),
    ("delagothicone_DelaGothicOne-Regular.ttf", "居酒屋 喫茶 麻雀 占い 囲碁 酒場 焼鳥 寿司 中華 質屋 銭湯 麺 鍋 酒 カラオケ 古着 楽器 模型"),
]
VINYL = ((0.85, 0.85, 0.82), (0.85, 0.85, 0.82), (0.90, 0.62, 0.05), (0.75, 0.05, 0.04), (0.05, 0.20, 0.60), (0.03, 0.32, 0.16))


def word_table():
    """(first letter, number of letters) of each word. The letters stand in this order in the texture."""
    table, k = [], 0
    for _, words in WORDS:
        for word in words.split():
            table.append((k, len(word)))
            k += len(word)
    return table


def pack_size(width, height):
    """Bay width in steps of 8 cm and floor height in steps of 1/32 m from 2.5 m, in one number that survives Nanite's 14 bits."""
    w = min(127, max(1, round(width / 0.08)))
    h = min(63, max(0, round((height - 2.5) * 32)))
    return w + (h + 0.5) / 64


# ---- Shapes ----

def join(shapes):
    """Union on a grid of 1 cm. The survey has crossing outlines, which break a normal union."""
    return base.only_areas(union_all([make_valid(s) for s in shapes], grid_size=0.01))


def massing(b, lowest):
    """The building as steps from the ground up: [(outline, bottom, top)]. Each outline lies inside the one below."""
    outline, bottom = base.only_areas(b["shape"]), b["low"] - 1.5
    parts = []
    for rings in b["roof"]:
        p = np.array(rings[0])
        flat = Polygon(p[:, :2]).buffer(0)
        if flat.area > 0.3:
            parts.append((max(float(p[:, 2].mean()), lowest), flat))
    parts.sort(key=lambda r: r[0])
    steps = []  # lowest height, height x area, area, shapes
    for z, flat in parts:
        if not steps or z - steps[-1][0] > 1.4:
            steps.append([z, 0, 0, []])
        steps[-1][1] += z * flat.area
        steps[-1][2] += flat.area
        steps[-1][3].append(flat)
    if not steps:
        return [(outline, bottom, max(b["top"], lowest))]
    heights = [s[1] / s[2] for s in steps]
    above, covered = MultiPolygon(), [None] * len(steps)
    for k in range(len(steps) - 1, -1, -1):
        above = join([above, *steps[k][3]]).buffer(0.3, **MITRE).buffer(-0.3, **MITRE)
        covered[k] = above
    result = []
    for k in range(1, len(steps)):
        # Thin leftovers along the edges aren't terraces, they only come from walls measured twice.
        gone = base.only_areas(outline.difference(make_valid(covered[k])).buffer(-0.45, **MITRE).buffer(0.45, **MITRE))
        if gone.area < 4:
            continue
        rest = [p for p in base.only_areas(outline.difference(gone)).geoms if p.area > 5 and not p.buffer(-0.7).is_empty]
        if not rest:
            heights = heights[:k]
            break
        result.append((outline, bottom, heights[k - 1]))
        bottom, outline = heights[k - 1], base.only_areas(make_valid(MultiPolygon(rest).simplify(0.08)))
    return result + [(outline, bottom, heights[-1])]


def edges(outline):
    """Straight edges as (left end, direction to the right, direction out, length), as seen from outside."""
    for part in outline.geoms:
        for ring, outer in [(part.exterior, True)] + [(r, False) for r in part.interiors if Polygon(r).area > 4]:
            if ring.is_ccw != outer:
                ring = type(ring)(list(ring.coords)[::-1])
            corners = fronts._straight(ring)
            for i, first in enumerate(corners):
                second = corners[(i + 1) % len(corners)]
                length = float(np.hypot(*(second - first)))
                if length > 0.05:
                    d = (second - first) / length
                    yield second, -d, np.array((d[1], -d[0])), length


class Wall:
    """A vertical plane of a building. s runs to the right as seen from outside, z up, d out of the wall."""

    def __init__(self, a, t, out, length, step):
        self.a, self.t, self.out, self.length, self.step = a, t, out, length, step
        self.boxes = []  # covered rectangles: s0, s1, z0, z1
        self.front = None

    def at(self, s, z, d):
        s, z, d = np.broadcast_arrays(np.asarray(s, "f8"), np.asarray(z, "f8"), np.asarray(d, "f8"))
        # Two millimeters too long at both ends, so that no pixel stays open in the corners of a building
        s = s - 0.002 * (s <= 0) + 0.002 * (s >= self.length)
        xy = self.a + s[..., None] * self.t + d[..., None] * self.out
        return np.concatenate((xy, z[..., None]), -1)


def make_walls(steps, own_fronts):
    walls = []
    for k, (outline, bottom, top) in enumerate(steps):
        for a, t, out, length in edges(outline):
            for w in walls:
                s0 = float((a - w.a) @ w.t)
                if t @ w.t > 0.9998 and abs((a - w.a) @ w.out) < 0.06 and s0 > -0.1 and s0 + length < w.length + 0.1:
                    w.boxes.append((max(s0, 0), min(s0 + length, w.length), bottom, top))
                    break
            else:
                w = Wall(a, t, out, length, k)
                w.boxes.append((0, length, bottom, top))
                w.front = own_fronts.get((round(float(a[0]), 2), round(float(a[1]), 2))) if k == 0 else None
                walls.append(w)
    return walls


# ---- Drawing ----

TWO = np.array(((0, 1, 2), (0, 2, 3)))


class Pen:
    """Draws rectangles in the coordinates of a wall into a mesh. All numbers can be arrays, one entry per rectangle."""

    def __init__(self, mesh, wall, origin, material, ids, tint):
        self.mesh, self.wall, self.origin, self.material, self.ids, self.tint = mesh, wall, np.array((*origin, 0.0)), material, ids, tint

    def quads(self, corners, normal, uv=NO_WINDOW, material=None, ids=None, tint=None):
        """corners: four arrays (n, 3), counterclockwise from outside. uv: one place, or four arrays (n, 2)."""
        p = np.stack([c.reshape(-1, 3) for c in corners], 1)
        n = len(p)
        if not n:
            return
        if len(uv) == 4:
            uv = np.stack([np.broadcast_to(np.stack(np.broadcast_arrays(*map(np.asarray, c)), -1).reshape(-1, 2), (n, 2)) for c in uv], 1).reshape(-1, 2)
        triangles = (np.arange(n)[:, None, None] * 4 + TWO).reshape(-1, 3)
        if tint is not None and np.ndim(tint) == 2:
            tint = np.repeat(tint, 4, 0)
        self.mesh.add(material or self.material, p.reshape(-1, 3) - self.origin, normal, uv, triangles, self.ids if ids is None else ids, self.tint if tint is None else tint)

    def face(self, s0, s1, z0, z1, d=0, back=False, uv=None, **look):
        """Parallel to the wall, seen from the street, or from behind with back. uv: (u0, u1, v0, v1)"""
        at = self.wall.at
        c = [at(s0, z0, d), at(s1, z0, d), at(s1, z1, d), at(s0, z1, d)]
        if back:
            c = [c[1], c[0], c[3], c[2]]
        if uv is not None:
            u0, u1, v0, v1 = uv
            look["uv"] = ((u0, v0), (u1, v0), (u1, v1), (u0, v1))
        self.quads(c, (*(-self.wall.out if back else self.wall.out), 0), **look)

    def right(self, s, z0, z1, d0, d1, **look):
        """Seen from the right end of the wall. d0 is farther in than d1."""
        at = self.wall.at
        self.quads([at(s, z0, d1), at(s, z0, d0), at(s, z1, d0), at(s, z1, d1)], (*self.wall.t, 0), **look)

    def left(self, s, z0, z1, d0, d1, **look):
        at = self.wall.at
        self.quads([at(s, z0, d0), at(s, z0, d1), at(s, z1, d1), at(s, z1, d0)], (*-self.wall.t, 0), **look)

    def up(self, s0, s1, z, d0, d1, **look):
        at = self.wall.at
        self.quads([at(s0, z, d1), at(s1, z, d1), at(s1, z, d0), at(s0, z, d0)], (0, 0, 1), **look)

    def down(self, s0, s1, z, d0, d1, **look):
        at = self.wall.at
        self.quads([at(s0, z, d0), at(s1, z, d0), at(s1, z, d1), at(s0, z, d1)], (0, 0, -1), **look)

    def bar(self, s0, s1, z0, z1, d0, d1, ends=True, **look):
        """A block that sticks out of the wall from d0 to d1, without its back."""
        self.face(s0, s1, z0, z1, d1, **look)
        self.up(s0, s1, z1, d0, d1, **look)
        self.down(s0, s1, z0, d0, d1, **look)
        if ends:
            self.right(s1, z0, z1, d0, d1, **look)
            self.left(s0, z0, z1, d0, d1, **look)


def rectangles(mask):
    """Covers the True cells of a 2D mask with few rectangles: (row0, row1, column0, column1), ends excluded."""
    done, result = ~mask, []
    rows, columns = mask.shape
    for r in range(rows):
        c = 0
        while c < columns:
            if done[r, c]:
                c += 1
                continue
            e = c
            while e < columns and not done[r, e]:
                e += 1
            q = r + 1
            while q < rows and not done[q, c:e].any() and (c == 0 or done[q, c - 1]) and (e == columns or done[q, e]):
                q += 1
            done[r:q, c:e] = True
            result.append((r, q, c, e))
            c = e
    return result


def inside_boxes(boxes, s0, s1, z0, z1):
    """Which rectangles (arrays) lie completely in the union of the boxes? Checked at 9 points."""
    good = np.ones(np.broadcast(s0, z0).shape, bool)
    for fs in (0.01, 0.5, 0.99):
        for fz in (0.01, 0.5, 0.99):
            s, z = s0 + (s1 - s0) * fs, z0 + (z1 - z0) * fz
            hit = np.zeros(good.shape, bool)
            for b0, b1, y0, y1 in boxes:
                hit |= (s > b0 - 0.02) & (s < b1 + 0.02) & (z > y0 - 0.02) & (z < y1 + 0.02)
            good &= hit
    return good


# ---- One building ----

def choose_style(b, height, area, rank, dice, taken):
    """By size, height, usage and position. Direct neighbors get different styles."""
    usage, flats = b["usage"], b["usage"] in ("411", "412", "413", "414", "415")
    if height > 75:
        wish = {"curtain": 6, "grid": 1.5, "fins": 1}
    elif height < 9:
        wish = {"concrete": 4, "brick": 2, "metal": 2, "stairs": 1.5, "pencil": 1 if rank > 0.4 else 0}
    elif area > 1100 and usage in ("402", "404", "461") and height > 16:
        wish = {"store": 5, "grid": 1.5, "curtain": 1.5, "fins": 1}
    elif area < 170 and height > 11:
        wish = {"pencil": 5 + 4 * rank, "stairs": 3, "metal": 2, "brick": 1.5, "concrete": 1.5, "balconies": 5 if flats and rank < 0.5 else 0.3, "fins": 1.5}
    elif flats:
        wish = {"balconies": 7, "stairs": 1.5, "concrete": 2, "brick": 2, "metal": 1}
    elif area > 600:
        wish = {"ribbon": 3, "grid": 3, "curtain": 2.5, "metal": 1, "fins": 1.5, "store": 1.5 if rank > 0.5 else 0}
    else:
        wish = {"ribbon": 2, "grid": 1.5, "metal": 2.5, "brick": 1.5, "pencil": 2 * rank, "stairs": 1.5, "fins": 1.5, "concrete": 1.5, "curtain": 1}
    for name in taken:
        if name in wish:
            wish[name] *= 0.15
    names = [n for n in wish if wish[n] > 0]
    return dice.choices(names, [wish[n] for n in names])[0]


class Building:
    def __init__(self, index, b, own_fronts):
        self.index, self.b, self.dice = index, b, random.Random(f"building {index}")
        self.fronts = own_fronts
        self.near = b["shape"].distance(Point(0, 0))
        self.rank = max((f["rank"] for f in own_fronts), default=0)
        near_fronts = [f["z"] for f in own_fronts if f["near"] < SOLID]
        lowest = max(near_fronts) + SHOP + 0.6 if near_fronts else -1e9
        self.steps = massing(b, lowest)
        self.walls = make_walls(self.steps, {(round(f["a"][0], 2), round(f["a"][1], 2)): f for f in own_fronts})
        # The main body is the step with the most volume. Its floors set the lines for the whole building.
        self.main = max(range(len(self.steps)), key=lambda k: self.steps[k][0].area * (self.steps[k][2] - b["low"]))
        self.height = self.steps[self.main][2] - b["level"]

    def plan_floors(self, taken):
        b, dice = self.b, self.dice
        self.style = CHOSEN.get(self.index) or choose_style(b, self.height, b["shape"].area, self.rank, dice, taken)
        s = STYLES[INDEX[self.style]]
        self.seed = (dice.randrange(256) + 0.5) / 256
        shade = dice.uniform(0.75, 1.15)
        self.color = tuple(min(1, c * shade * dice.uniform(0.94, 1.06)) for c in dice.choice(s["colors"]))
        self.dirt = dice.uniform(0.25, 1) if self.style not in ("curtain", "store") else dice.uniform(0.1, 0.4)
        plain = dice.choice(STYLES[INDEX["concrete"]]["colors"])
        self.side_color = tuple(c * dice.uniform(0.8, 1.0) for c in (plain if dice.random() < 0.6 else self.color))
        self.start = max([f["z"] for f in self.fronts] + [b["level"] + 0.1]) + (SHOP + 0.05 if self.fronts else 0.4 if self.height < 9 else 4.2)
        self.parapet = 0.0 if self.height < 6 else dice.uniform(0.5, 1.1)
        room = self.steps[self.main][2] - self.start
        wanted = dice.uniform(*s["floor"])
        self.floors = max(1, round(room / wanted)) if room > 2.6 else 0
        self.floor = min(max(room / self.floors, 2.7), 4.4) if self.floors else wanted

    def plan_cells(self, wall):
        """Divides a wall into bays and floors."""
        wall.style = self.style if wall.main else "side"
        s = STYLES[INDEX[wall.style]]
        bay = s["bay"] if wall.main else s["bay"] * (0.8 + 0.4 * self.seed)
        wall.bays = max(1, round(wall.length / bay))
        wall.bay = wall.length / wall.bays
        top = max(y1 for _, _, _, y1 in wall.boxes)
        wall.rows = max(0, int((top - self.start + 0.05) / self.floor))

    def cut_ground(self, wall):
        """Takes the shop's zone out of the wall. Returns the zone for the simple ground floor far away, if there's one."""
        f = wall.front
        if not f:
            return None
        zone = (f["z"], f["z"] + (SHOP if f["near"] < SOLID else 4.2))
        boxes = []
        for s0, s1, z0, z1 in wall.boxes:
            if z0 >= zone[1] or z1 <= zone[0]:
                boxes.append((s0, s1, z0, z1))
                continue
            if f["near"] >= SOLID and z0 < zone[0]:
                boxes.append((s0, s1, z0, zone[0]))
            if z1 > zone[1]:
                boxes.append((s0, s1, zone[1], z1))
        wall.boxes = boxes
        return zone


def draw_wall(mesh, building, wall, origin, trim):
    """trim: (mesh, origin) for small things, or None far away, where walls stay flat"""
    detailed = trim is not None
    s = STYLES[INDEX[wall.style]]
    style = INDEX[wall.style]
    color = (*(building.color if wall.main else building.side_color), building.dirt)
    material = GLASS if wall.style == "curtain" else WALL
    # Each wall gets its own random number, so that rooms don't repeat around the corner.
    seed = (math.floor(building.seed * 256 + wall.step * 37 + abs(wall.a[0]) * 7) % 256 + 0.5) / 256
    size = pack_size(wall.bay, building.floor)
    pen = Pen(mesh, wall, origin, material, (style + seed, size), color)
    fine = Pen(trim[0], wall, trim[1], PART, (0.5, 0), (0.1, 0.1, 0.1, 0)) if detailed else None
    flat_ids = (style + 16 + seed, size)
    zone = building.cut_ground(wall)
    f = wall.front
    if zone and f["near"] < SOLID:
        # The ceiling over the shop, for everything that looks up from below
        pen.down(0, wall.length, zone[1], -1.65, 0, tint=(0.02, 0.02, 0.02, 0), material=WALL)
    elif zone:
        for unit in f["units"]:
            w = unit["s1"] - unit["s0"]
            k = unit["seed"] % 64
            ground = (INDEX["ground"] + 16 + (unit["seed"] % 256 + 0.5) / 256, pack_size(w, 4.2))
            pen.face(unit["s0"], unit["s1"], *zone, uv=(k, k + 1, 0, 1), ids=ground, material=WALL)
    elif building.height < 5 and wall.length > 1.8 and building.near < SOLID:
        # Kiosks, ticket offices and entrances: one shop window per side
        level, top, k = building.b["level"] + 0.05, max(z1 for *_, z1 in wall.boxes), int(seed * 64)
        pen.face(0, wall.length, level, top, uv=(k, k + 1, 0, 1), ids=(INDEX["ground"] + 16 + seed, pack_size(wall.length, top - level)), material=WALL)
        wall.boxes = [(s0, s1, z0, level) for s0, s1, z0, _ in wall.boxes if z0 < level]
    if not wall.boxes:
        return
    if detailed and not wall.main and building.near < 210:
        dress_side(fine, building, wall)
    # Which cells are windows? Those completely in the wall and not behind a neighbor.
    cells = np.zeros((wall.rows, wall.bays), bool)
    if wall.rows:
        i, j = np.meshgrid(np.arange(wall.bays), np.arange(wall.rows))
        z0 = building.start + j * building.floor
        cells = inside_boxes(wall.boxes, i * wall.bay, (i + 1) * wall.bay, z0, z0 + building.floor)
        cells &= z0 + building.floor * 0.4 > wall.hidden[i]
        if not wall.main:
            # Side walls of narrow buildings are mostly blank, with a column of small windows here and there.
            dice = random.Random(f"{building.index}/{wall.a[0]:.2f}")
            keep = np.array([dice.random() < (0.45 if wall.length > 7 else 0.3) for _ in range(wall.bays)])
            cells &= keep[None, :] & (wall.length > 2.2)
        if building.steps[wall.step][0].area < 30 and wall.step > building.main:
            cells[:] = False
    if building.floors == 0:
        cells[:] = False
    shaft = None
    if wall.main and wall.bays >= 6 and wall.style in ("ribbon", "grid", "metal", "concrete", "brick") and cells.any() and building.near < NEAR:
        dice = random.Random(f"shaft {building.index} {wall.a[0]:.2f}")
        if dice.random() < 0.6:
            shaft = dice.choice((1, 2, wall.bays - 2, wall.bays - 3, wall.bays // 2))
            cells[:, shaft] = False
    # Everything else is plain wall. The lines of the cells and the boxes divide it into rectangles.
    lines_s = sorted({0.0, wall.length, *(round(v, 3) for b in wall.boxes for v in b[:2]), *(i * wall.bay for i in range(wall.bays + 1) if cells.any())})
    lines_z = sorted({*(round(v, 3) for b in wall.boxes for v in b[2:]), *(building.start + j * building.floor for j in range(wall.rows + 1) if cells.any())})
    lines_s = np.array([v for i, v in enumerate(lines_s) if i == 0 or v - lines_s[i - 1] > 0.004])
    lines_z = np.array([v for i, v in enumerate(lines_z) if i == 0 or v - lines_z[i - 1] > 0.004])
    ms, mz = (lines_s[1:] + lines_s[:-1]) / 2, (lines_z[1:] + lines_z[:-1]) / 2
    plain = np.zeros((len(mz), len(ms)), bool)
    for s0, s1, z0, z1 in wall.boxes:
        plain |= (ms > s0) & (ms < s1) & (mz[:, None] > z0) & (mz[:, None] < z1)
    if cells.any():
        ci = np.clip((ms / wall.bay).astype(int), 0, wall.bays - 1)
        cj = np.floor((mz - building.start) / building.floor).astype(int)
        good = (cj >= 0) & (cj < wall.rows)
        plain &= ~(cells[np.clip(cj, 0, wall.rows - 1)][:, ci] & good[:, None])
    r = np.array(rectangles(plain), int).reshape(-1, 4)
    pen.face(lines_s[r[:, 2]], lines_s[r[:, 3]], lines_z[r[:, 0]], lines_z[r[:, 1]])
    if not cells.any():
        return
    if shaft is not None and building.seed < 0.7:
        draw_stairwell(fine or pen, building, wall, shaft, np.nonzero(cells.any(1))[0])
    if detailed and wall.main and wall.style != "store":
        draw_cells(pen, fine, building, wall, s, cells)
    else:
        r = np.array(rectangles(cells))
        r0, r1, c0, c1 = r.T
        pen.face(c0 * wall.bay, c1 * wall.bay, building.start + r0 * building.floor, building.start + r1 * building.floor, uv=(c0, c1, r0, r1), ids=flat_ids)
        if detailed and wall.style == "store":
            draw_joints(fine, building, wall, cells)


def draw_core(mesh, building, origin):
    """A dark block behind the windows. Where faces of different size meet, single pixels can stay open. Without the block,
    the lights behind the building would sparkle through them."""
    inset = 1.8 if building.style in ("balconies", "stairs") else 0.7
    for outline, bottom, top in building.steps:
        low = max(bottom, building.start)
        if top - low < 1:
            continue
        for a, t, out, length in edges(base.only_areas(outline.buffer(-inset, **MITRE).simplify(0.3))):
            Pen(mesh, Wall(a, t, out, length, 0), origin, PART, (0.95, 0), (0.01, 0.01, 0.01, 0)).face(0, length, low, top - 0.05)


def draw_stairwell(fine, building, wall, column, rows):
    """A tall strip of frosted glass with a landing on every floor. The lamps of a stairwell are always on."""
    w, h = wall.bay, building.floor
    wide = min(0.62 * w, 1.3)
    s0 = (column + 0.5) * w - wide / 2
    z0 = building.start + rows * h
    dice = random.Random(f"well {building.index}")
    color = dice.choice(((0.72, 0.90, 1.0), (1.0, 0.92, 0.80), (0.80, 1.0, 0.92)))
    n = len(rows)
    bright = np.array([dice.choice((0.030, 0.034, 0.038, 0.012)) for _ in range(n)])
    l, r = np.full(n, s0), np.full(n, s0 + wide)
    for i in range(n):
        fine.face(l[i], r[i], z0[i] + 0.30, z0[i] + h - 0.12, 0.02, material=PART, ids=(0.6, bright[i]), tint=(*color, 0))
    dark = dict(material=PART, ids=(0.45, 0), tint=(0.05, 0.05, 0.055, 0))
    fine.bar(l, r, z0 - 0.12, z0 + 0.30, 0, 0.05, **dark)
    fine.bar(l, r, z0 + h * 0.55, z0 + h * 0.55 + 0.05, 0.02, 0.05, **dark)
    for s in (s0 - 0.05, s0 + wide / 2 - 0.02, s0 + wide):
        fine.bar(s, s + 0.05, z0.min(), z0.max() + h, 0, 0.07, **dark)


def draw_joints(fine, building, wall, cells):
    """Department stores: a slim metal profile between the big panels."""
    top = building.start + (np.nonzero(cells.any(1))[0].max() + 1) * building.floor
    s = np.arange(1, wall.bays) * wall.bay
    if len(s):
        fine.bar(s - 0.03, s + 0.03, building.start, top, 0, 0.08, tint=(0.05, 0.05, 0.05, 0), ids=(0.4, 0))


def draw_cells(pen, fine, building, wall, s, cells):
    """Windows with real depth: a frame of wall, the sides of the opening and the glass."""
    j, i = np.nonzero(cells)
    w, h = wall.bay, building.floor
    s0, z0 = i * w, building.start + j * h
    x0, y0, x1, y1 = s["rect"]
    if wall.style == "balconies":
        draw_balconies(pen, fine, building, wall, s, cells)
        return
    if wall.style == "stairs" and wall.length > 6 and wall.front:
        # The stairs take the bay at one end
        end = 0 if building.seed < 0.5 else wall.bays - 1
        column = cells[:, end]
        draw_stairs(pen, fine, building, wall, end, np.nonzero(column)[0])
        keep = i != end
        i, j, s0, z0 = i[keep], j[keep], s0[keep], z0[keep]
    depth = -s["recess"]
    openings(pen, s0, z0, w, h, (x0, y0, x1, y1), depth)
    pen.face(s0 + x0 * w, s0 + x1 * w, z0 + y0 * h, z0 + y1 * h, depth, uv=(i + x0, i + x1, j + y0, j + y1), tint=paste_words(building, wall, i, j))
    dark = dict(material=PART, ids=(0.45, 0), tint=(0.05, 0.05, 0.055, 0))
    trim = dict(material=PART, ids=(0.65, 0), tint=(*(min(1, c * 1.15 + 0.02) for c in building.color), 0))
    rows = np.nonzero(cells.any(1))[0]
    if wall.style in ("curtain", "fins"):
        # Upright fins over the whole height
        for c in range(wall.bays + 1):
            column = cells[:, max(c - 1, 0)] | cells[:, min(c, wall.bays - 1)]
            for r0, r1, _, _ in rectangles(column[:, None]):
                deep, wide = (0.10, 0.025) if wall.style == "curtain" else (0.12, 0.05)
                at = min(max(c * w, wide), wall.length - wide)
                fine.bar(at - wide, at + wide, building.start + r0 * h, building.start + r1 * h, 0, deep, **dark)
    if wall.style in ("grid", "brick", "ribbon", "pencil", "concrete", "stairs", "metal"):
        # A ledge on each floor line, not where the wall ends
        thick, out = {"grid": (0.16, 0.06), "brick": (0.14, 0.10), "ribbon": (0.05, 0.05), "pencil": (0.10, 0.08), "concrete": (0.06, 0.05), "stairs": (0.08, 0.07), "metal": (0.04, 0.04)}[wall.style]
        for r in rows:
            for _, _, c0, c1 in rectangles(cells[r][None, :]):
                fine.bar(c0 * w, c1 * w, building.start + r * h - thick / 2, building.start + r * h + thick / 2, 0, out, **trim)
    if wall.style in ("brick", "concrete", "metal"):
        # Window sills
        fine.bar(s0 + x0 * w - 0.05, s0 + x1 * w + 0.05, z0 + y0 * h - 0.06, z0 + y0 * h, 0, 0.07, **trim)
    if wall.style == "pencil":
        # A closed strip with a dark profile between the floors, where the slab is
        fine.bar(s0, s0 + w, z0 + y1 * h, z0 + y1 * h + 0.05, 0, 0.05, ends=False, **dark)


def paste_words(building, wall, i, j):
    """Vertex colors for the windows at bays i and floors j: some tenants paste a word on their windows, one letter per window."""
    tint = np.zeros((len(i), 4))
    if wall.style not in ("pencil", "stairs", "metal", "brick", "concrete") or not wall.front:
        return tint
    dice = random.Random(f"words {building.index} {wall.a[0]:.2f}")
    place = {(a, b): k for k, (a, b) in enumerate(zip(i.tolist(), j.tolist()))}
    for row in range(min(7, wall.rows)):
        if dice.random() > {"pencil": 0.45, "stairs": 0.4}.get(wall.style, 0.22):
            continue
        first, count = dice.choice(word_table())
        starts = [a for a in range(wall.bays - count + 1) if all((a + n, row) in place for n in range(count))]
        if starts:
            start, color = dice.choice(starts), dice.choice(VINYL)
            for n in range(count):
                tint[place[start + n, row]] = (*color, (first + n + 1) / 255)
    return tint


def openings(pen, s0, z0, w, h, rect, depth):
    """The wall around each window and the four sides of the opening."""
    x0, y0, x1, y1 = rect
    xs, ys = (0, x0, x1, 1), (0, y0, y1, 1)
    for a in range(3):
        for b in range(3):
            if (a, b) != (1, 1) and xs[a + 1] - xs[a] > 1e-6 and ys[b + 1] - ys[b] > 1e-6:
                pen.face(s0 + xs[a] * w, s0 + xs[a + 1] * w, z0 + ys[b] * h, z0 + ys[b + 1] * h)
    if depth < -0.01:
        l, r, b, t = s0 + x0 * w, s0 + x1 * w, z0 + y0 * h, z0 + y1 * h
        if x0 > 0:
            pen.right(l, b, t, depth, 0)
        if x1 < 1:
            pen.left(r, b, t, depth, 0)
        pen.up(l, r, b, depth, 0)
        pen.down(l, r, t, depth, 0)


def draw_balconies(pen, fine, building, wall, s, cells):
    """Balconies inside the outline, so that signs still find a flat wall in front."""
    j, i = np.nonzero(cells)
    w, h, deep = wall.bay, building.floor, -1.15
    s0, z0 = i * w, building.start + j * h
    openings(pen, s0, z0, w, h, (0.05, 0.05, 0.95, 0.90), deep)
    x0, y0, x1, y1 = s["rect"]
    l, r, b, t = s0 + 0.05 * w, s0 + 0.95 * w, z0 + 0.05 * h, z0 + 0.90 * h
    # The wall at the back with its glass door
    pen.face(l, s0 + x0 * w, b, t, deep)
    pen.face(s0 + x1 * w, r, b, t, deep)
    pen.face(s0 + x0 * w, s0 + x1 * w, z0 + (y1 + 0.05) * h, t, deep)
    pen.face(s0 + x0 * w, s0 + x1 * w, b, z0 + (y1 + 0.05) * h, deep, uv=(i + x0, i + x1, j + y0, j + y1), tint=(0, 0, 0, 0))
    # Railing: panels in one of three kinds, with a rail on top
    kind = int(building.seed * 256) % 3
    rail = dict(material=PART, ids=(0.3, 0), tint=(0.25, 0.25, 0.26, 0))
    if kind == 0:
        panel = dict(tint=(*building.color, building.dirt * 0.5))
    elif kind == 1:
        panel = dict(material=PART, ids=(0.15, 0), tint=(0.10, 0.13, 0.13, 0))
    else:
        panel = dict(material=PART, ids=(0.4, 0), tint=(0.06, 0.05, 0.045, 0))
    pen.face(l, r, b, b + 1.0, -0.04, **panel)
    pen.face(l, r, b, b + 1.0, -0.08, back=True, **panel)
    fine.bar(l, r, b + 1.0, b + 1.06, -0.10, -0.01, ends=False, **rail)
    # An air conditioner on every other balcony
    dice = np.random.default_rng(building.index)
    some = dice.random(len(s0)) < 0.6
    unit = dict(material=PART, ids=(0.5, 0), tint=(0.42, 0.42, 0.40, 0.3))
    q, zz = l[some] + 0.1, b[some]
    fine.bar(q, q + 0.8, zz, zz + 0.62, deep + 0.05, deep + 0.38, **unit)
    # Slab edge
    rows = np.nonzero(cells.any(1))[0]
    trim = dict(material=PART, ids=(0.7, 0), tint=(*(min(1, c * 0.8 + 0.05) for c in building.color), 0))
    for row in rows:
        for _, _, c0, c1 in rectangles(cells[row][None, :]):
            fine.bar(c0 * w, c1 * w, building.start + row * h - 0.09, building.start + row * h + 0.09, 0, 0.05, **trim)


def draw_stairs(pen, fine, building, wall, column, rows):
    """An open staircase: two flights per floor, landings and a cold light tube on each floor."""
    if not len(rows):
        return
    w, h, deep = wall.bay, building.floor, -1.5
    s0 = column * w
    l, r = s0 + 0.08, s0 + w - 0.08
    bottom, top = building.start + rows.min() * h, building.start + (rows.max() + 1) * h
    pen.face(s0, l, bottom, top)
    pen.face(r, s0 + w, bottom, top)
    pen.face(l, r, bottom, top, deep)
    pen.right(l, bottom, top, deep, 0)
    pen.left(r, bottom, top, deep, 0)
    pen.up(l, r, bottom, deep, 0)
    pen.down(l, r, top, deep, 0)
    steel = dict(material=PART, ids=(0.45, 0), tint=(0.12, 0.13, 0.14, 0.4))
    tube = dict(material=PART, ids=(0.5, 0.35), tint=(0.75, 0.9, 1.0, 0))
    middle = deep / 2
    at = wall.at
    for row in rows:
        z = building.start + row * h
        # Landings at both ends, half a floor apart, and two sloping flights between them
        fine.bar(l, l + 0.7, z - 0.08, z, deep, 0, **steel)
        fine.bar(r - 0.7, r, z + h / 2 - 0.08, z + h / 2, deep, 0, **steel)
        for a, b, za, zb, d0, d1 in ((l + 0.7, r - 0.7, z, z + h / 2, middle, 0.0), (l + 0.7, r - 0.7, z + h, z + h / 2, deep, middle)):
            fine.quads([at(a, za, d1), at(b, zb, d1), at(b, zb, d0), at(a, za, d0)], (0, 0, 1), **steel)
            fine.quads([at(a, za - 0.15, d0), at(b, zb - 0.15, d0), at(b, zb - 0.15, d1), at(a, za - 0.15, d1)], (0, 0, -1), **steel)
            fine.quads([at(a, za - 0.15, d1), at(b, zb - 0.15, d1), at(b, zb + 0.04, d1), at(a, za + 0.04, d1)], (*wall.out, 0), **steel)
            if d1 == 0.0:
                # The rail follows the outer flight
                fine.quads([at(a, za + 0.95, d1), at(b, zb + 0.95, d1), at(b, zb + 1.02, d1), at(a, za + 1.02, d1)], (*wall.out, 0), **steel)
                posts = np.linspace(a, b, 8)
                zs = za + (zb - za) * (posts - a) / (b - a)
                fine.quads([at(posts - 0.012, zs, d1), at(posts + 0.012, zs, d1), at(posts + 0.012, zs + 0.95, d1), at(posts - 0.012, zs + 0.95, d1)], (*wall.out, 0), **steel)
        fine.face(l, l + 0.7, z, z + 1.0, 0, **steel)
        fine.face(l, l + 0.7, z, z + 1.0, -0.03, back=True, **steel)
        fine.bar((l + r) / 2 - 0.35, (l + r) / 2 + 0.35, z + h - 0.22, z + h - 0.17, deep + 0.02, deep + 0.09, **tube)


def dress_side(fine, building, wall):
    """What the back of a city looks like: rain pipes, air conditioners on brackets, exhaust ducts, cables, steel doors."""
    dice = random.Random(f"side {building.index} {wall.a[0]:.2f} {wall.a[1]:.2f}")
    top = max(z1 for *_, z1 in wall.boxes)
    ground = building.b["level"]
    length = wall.length
    if length < 1.6 or top - ground < 3:
        return

    def seen(s):
        """The wall is free above this height at the place s."""
        return max(ground - 0.3, float(wall.hidden[min(wall.bays - 1, int(s / wall.bay))]) + 0.3)

    grey = dice.uniform(0.10, 0.30)
    paint = dict(ids=(0.55, 0), tint=(grey, grey, grey * 0.96, 0.6))
    zinc = dict(ids=(0.36, 0), tint=(0.34, 0.35, 0.36, 0.7))
    at = np.array((0.35, length - 0.35)) if length > 5 else np.array((0.3,))
    for s in at:
        if dice.random() < 0.7 and top - seen(s) > 2:
            low = seen(s)
            fine.bar(s - 0.05, s + 0.05, low, top - 0.3, 0.03, 0.13, **paint)
            hold = np.arange(low + 1, top - 0.5, 2.4)
            if len(hold):
                fine.bar(np.full(len(hold), s - 0.09), np.full(len(hold), s + 0.09), hold, hold + 0.05, 0, 0.145, **paint)
    floors = np.arange(building.start + 0.4, top - 1.4, max(building.floor, 2.8))
    if len(floors) and length > 2.4:
        # Outdoor units of the air conditioners, stacked on every floor like the flats behind them
        for _ in range(1 + int(length / 6)):
            s = dice.uniform(0.6, max(0.7, length - 1.6))
            good = np.array([z for z in floors if z > seen(s) and dice.random() < 0.62])
            if len(good):
                n = len(good)
                l = np.full(n, s)
                fine.bar(l, l + 0.82, good, good + 0.62, 0.10, 0.42, ids=(0.5, 0), tint=(0.40, 0.40, 0.38, 0.8))
                fine.face(l + 0.06, l + 0.54, good + 0.07, good + 0.55, 0.425, ids=(0.45, 0), tint=(0.05, 0.05, 0.05, 0))
                fine.bar(l + 0.05, l + 0.77, good - 0.06, good, 0, 0.44, **zinc)
                fine.bar(s + 0.88, s + 0.94, good.min(), top - 0.4, 0, 0.06, ids=(0.6, 0), tint=(0.45, 0.43, 0.38, 0.8))
    if dice.random() < 0.38 and length > 4:
        # Exhaust duct of a kitchen, up to the roof
        s = dice.uniform(1.0, length - 1.6)
        low = seen(s) + (2.3 if seen(s) < ground + 1 else 0)
        if top - low > 3:
            fine.bar(s, s + 0.46, low, top + 0.9, 0.08, 0.5, **zinc)
            joints = np.arange(low, top + 0.9, 1.5)
            fine.bar(np.full(len(joints), s - 0.03), np.full(len(joints), s + 0.49), joints, joints + 0.05, 0.06, 0.53, **zinc)
            fine.bar(s - 0.15, s + 0.61, top + 0.9, top + 1.15, -0.1, 0.65, **zinc)
    if length > 3:
        # Cables and conduits across the wall
        for _ in range(dice.randrange(0, 3)):
            z, s = dice.uniform(ground + 2.6, min(top - 0.6, ground + 14)), dice.uniform(0.2, length * 0.5)
            if z > seen(s) and z > seen(min(length - 0.1, s + length * 0.4)):
                fine.bar(s, s + length * 0.4, z, z + 0.03, 0, 0.04, ids=(0.7, 0), tint=(0.03, 0.03, 0.03, 0))
    if length > 3.5 and seen(length / 2) < ground + 0.5 and dice.random() < 0.6:
        # Steel door with a small lamp, a meter box next to it
        s = dice.uniform(0.8, length - 2.2)
        z = float(base.load()["ground"].height(*(wall.a + wall.t * (s + 0.5)))) + 0.05
        shade = dice.choice(((0.10, 0.13, 0.14), (0.16, 0.15, 0.13), (0.20, 0.06, 0.05), (0.07, 0.10, 0.08)))
        fine.bar(s - 0.06, s + 1.0, z, z + 2.16, 0, 0.05, ids=(0.6, 0), tint=(0.10, 0.10, 0.10, 0.4))
        fine.face(s, s + 0.94, z, z + 2.1, 0.055, ids=(0.5, 0), tint=(*shade, 0.5))
        fine.bar(s + 0.80, s + 0.90, z + 0.98, z + 1.02, 0.055, 0.11, ids=(0.25, 0), tint=(0.5, 0.5, 0.5, 0))
        fine.bar(s + 0.30, s + 0.64, z + 2.35, z + 2.43, 0, 0.14, ids=(0.5, 0.12), tint=dice.choice(((0.8, 0.92, 1.0, 0), (1, 0.72, 0.38, 0))))
        fine.bar(s + 1.25, s + 1.65, z + 1.0, z + 1.55, 0, 0.16, ids=(0.55, 0), tint=(0.30, 0.31, 0.30, 0.7))


# ---- Roofs ----

def draw_roofs(mesh, building, origin, trim):
    o, detailed = np.array(origin), trim is not None
    real = draw_survey(*trim, building) if detailed else 0
    dice = building.dice
    grey = dice.uniform(0.10, 0.22)
    look = dict(ids=(0.9, 0), tint=(grey, grey, grey * dice.uniform(0.9, 1.05), dice.random()))
    edge = dict(ids=(0.7, 0), tint=(*(c * 0.9 for c in building.color), 0.5))
    for k, (outline, _, top) in enumerate(building.steps):
        upper = building.steps[k + 1][0] if k + 1 < len(building.steps) else MultiPolygon()
        for part in outline.geoms:
            rim = building.parapet if detailed and part.area > 25 else 0.0
            inner = base.only_areas(part.buffer(-0.22, **MITRE)) if rim else MultiPolygon([part])
            if inner.is_empty:
                rim, inner = 0.0, MultiPolygon([part])
            floor = base.only_areas(inner.difference(upper.buffer(0.01, **MITRE))) if not upper.is_empty else inner
            for p in floor.geoms:
                if p.area > 0.05:
                    mesh.flat(PART, [np.array(r.coords)[:-1, :2] - o for r in (p.exterior, *p.interiors)], z=top - (0.0 if rim else 0.02), **look)
            if not rim:
                continue
            # The wall goes up past the roof: its top and its inner side
            cap = base.only_areas(part.difference(inner))
            for p in cap.geoms:
                mesh.flat(PART, [np.array(r.coords)[:-1, :2] - o for r in (p.exterior, *p.interiors)], z=top + rim, **edge)
            for p in inner.geoms:
                for ring, outer in [(p.exterior, True)] + [(r, False) for r in p.interiors]:
                    c = np.array(ring.coords)[:, :2]
                    if ring.is_ccw != outer:
                        c = c[::-1]
                    a, b = c[:-1] - o, c[1:] - o
                    d = b - a
                    length = np.hypot(*d.T)
                    keep = length > 0.02
                    a, b, d = a[keep], b[keep], d[keep] / length[keep][:, None]
                    n = len(a)
                    low, high = np.full((n, 1), top), np.full((n, 1), top + rim)
                    points_ = np.stack((np.hstack((a, low)), np.hstack((b, low)), np.hstack((b, high)), np.hstack((a, high))), 1).reshape(-1, 3)
                    normals = np.repeat(np.column_stack((-d[:, 1], d[:, 0], np.zeros(n))), 4, 0)
                    mesh.add(PART, points_, normals, (0, 0), (np.arange(n)[:, None, None] * 4 + TWO).reshape(-1, 3), **edge)
        if detailed or outline.area > 250:
            free = base.only_areas(outline.difference(upper.buffer(0.3))) if not upper.is_empty else outline
            furnish_roof(*(trim or (mesh, origin)), building, free, top, detailed, last=k == len(building.steps) - 1, real=real)


def furnish_roof(mesh, origin, building, free, z, detailed, last, real):
    """Stair houses, water tanks, cooling units, pipes and antennas on the free part of a roof."""
    dice, o = building.dice, np.array(origin)
    parts = sorted(free.geoms, key=lambda p: -p.area)[:3]
    for part in parts:
        if part.area < 14:
            continue
        # Everything lines up with the longest edge
        box = part.minimum_rotated_rectangle
        c = np.array(box.exterior.coords)[:4]
        long = max(((c[1] - c[0]), (c[2] - c[1])), key=lambda v: np.hypot(*v))
        yaw = math.degrees(math.atan2(long[1], long[0]))
        room = part.buffer(-0.7)
        used = []

        def spot(w, d):
            """A free place for something of this size, or None"""
            if room.is_empty:
                return None
            x0, y0, x1, y1 = room.bounds
            u = np.array((math.cos(math.radians(yaw)), math.sin(math.radians(yaw))))
            v = np.array((-u[1], u[0]))
            for _ in range(14):
                m = np.array((dice.uniform(x0, x1), dice.uniform(y0, y1)))
                shape = Polygon([m + u * a * w / 2 + v * b * d / 2 for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))])
                if room.contains(shape) and not any(shape.intersects(q) for q in used):
                    used.append(shape.buffer(0.5))
                    return m - o
            return None

        light = dice.uniform(0.28, 0.45)
        if last and part.area > 45 and building.height > 9 and len(building.steps) == 1 and real < 3:
            at = spot(4.2, 2.8)
            if at is not None:
                mesh.box(PART, (*at, z), (4.0, 2.6, 2.7), yaw, ids=(0.8, 0), tint=(*building.side_color, 0.6), faces="nsewt")
                mesh.box(PART, (*at, z + 2.7), (4.3, 2.9, 0.12), yaw, ids=(0.8, 0), tint=(0.2, 0.2, 0.2, 0.6))
        if not detailed:
            for _ in range(min(3, int(part.area / 250))):
                at = spot(6, 3)
                if at is not None:
                    mesh.box(PART, (*at, z), (dice.uniform(3, 6), dice.uniform(2, 3), dice.uniform(1.5, 3)), yaw, ids=(0.6, 0), tint=(light, light, light, 0.5), faces="nsewt")
            continue
        if part.area > 40 and dice.random() < (0.65 if real < 3 else 0.25):
            at = spot(2.6, 2.2)
            if at is not None:
                tank(mesh, (*at, z), yaw, dice)
        for _ in range(min(9, int(part.area / 28)) if real < 3 else min(3, int(part.area / 80))):
            n = dice.choice((1, 2, 3, 4))
            at = spot(1.15 * n, 1.0)
            if at is not None:
                cooling_units(mesh, (*at, z), yaw, n, dice.random() < 0.4)
        if last and part.area > 20 and dice.random() < 0.7:
            at = spot(0.8, 0.8)
            if at is not None:
                antenna(mesh, (*at, z), dice)
        if part.area > 60:
            # Pipes on low blocks along the roof
            at = spot(7, 0.7)
            if at is not None:
                u = np.array((math.cos(math.radians(yaw)), math.sin(math.radians(yaw)), 0))
                v = np.array((-u[1], u[0], 0))
                for i in range(3):
                    p = np.array((*at, z + 0.28)) + v * (i - 1) * 0.2
                    mesh.tube(PART, p - u * 3.4, p + u * 3.4, 0.055, 6, ids=(0.35, 0), tint=(0.4, 0.4, 0.4, 0.4))


def draw_survey(mesh, origin, building):
    """The real machines, huts and frames on the roof, as the survey measured them. Returns how many there are.
    Billboards are left out: the signs package has its own."""
    faces = [np.array(rings[0]) for rings in building.b["extra"]]
    faces = [f for f in faces if len(f) > 2]
    parent = list(range(len(faces)))

    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    # Faces that share a corner belong to the same thing.
    owner = {}
    for i, f in enumerate(faces):
        for q in np.rint(f * 50).astype(int).tolist():
            parent[root(i)] = root(owner.setdefault(tuple(q), i))
    things = {}
    for i in range(len(faces)):
        things.setdefault(root(i), []).append(faces[i])
    count = 0
    for key, thing in things.items():
        p = np.concatenate(thing)
        low, high = p.min(0), p.max(0)
        middle = Point(*((low + high) / 2)[:2])
        roof = max((top for outline, _, top in building.steps if outline.contains(middle)), default=None)
        if roof is None or low[2] < roof - 1.6 or low[2] > roof + 6 or high[2] - low[2] > 8 or len(thing) < 4:
            continue
        # A little width keeps the rectangle around a flat thing from collapsing into a line.
        a, b, c = np.array(MultiPoint(p[:, :2]).buffer(0.01).minimum_rotated_rectangle.exterior.coords)[:3]
        thin, wide = sorted((np.hypot(*(b - a)), np.hypot(*(c - b))))
        if thin < 1.2 and high[2] - low[2] > 2.6 and wide > 2.5:
            continue
        # Things that float in the survey, because their legs are missing, stand on the roof.
        drop = np.array((*origin, max(0.0, low[2] - roof - 0.05)))
        shade = random.Random(f"{building.index} {key}").uniform(0.12, 0.42)
        look = dict(ids=(0.55, 0), tint=(shade, shade, shade * 0.97, 0.8))
        count += 1
        for f in thing:
            q = np.roll(f, -1, 0)
            n = -np.array((((f[:, 1] - q[:, 1]) * (f[:, 2] + q[:, 2])).sum(), ((f[:, 2] - q[:, 2]) * (f[:, 0] + q[:, 0])).sum(), ((f[:, 0] - q[:, 0]) * (f[:, 1] + q[:, 1])).sum()))
            size = np.linalg.norm(n)
            if size < 0.02:
                continue
            n /= size
            # Triangles in the plane of the face
            u = np.cross(n, (0, 0, 1) if abs(n[2]) < 0.9 else (1, 0, 0))
            u /= np.linalg.norm(u)
            flat = np.column_stack((f @ u, f @ np.cross(n, u)))
            triangles = triangulate_float64(flat, np.array([len(f)], "u4")).reshape(-1, 3).astype("i8")
            if len(triangles):
                mesh.add(PART, f - drop, n, (0, 0), triangles, **look)
                mesh._face_outward(PART, len(f), triangles)
    return count


def tank(mesh, at, yaw, dice):
    """A drinking water tank on a steel frame"""
    x, y, z = at
    steel = dict(ids=(0.45, 0), tint=(0.15, 0.15, 0.16, 0.5))
    for a in (-0.9, 0.9):
        for b in (-0.7, 0.7):
            c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
            mesh.box(PART, (x + a * c - b * s, y + a * s + b * c, z), (0.1, 0.1, 0.9), yaw, faces="nsew", **steel)
    mesh.box(PART, (x, y, z + 0.9), (2.2, 1.8, 0.1), yaw, **steel)
    shell = dict(ids=(0.35, 0), tint=dice.choice(((0.50, 0.48, 0.42, 0.7), (0.40, 0.45, 0.48, 0.6), (0.55, 0.55, 0.52, 0.8))))
    if dice.random() < 0.5:
        mesh.box(PART, (x, y, z + 1.0), (2.0, 1.6, 1.6), yaw, faces="nsewt", **shell)
        for i in (0.5, 1.0):
            mesh.box(PART, (x, y, z + 1.0 + i), (2.05, 1.65, 0.05), yaw, **shell)
    else:
        mesh.tube(PART, (x, y, z + 1.0), (x, y, z + 2.5), 0.85, 14, **shell)
        mesh.tube(PART, (x, y, z + 2.5), (x, y, z + 2.75), 0.85, 14, radius_end=0.2, caps=True, **shell)


def cooling_units(mesh, at, yaw, n, tall):
    """Air conditioners in a row, with their fans"""
    c, s = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    high = 1.7 if tall else 0.85
    for i in range(n):
        a = (i - (n - 1) / 2) * 1.12
        x, y = at[0] + a * c, at[1] + a * s
        mesh.box(PART, (x, y, at[2] + 0.12), (1.0, 0.78 if tall else 0.4, high), yaw, ids=(0.5, 0), tint=(0.42, 0.42, 0.40, 0.6), faces="nsewt")
        if tall:
            mesh.tube(PART, (x, y, at[2] + 0.12 + high), (x, y, at[2] + 0.2 + high), 0.34, 12, ids=(0.4, 0), tint=(0.08, 0.08, 0.08, 0), caps=True)
        else:
            mesh.tube(PART, (x - s * 0.2, y + c * 0.2, at[2] + 0.55), (x - s * 0.23, y + c * 0.23, at[2] + 0.55), 0.29, 12, ids=(0.4, 0), tint=(0.05, 0.05, 0.05, 0), caps=True)


def antenna(mesh, at, dice):
    x, y, z = at
    high = dice.uniform(2.5, 6)
    steel = dict(ids=(0.35, 0), tint=(0.3, 0.3, 0.3, 0.3))
    mesh.tube(PART, (x, y, z), (x, y, z + high), 0.03, 5, **steel)
    for i in range(dice.randrange(2, 5)):
        h, a = z + high * (0.6 + 0.12 * i), dice.uniform(0.3, 0.8)
        mesh.tube(PART, (x - a, y, h), (x + a, y, h), 0.012, 4, **steel)


def draw_crown(mesh, building, origin):
    """Light lines around the top of a tower and red lights for aircraft"""
    dice = building.dice
    o = np.array(origin)
    outline, _, top = building.steps[building.main]
    top += building.parapet
    color = dice.choice(((0.75, 0.9, 1.0), (1.0, 0.75, 0.45), (0.25, 0.7, 1.0), (0.9, 0.35, 1.0), (1, 1, 1)))
    for a, t, out, length in edges(outline):
        if length < 3:
            continue
        wall = Wall(a, t, out, length, 0)
        pen = Pen(mesh, wall, o, PART, (0.5, 0.14), (*color, 0))
        pen.bar(0, length, top - 0.35, top - 0.10, 0, 0.10)
        if building.height > 90:
            pen.bar(0, length, top - building.floor * 2 - 0.2, top - building.floor * 2, 0, 0.10)
    high = building.steps[-1][2]
    for z in (high + 0.5, (high + building.b["level"]) / 2) if building.height > 100 else (high + 0.5,):
        shape = max((building.steps[-1][0] if z > top else outline).geoms, key=lambda p: p.area)
        corners = np.array(shape.minimum_rotated_rectangle.exterior.coords)[:4]
        middle = corners.mean(0)
        for c in corners:
            on = np.array(shape.exterior.interpolate(shape.exterior.project(Point(*c))).coords[0])
            x, y = on + (on - middle) / np.hypot(*(on - middle)) * 0.15 - o
            # The second number above 0.9 makes the material blink slowly.
            mesh.box(PART, (x, y, z), (0.45, 0.45, 0.6), ids=(0.5, 0.95), tint=(1, 0.03, 0.02, 0))


def draw_edge_light(mesh, origin, building):
    """A thin line of light along the roof edge, on a few buildings at the busy streets"""
    dice = random.Random(f"edge {building.index}")
    if building.height < 12 or building.height > 60 or dice.random() > 0.04 + 0.22 * building.rank:
        return
    color = dice.choice(((1.0, 0.16, 0.42), (0.16, 0.55, 1.0), (0.55, 0.22, 1.0), (1.0, 0.62, 0.30), (0.7, 0.9, 1.0), (0.1, 0.9, 0.8)))
    outline, _, top = building.steps[building.main]
    upright = dice.random() < 0.35
    for a, t, out, length in edges(outline):
        w = next((w for w in building.walls if w.main and w.out @ out > 0.99 and abs((a - w.a) @ w.out) < 0.1), None)
        if w is None or length < 1.5:
            continue
        pen = Pen(mesh, Wall(a, t, out, length, 0), origin, PART, (0.5, 0.16), (*color, 0))
        z = top + building.parapet
        pen.bar(0, length, z - 0.14, z - 0.08, 0, 0.05)
        if upright:
            pen.bar(0.02, 0.08, building.start + 0.6, z - 0.14, 0, 0.05)
            pen.bar(length - 0.08, length - 0.02, building.start + 0.6, z - 0.14, 0, 0.05)


# ---- The skyline beyond the model ----

def make_ring(ground):
    """Simple dark blocks from the edge of the model to 1.6 km, denser and lower nearby, with some towers."""
    dice = random.Random("ring")
    mesh = Mesh()
    grid = 46
    for gx in range(-1650, 1651, grid):
        for gy in range(-1650, 1651, grid):
            x, y = gx + dice.uniform(-9, 9), gy + dice.uniform(-9, 9)
            far = math.hypot(x, y)
            if max(abs(x), abs(y)) < base.HALF + 22 or far > 1640 or dice.random() < 0.12 + 0.25 * (far > 1100):
                continue
            tower = dice.random() < 0.035
            height = dice.uniform(70, 190) if tower else min(65, dice.gammavariate(3, 8) + 8)
            size = (dice.uniform(28, 44), dice.uniform(26, 40)) if tower else (dice.uniform(18, 38), dice.uniform(16, 36))
            level = float(ground.height(x, y)) - 6
            style = dice.choice(("curtain", "ribbon", "grid") if tower else ("balconies", "ribbon", "concrete", "metal", "grid", "pencil"))
            s = STYLES[INDEX[style]]
            color = (*(c * 0.7 for c in dice.choice(s["colors"])), 0.4)
            yaw = dice.choice((0, 15, 30, -20)) + dice.uniform(-4, 4)
            c0, s0 = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
            corners = [np.array((x + a * size[0] / 2 * c0 - b * size[1] / 2 * s0, y + a * size[0] / 2 * s0 + b * size[1] / 2 * c0)) for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
            floor = dice.uniform(3.2, 4.0)
            rows = max(1, round((height + 2) / floor))
            for a, t, out, length in edges(MultiPolygon([Polygon(corners)])):
                if out @ np.array((x, y)) > 0.35 * far:
                    continue  # nobody sees the side that faces away
                bays = max(1, round(length / (s["bay"] * 1.3)))
                ids = (INDEX[style] + 16 + (dice.randrange(256) + 0.5) / 256, pack_size(length / bays, floor))
                pen = Pen(mesh, Wall(a, t, out, length, 0), (0, 0), GLASS if style == "curtain" else WALL, ids, color)
                pen.face(0, length, level, level + rows * floor, uv=(0, bays, 0, rows))
            mesh.flat(PART, [[tuple(c) for c in corners]], z=level + rows * floor, ids=(0.9, 0), tint=(0.1, 0.1, 0.1, 0.5))
            if tower:
                mesh.box(PART, (x, y, level + rows * floor), (0.8, 0.8, 1.2), ids=(0.5, 0.95), tint=(1, 0.03, 0.02, 0))
    return mesh


# ---- Dirt ----

def make_grime(path, size=1024):
    """A texture without seams for all walls and roofs. Red: grain of concrete, green: streaks of rain, blue: large stains.
    Alpha: 16 x 16 letters as distance to their outline (one half on the outline, 1 = an eighth of a letter inside)."""
    rng = np.random.default_rng(5)
    fy, fx = np.meshgrid(np.fft.fftfreq(size) * size, np.fft.fftfreq(size) * size, indexing="ij")

    def noise(weight):
        # Filtering in frequency space keeps the edges seamless.
        v = np.fft.ifft2(np.fft.fft2(rng.standard_normal((size, size))) * weight).real
        return v / v.std()

    f = np.hypot(fx, fy) + 1e-6
    grain = noise((f > 6) / f ** 0.9) + 0.8 * noise((f > 60) * (f < 300) * 1.0)
    streaks = noise(np.exp(-(fy / 2.2) ** 2) * (abs(fx) > 3) / (abs(fx) + 6) ** 0.7) + 0.35 * noise((f > 3) / f ** 1.3)
    stains = noise((f > 1.5) / f ** 1.9)
    low = [np.clip(0.5 + v * k, 0, 1) for v, k in ((grain, 0.12), (streaks, 0.17), (stains, 0.18))]
    letters = np.zeros((size, size))
    cell, fine = size // 16, 4
    k = 0
    for file, words in WORDS:
        font = ImageFont.truetype(str(ASSETS / "fonts" / file), int(cell * fine * 0.82))
        if "wght" in file:
            font.set_variation_by_axes([900])
        for letter in words.replace(" ", ""):
            im = Image.new("L", (cell * fine,) * 2)
            ImageDraw.Draw(im).text((cell * fine / 2,) * 2, letter, 255, font, anchor="mm")
            shape = np.array(im) > 127
            away = (distance_transform_edt(shape) - distance_transform_edt(~shape)) / (cell * fine / 8)
            x, y = k % 16 * cell, k // 16 * cell
            letters[y:y + cell, x:x + cell] = np.clip(0.5 + 0.5 * away, 0, 1).reshape(cell, fine, cell, fine).mean((1, 3))
            k += 1
    Image.fromarray((np.dstack((*low, letters)) * 255).astype("u1")).save(path)


# ---- Everything ----

def look_around(buildings):
    """Finds out for each wall how far the next building is, and for each bay up to which height a neighbor hides it."""
    shapes, tops, owner = [], [], []
    for b in buildings:
        for outline, _, top in b.steps:
            for part in outline.geoms:
                shapes.append(part)
                tops.append(top)
                owner.append(b.index)
    tree, tops, owner = STRtree(shapes), np.array(tops), np.array(owner)
    walls = [(b, w) for b in buildings for w in b.walls]
    # How far is the next building?
    far = np.array((0.6, 1.4, 2.4, 3.5, 5, 7, 10, 14))
    p = np.concatenate([w.at(w.length / 2, 0, far)[:, :2] for _, w in walls])
    who = np.repeat([b.index for b, _ in walls], len(far))
    hit, what = tree.query(points(p), predicate="intersects")
    blocked = np.zeros(len(p), bool)
    blocked[hit[(owner[what] != who[hit]) & (tops[what] > -50)]] = True
    blocked = blocked.reshape(-1, len(far))
    for (_, w), row in zip(walls, blocked):
        w.open = float(far[row.argmax()]) if row.any() else 20.0
    return walls, tree, tops, owner


def hide_behind_neighbors(walls, tree, tops, owner):
    p, who, start = [], [], [0]
    for b, w in walls:
        s = (np.arange(w.bays) + 0.5) * w.bay
        p.append(np.concatenate((w.at(s, 0, 0.3)[:, :2], w.at(s, 0, 1.0)[:, :2])))
        who.append(np.full(2 * w.bays, b.index))
        start.append(start[-1] + 2 * w.bays)
    p, who = np.concatenate(p), np.concatenate(who)
    high = np.full(len(p), -1e9)
    hit, what = tree.query(points(p), predicate="intersects")
    keep = owner[what] != who[hit]
    np.maximum.at(high, hit[keep], tops[what[keep]])
    for (_, w), a, b in zip(walls, start, start[1:]):
        w.hidden = high[a:b].reshape(2, -1).max(0)


def main():
    t = time.time()
    OUT.mkdir(parents=True, exist_ok=True)
    plan = base.load()
    by_building = {}
    for f in fronts.make_fronts(plan):
        by_building.setdefault(f["building"], []).append(f)
    buildings = [Building(i, b, by_building.get(i, [])) for i, b in enumerate(plan["buildings"])]
    print("shapes %.0f s" % (time.time() - t), flush=True)
    walls, tree, tops, owner = look_around(buildings)
    buildings.sort(key=lambda b: b.near)
    outlines = STRtree([b.b["shape"] for b in buildings])
    for k, b in enumerate(buildings):
        close = outlines.query(b.b["shape"].buffer(3))
        b.plan_floors([buildings[j].style for j in close if j < k])
    for b, w in walls:
        w.main = w.front is not None or (w.open > 6 and w.length > 1.2) or (b.height > 60 and w.open > 3)
        b.plan_cells(w)
    hide_behind_neighbors(walls, tree, tops, owner)
    print("walls", len(walls), "%.0f s" % (time.time() - t), flush=True)

    for old in OUT.glob("*.glb"):
        old.unlink()
    meshes, origins, solid = {}, {}, {}
    count = {}
    for b in buildings:
        detailed = b.near < NEAR
        c = b.b["shape"].centroid
        if detailed:
            name, origin = f"SM_Building_{b.index:04d}", (round(c.x), round(c.y))
        else:
            gx, gy = math.floor(c.x / BLOCK), math.floor(c.y / BLOCK)
            name, origin = f"SM_Block_{gx + 10:02d}_{gy + 10:02d}", ((gx + 0.5) * BLOCK, (gy + 0.5) * BLOCK)
        mesh = meshes.setdefault(name, Mesh())
        origins[name] = origin
        solid[name] = solid.get(name, False) or b.near < SOLID
        trim = None
        if detailed:
            gx, gy = math.floor(c.x / TRIM), math.floor(c.y / TRIM)
            name = f"SM_Trim_{gx + 10:02d}_{gy + 10:02d}"
            trim = (meshes.setdefault(name, Mesh()), ((gx + 0.5) * TRIM, (gy + 0.5) * TRIM))
            origins[name], solid[name] = trim[1], False
        for w in b.walls:
            # The wall goes up to the edge of the parapet
            if detailed and b.steps[w.step][0].area > 25 and b.parapet:
                high = max(z1 for *_, z1 in w.boxes)
                w.boxes = [(s0, s1, z0, z1 + b.parapet if z1 == high else z1) for s0, s1, z0, z1 in w.boxes]
            draw_wall(mesh, b, w, origin, trim)
        draw_core(mesh, b, origin)
        draw_roofs(mesh, b, origin, trim)
        if detailed:
            draw_edge_light(*trim, b)
        if b.height > 60:
            draw_crown(mesh, b, origin)
        count[b.style] = count.get(b.style, 0) + 1
    meshes["SM_Skyline"], origins["SM_Skyline"], solid["SM_Skyline"] = make_ring(plan["ground"]), (0, 0), False
    listing = []
    meshes = {name: mesh for name, mesh in meshes.items() if mesh.parts}
    for name, mesh in meshes.items():
        mesh.save(OUT / f"{name}.glb")
        listing.append({"name": name, "file": f"{name}.glb", "solid": solid[name], "rays": "Trim" not in name, "triangles": mesh.triangle_count()})
    (OUT / "meshes.json").write_text(json.dumps(listing, indent=0))
    make_grime(OUT / "grime.png")
    (OUT / "styles.json").write_text(json.dumps({"styles": [{k: v for k, v in s.items() if k != "colors"} for s in STYLES], "words": word_table()}))
    place = [{"mesh": f"/Game/City/Buildings/{m['name']}", "at": [[origins[m["name"]][0] * 100, origins[m["name"]][1] * 100, 0, 0, 1]], "collision": m["solid"], "shadow": m["rays"] and m["name"] != "SM_Skyline"} for m in listing]
    # Unreal turns this into place.json once all meshes are imported, so that the map never asks for missing ones.
    (OUT / "placement.json").write_text(json.dumps({"meshes": place, "lights": []}))
    total = {kind: sum(m["triangles"] for m in listing if kind in m["name"]) for kind in ("Building", "Block", "Trim", "Skyline")}
    print("meshes", len(listing), "triangles", total, "seen by rays", sum(m["triangles"] for m in listing if m["rays"]), "styles", count)
    print("size %.0f MB" % (sum(p.stat().st_size for p in OUT.glob("*.glb")) / 1e6), "%.0f s" % (time.time() - t))


if __name__ == "__main__":
    main()
