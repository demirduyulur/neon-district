"""The ground: roads with everything painted on them, curbs, sidewalks, islands and lots, as one closed surface.

    neon-assets/tools/venv/bin/python Tools/city/streets.py            (makes the .glb files and place.json, 2 minutes)
    Tools/unreal/streets.py inside Unreal imports them.                (4 minutes)

The plan is cut into faces that touch each other without gaps: asphalt, each painted stripe, each cover, curb, paving and so on.
Because paint is let into the road and doesn't lie on top of it, nothing can flicker or float, and wheels roll over it smoothly.
Every face takes its heights from the same function, so tiles fit together. Where neighbors differ in height, a wall closes the step.

uv    asphalt and lots: world meters, u = y and v = -x. Paving: the same, but turned so that u runs along the curb.
      Curbs, gutters and tactile strips: u in meters along them, v across. Paint and metal: 0 to 1 across the item.
ids   x: random number of the item or paving section, on tactile strips 0.25 for dots and 0.75 for bars. y: distance to the curb, 0 to 1 at 3 m.
tint  color, the fourth number is wear
"""
import json
import math
import random
import sys
from collections import defaultdict
from functools import lru_cache
from multiprocessing import Pool
from pathlib import Path

import numpy as np
import shapely
from mapbox_earcut import triangulate_float64
from PIL import Image, ImageDraw, ImageFont
from shapely import STRtree, contains_xy, prepare
from shapely.affinity import affine_transform
from shapely.geometry import LineString, MultiPolygon, Point, Polygon, box
from shapely.ops import linemerge, polygonize, unary_union
from skimage.measure import find_contours

import base
import graph
from mesh import Mesh

OUT = Path.home() / "UnrealProjects/neon-assets/build/streets"
FONT = Path.home() / "UnrealProjects/neon-assets/fonts/notosansjp_NotoSansJP[wght].ttf"
FINE, COARSE = 80, 160  # tile sizes inside and outside of the city
EDGE = 0.17  # width of a curb stone
ROUND = 0.03  # its rounded edge
GUTTER = 0.45  # concrete strip next to the curb
STRIP = 1.95  # from the curb to the middle of the tactile strip
DETAIL = 260  # iron parts have their full pattern and curbs a rounded edge up to this distance from the crossing

# Which material a kind of face has, and which surface it lies on. Later items win: a cover lies in the paint, paint lies on a patch.
KINDS = {"asphalt": ("M_Asphalt", "road"), "patch": ("M_Asphalt", "road"), "paint": ("M_Paint", "road"), "cover": ("M_Metal", "road"), "gutter": ("M_Curb", "road"), "plaza": ("M_Sidewalk", "road"),
         "round": ("M_Curb", "round"), "curb": ("M_Curb", "walk"), "paving": ("M_Sidewalk", "walk"), "tactile": ("M_Tactile", "walk"), "hatch": ("M_Metal", "walk"),
         "median": ("M_Lot", "walk"), "green": ("M_Lot", "walk"), "lot": ("M_Lot", "lot"), "under": ("M_Lot", "under")}
RANK = {"patch": 1, "paint": 2, "tactile": 3, "cover": 4, "hatch": 4}


class Item:
    """Something with its own shape on the ground. The frame gives places on it: from 0 to 1, or in meters if size is None."""

    def __init__(self, kind, shape, origin, along, size=None, tint=(1, 1, 1, 0.3), number=None):
        self.kind, self.shape = kind, shape
        self.origin, self.along, self.size = np.asarray(origin, "f8"), np.asarray(along, "f8"), size or (1.0, 1.0)
        self.tint, self.number = tint, number


def right_of(d):
    return np.array((-d[1], d[0]))


def bar(kind, at, along, width, length, tint=(1, 1, 1, 0.3), number=None):
    """A rectangle around the point at, length along the direction"""
    along = np.asarray(along, "f8")
    start = np.asarray(at, "f8") - right_of(along) * width / 2 - along * length / 2
    corners = [start, start + right_of(along) * width, start + right_of(along) * width + along * length, start + along * length]
    return Item(kind, Polygon(corners), start, along, (width, length), tint, number)


def stamp(kind, shape, at, along, tint, number=None):
    """A shape drawn with x to the right and y ahead, moved to a place on the ground"""
    r = right_of(along)
    placed = affine_transform(shape, (r[0], along[0], r[1], along[1], at[0], at[1]))
    left, near, right, far = shape.bounds
    return Item(kind, placed, np.asarray(at) + r * left + np.asarray(along) * near, along, (right - left, far - near), tint, number)


class Surface:
    """Heights. Everybody who puts something on the ground can use it."""

    def __init__(self, city):
        self.ground, self.lift = city.height, city.lift
        areas = city.areas
        self.road, self.walk = areas["road"], unary_union([areas["sidewalk"], areas["island"]])
        self.curbs = self.road.boundary.intersection(self.walk.buffer(0.01))

    def height(self, surface, x, y):
        z = self.ground(x, y)
        if surface == "road":
            # The gutter lies a little lower, so that water collects there
            d = shapely.distance(self.curbs, shapely.points(x, y))
            return z - 0.02 * np.clip(1 - d / GUTTER, 0, 1)
        if surface == "walk":
            return z + self.lift(x, y)
        if surface == "round":
            d = shapely.distance(self.curbs, shapely.points(x, y))
            return z + np.maximum(self.lift(x, y) - ROUND * 0.8 * np.clip(1 - d / ROUND, 0, 1), 0.0)
        # Lots meet sidewalks and roads at their height
        p = shapely.points(x, y)
        a, b = shapely.distance(self.road, p), shapely.distance(self.walk, p)
        return z + 0.03 + (base.CURB - 0.03) * a / np.maximum(a + b, 1e-3)


# ---- Curb lines ----

class Rails:
    """The curbs as long lines: places along them, their straight runs, and the corners between those."""

    def __init__(self, curbs, walk):
        merged = linemerge(curbs)
        self.lines = np.array([l for l in (merged.geoms if hasattr(merged, "geoms") else [merged]) if l.length > 0.3], dtype=object)
        self.tree = STRtree(self.lines)
        self.length, self.closed = shapely.length(self.lines), shapely.is_closed(self.lines)
        self.walk = walk
        self.runs, self.corners = [], []  # run: line, start, end, direction, side of the sidewalk. corner: place on the curb, direction into the sidewalk
        for i, line in enumerate(self.lines):
            self.find_runs(i, line)
        self.run_tree = STRtree([LineString((r[1], r[2])) for r in self.runs])

    def find_runs(self, i, line):
        simple = np.asarray(line.simplify(0.45).coords)
        runs = []
        for a, b in zip(simple, simple[1:]):
            length = float(np.hypot(*(b - a)))
            if length < 4.5:
                continue
            d = (b - a) / length
            m = Point((a + b) / 2)
            m = np.array(line.interpolate(line.project(m)).coords[0])
            side = next((k for k in (1, -1) if contains_xy(self.walk, *(m + right_of(d) * k * 0.3))), 0)
            if side == 0:
                continue
            runs.append((i, a, b, d, right_of(d) * side))
        for one, two in zip(runs, runs[1:] + runs[:1]):
            if two is one or (two is runs[0] and not self.closed[i]) or abs(graph.turn_angle(one[3], two[3])) < 1.5:
                continue
            s, t = line.project(Point(one[2])), line.project(Point(two[1]))
            if t < s - 0.01:
                t += self.length[i]
            if t - s > 30:
                continue
            at = np.array(line.interpolate(((s + t) / 2) % self.length[i]).coords[0])
            out = one[4] + two[4]
            if np.hypot(*out) > 0.2:
                self.corners.append((at, out / np.hypot(*out), one, two))
        self.runs += runs

    def cuts(self):
        """Short lines across the curbs every 3 m, and lines through the sidewalk at its corners"""
        result = []
        for line, length in zip(self.lines, self.length):
            n = max(1, round(length / 3.0))
            s = np.linspace(0, length, n + 1)
            p = shapely.get_coordinates(shapely.line_interpolate_point(line, s))
            a = shapely.get_coordinates(shapely.line_interpolate_point(line, np.maximum(s - 0.1, 0)))
            b = shapely.get_coordinates(shapely.line_interpolate_point(line, np.minimum(s + 0.1, length)))
            d = (b - a) / np.maximum(np.hypot(*(b - a).T), 1e-9)[:, None]
            across = np.column_stack((-d[:, 1], d[:, 0])) * (GUTTER + 0.01)
            result += list(shapely.linestrings(np.stack((p - across, p + across), 1)))
        for at, out, _, _ in self.corners:
            ray = LineString((at - out * 0.02, at + out * 14)).intersection(self.walk)
            for g in ray.geoms if hasattr(ray, "geoms") else [ray]:
                if g.geom_type == "LineString" and g.distance(Point(at)) < 0.05:
                    result.append(g)
        return result

    def along(self, faces, x, y, which):
        """uv for the points of faces next to a curb. which: the face of each point."""
        spots = np.array([f.representative_point().coords[0] for f in faces])
        middle = shapely.points(spots)
        near = np.zeros(len(faces), "i8")
        i, j = self.tree.query_nearest(middle, all_matches=False)
        near[i] = j
        start = shapely.line_locate_point(self.lines[near], middle)
        points = shapely.points(x, y)
        mine = self.lines[near[which]]
        u, v = shapely.line_locate_point(mine, points), shapely.distance(mine, points)
        length = self.length[near[which]]
        # Closed lines start again at 0. Large numbers get inaccurate, so whole stones are left out.
        u = np.where(u - start[which] > length / 2, u - length, np.where(start[which] - u > length / 2, u + length, u))
        return np.column_stack((u - np.floor(start[which] / 60) * 60, v))

    def direction(self, spots):
        """Which way the paving runs at these places: along the nearest straight curb"""
        i = self.run_tree.query_nearest(shapely.points(spots), all_matches=False)[1]
        d = np.array([r[3] for r in self.runs])[i]
        turn = np.radians(np.round(np.degrees(np.arctan2(d[:, 1], d[:, 0])) % 180 * 2) / 2)
        return np.column_stack((np.cos(turn), np.sin(turn))), i


# ---- Paint ----

WHITE, YELLOW = (0.86, 0.87, 0.85), (0.86, 0.50, 0.05)


def dashes(line, first, dash, gap, width, tint, kind="paint", number=None):
    """Items along a line: pieces of the length dash. gap 0 makes a solid line."""
    line, s = graph.along(line, 0.5)
    end, items, t = s[-1], [], first
    while t < end - 0.4:
        u = min(t + dash, end)
        a, b = (np.array([np.interp(v, s, line[:, k]) for k in (0, 1)]) for v in (t, u))
        length = float(np.hypot(*(b - a)))
        if length > 0.3:
            middle = np.array([np.interp((t + u) / 2, s, line[:, k]) for k in (0, 1)])
            if gap == 0 and np.hypot(*(middle - (a + b) / 2)) > 0.02:  # bends need shorter pieces to stay closed
                for p, q in ((a, middle), (middle, b)):
                    items.append(bar(kind, (p + q) / 2, (q - p) / np.hypot(*(q - p)), width, float(np.hypot(*(q - p))) + 0.02, tint, number))
            else:
                items.append(bar(kind, (a + b) / 2, (b - a) / length, width, length + (0.02 if gap == 0 else 0), tint, number))
        t = u + gap
    return items


def between(a, b):
    """The line in the middle between two lanes"""
    n = max(4, int(max(LineString(a).length, LineString(b).length)))
    s = np.linspace(0, 1, n)
    return sum(shapely.get_coordinates(shapely.line_interpolate_point(LineString(l), s, normalized=True)) for l in (a, b)) / 2


def beside(path, offset):
    """A line next to a lane. Positive offsets lie on the left."""
    line, _ = graph.along(path, 1.0)
    return line + graph.left_of(graph.directions(line)) * offset


def zebra(quad, dice, worn):
    """Stripes across the walking direction, from curb to curb"""
    a, b = (quad[0] + quad[3]) / 2, (quad[1] + quad[2]) / 2
    way = (b - a) / np.hypot(*(b - a))
    side = np.array((way[1], -way[0]))
    shape = Polygon(quad)
    low = min((p - a) @ way for p in quad)
    high = max((p - a) @ way for p in quad)
    depth = float(np.mean([abs((p - a) @ side) for p in quad])) * 2
    count = max(2, int((high - low - 0.5) / 0.9))
    start = (low + high - (count * 0.9 - 0.45)) / 2
    items = []
    for k in range(count):
        item = bar("paint", a + way * (start + 0.9 * k + 0.225), side, 0.45, depth, (*WHITE, dice.uniform(0.0, worn)))
        item.shape = item.shape.intersection(shape.buffer(0.01))
        if item.shape.area > 0.2 and item.shape.geom_type == "Polygon":
            items.append(item)
    return items


@lru_cache(None)
def letters(text, width, length, gap=0.16):
    """Road letters next to each other, each stretched to fill its cell, so that they look right from a low seat."""
    font = ImageFont.truetype(str(FONT), 160)
    font.set_variation_by_axes([720])
    result = []
    for k, char in enumerate(text):
        picture = Image.new("L", (240, 260))
        ImageDraw.Draw(picture).text((40, 10), char, font=font, fill=255)
        rings = sorted((Polygon(r[:, ::-1]) for r in find_contours(np.asarray(picture, "f8"), 127) if len(r) > 8), key=lambda r: -r.area)
        shape = Polygon()
        for ring in rings:  # a ring inside another one is a hole
            shape = shape.symmetric_difference(ring.buffer(0))
        shape = shape.simplify(0.8)
        x0, y0, x1, y1 = shape.bounds
        left = (k - len(text) / 2) * (width + gap) + gap / 2
        result.append(affine_transform(shape, (width / (x1 - x0), 0, 0, -length / (y1 - y0), left - x0 * width / (x1 - x0), y1 * length / (y1 - y0))))
    return unary_union(result)


@lru_cache(None)
def arrow(sides):
    """An arrow of 5 m that shows where a lane goes: any of ahead, left, right"""
    parts = []
    if "ahead" in sides:
        parts.append(Polygon(((-0.075, 0), (0.075, 0), (0.075, 3.5), (0.34, 3.2), (0, 5.0), (-0.34, 3.2), (-0.075, 3.5))))
    for name, k in (("right", 1), ("left", -1)):
        if name in sides:
            parts.append(Polygon([(x * k, y) for x, y in ((-0.075, 0), (0.075, 0), (0.075, 2.0), (0.52, 2.75), (0.52, 2.2), (1.12, 3.3), (0.52, 4.2), (0.52, 3.35), (-0.075, 2.45))]).buffer(0))
    return unary_union(parts)


DIAMOND = Polygon(((0, 0), (0.75, 2.5), (0, 5), (-0.75, 2.5))).difference(Polygon(((0, 0.95), (0.47, 2.5), (0, 4.05), (-0.47, 2.5))))


def paint(city):
    """Everything painted on the roads"""
    dice = random.Random(7)
    wear = lambda low=0.02, high=0.25: dice.uniform(low, high)
    items = []
    for c in city.crosswalks:
        items += zebra(c["quad"], dice, 0.1 if c["group"] == getattr(city, "scramble", None) else 0.24)
    turns = defaultdict(list)  # lanes that go straight on, over places where the road only bends or gets narrower
    for l in city.lanes:
        if l["kind"] == "turn" and l["side"] == "ahead" and city.kind[l["node"]] == "join":
            turns[l["source"]].append(l)

    def middle_line(path, s, total):
        """The line between the two directions, drawn once"""
        line = beside(path, -s.wide / 2)
        if total >= 4:
            return dashes(line, 0.0, 5.0, 0.0, 0.2, (*WHITE, wear(0.0, 0.15)))
        if s.width > 8.2:
            return dashes(line, 0.0, 5.0, 0.0, 0.15, (*YELLOW, wear(0.0, 0.2)))
        return dashes(line, 1.0, 3.0, 3.0, 0.15, (*WHITE, wear(0.1, 0.3)))

    for s in city.streets:
        if not hasattr(s, "made") or not (s.made[1] or s.made[-1]):
            continue
        total = s.lanes[1] + s.lanes[-1]
        for way in (1, -1):
            row = s.made[way]
            if not row:
                continue
            both = bool(s.lanes[1] and s.lanes[-1])
            ahead = [turns.get(l["id"], []) for l in row]
            for k, (a, b) in enumerate(zip(row, row[1:])):  # between lanes of the same direction
                items += dashes(between(a["path"], b["path"]), 2.0, 5.0, 5.0, 0.15, (*WHITE, wear(0.02, 0.2)))
                for t in ahead[k]:
                    u = next((u for u in ahead[k + 1] if city.lanes[t["target"]]["right"] == u["target"]), None)
                    if u:
                        items += dashes(between(t["path"], u["path"]), 1.0, 5.0, 4.0, 0.15, (*WHITE, wear(0.02, 0.2)))
            if both and (way == 1 or not s.made[1]):
                items += middle_line(row[-1]["path"], s, total)
                for t in ahead[-1]:
                    to = city.lanes[t["target"]]
                    if to["right"] < 0 and to["street"].lanes[1] and to["street"].lanes[-1]:
                        items += middle_line(t["path"], s, total)
            elif both:  # where the road only goes on, the other direction draws the rest
                pass
            # The edge of the road, on both sides if everybody drives the same way
            for lane, side, more in [(row[0], 1, ahead[0])] + ([] if both else [(row[-1], -1, ahead[-1])]):
                for l in [lane, *(t for t in more if city.lanes[t["target"]]["left" if side == 1 else "right"] < 0)]:
                    items += dashes(beside(l["path"], side * (s.wide / 2 + 0.1)), 0.0, 5.0, 0.0, 0.15, (*WHITE, wear(0.05, 0.25)))
        for arm in s.arms:
            items += markings_before(city, s, arm, dice)
    for at, yaw, wide in city.parking:  # bays along the larger streets
        if wide:
            d = np.array((math.cos(math.radians(yaw)), math.sin(math.radians(yaw))))
            left = graph.left_of(d)
            tint = (*WHITE, wear(0.05, 0.3))
            items.append(bar("paint", at - left * 1.06, d, 0.12, 5.9, tint))
            items += [bar("paint", at + d * k * 2.95 - left * 0.1, left, 0.12, 1.9, tint) for k in (1, -1)]
    return items


def markings_before(city, s, arm, dice):
    """Stop line, arrows, letters and numbers at the end of a street"""
    lanes = city.arriving(arm)
    kind = city.kind[s.a if arm.end == 0 else s.b]
    if not lanes or kind in ("join", "end") or arm.crosswalk is None and kind != "small":
        return []
    items = []
    paths = [np.asarray(l["path"]) for l in lanes]
    ends = [(p[-1], graph.directions(p[-3:])[-1]) for p in paths]
    a, d = np.mean([e[0] for e in ends], 0), np.mean([e[1] for e in ends], 0)
    d /= np.hypot(*d)
    items.append(bar("paint", a - d * 0.1, (-d[1], d[0]), 0.4, len(lanes) * s.wide - 0.25, (*WHITE, dice.uniform(0.0, 0.12))))
    for lane, path in zip(lanes, paths):
        length = LineString(path).length

        def put(shape, back, color, wear):
            """back: meters from the stop line to the near end of the shape"""
            if back > length - 4:
                return
            line = LineString(path)
            at, on = (np.array(line.interpolate(length - v).coords[0]) for v in (back, back - 3))
            items.append(stamp("paint", shape, at, (on - at) / np.hypot(*(on - at)), (*color, wear)))

        if kind in ("signal", "scramble") and s.width > 7.4:
            sides = frozenset(city.lanes[n]["side"] for n in lane["next"] if city.lanes[n]["kind"] == "turn")
            if sides:
                put(arrow(sides), 9.0, WHITE, dice.uniform(0.0, 0.18))
                put(arrow(sides), 34.0, WHITE, dice.uniform(0.0, 0.2))
            if lane["index"] == len(lanes) - 1 or len(lanes) > 2:
                put(letters("50" if len(lanes) > 2 else "40", 0.62, 4.4), 56.0, YELLOW, dice.uniform(0.0, 0.2))
        elif kind == "small" and lane["signal"] < 0 and s.width < 8.4 and dice.random() < 0.7:
            put(letters("止まれ", 0.62, 2.0, 0.12), 3.0, WHITE, dice.uniform(0.0, 0.2))
            if dice.random() < 0.4:
                put(letters("30", 0.55, 3.4), 16.0, WHITE, dice.uniform(0.05, 0.3))
    if kind == "small" and lanes[0]["signal"] < 0 and arm.crosswalk is not None and s.width >= 6.5:
        for lane, path in zip(lanes, paths):
            line = LineString(path)
            for back in (24.0, 38.0):
                if back < line.length - 6:
                    at, on = (np.array(line.interpolate(line.length - v).coords[0]) for v in (back, back - 3))
                    items.append(stamp("paint", DIAMOND, at, (on - at) / np.hypot(*(on - at)), (*WHITE, dice.uniform(0.0, 0.25))))
    return items


# ---- Iron ----

IRON, WORN, DARK = (0.17, 0.165, 0.16, 0.75), (0.46, 0.45, 0.43, 0.25), (0.02, 0.02, 0.02, 1.0)


def disc(r, n=20):
    return Polygon([(r * math.cos(2 * math.pi * k / n), r * math.sin(2 * math.pi * k / n)) for k in range(n)])


@lru_cache(None)
def cover_shapes(design):
    """A manhole cover of 66 cm: [(shape, tint)], each inside of the ones before. Raised parts are polished by tires."""
    frame = disc(0.355, 24)
    plate = disc(0.305, 24)
    parts = [(frame, WORN), (disc(0.318, 24), DARK), (plate, IRON)]
    if design == 0:  # studs
        for i in range(-4, 5):
            for j in range(-4, 5):
                x, y = (i + (j % 2) / 2) * 0.066, j * 0.057
                if math.hypot(x, y) < 0.255:
                    parts.append((box(x - 0.019, y - 0.019, x + 0.019, y + 0.019), WORN))
    elif design == 1:  # bars in rings
        for ring, count in ((0.25, 18), (0.175, 12), (0.1, 6)):
            for k in range(count):
                a0, a1 = (2 * math.pi * (k + v) / count for v in (0.14, 0.86))
                parts.append((Polygon([(r * math.cos(a), r * math.sin(a)) for r, a in ((ring - 0.022, a0), (ring + 0.022, a0), (ring + 0.022, (a0 + a1) / 2), (ring + 0.022, a1), (ring - 0.022, a1))]), WORN))
        parts.append((disc(0.05, 10), WORN))
    else:  # raindrops around a sun, the picture of the district
        parts.append((disc(0.066, 12), WORN))
        drop = Polygon([(0.05 * math.sin(t) * (0.5 - 0.5 * math.cos(t)) ** 0.6, 0.07 * math.cos(t)) for t in np.linspace(0, 2 * math.pi, 13)[:-1]])
        for k in range(8):
            turn = 2 * math.pi * k / 8
            c, s = math.cos(turn), math.sin(turn)
            for reach, scale in ((0.125, 0.75), (0.222, 1.05)):
                angle = turn + (math.pi / 8 if scale > 1 else 0)
                c, s = math.cos(angle), math.sin(angle)
                parts.append((affine_transform(drop, (c * scale, -s * scale, s * scale, c * scale, -s * reach, c * reach)).buffer(0), WORN))
    return parts


GRATE = [(box(-0.20, -0.30, 0.20, 0.30), IRON), (box(-0.165, -0.265, 0.165, 0.265), DARK)] + [(box(-0.165, y - 0.013, 0.165, y + 0.013), WORN) for y in np.arange(-0.212, 0.22, 0.053)]
HATCH = [(box(-0.32, -0.32, 0.32, 0.32), WORN), (box(-0.295, -0.295, 0.295, 0.295), DARK), (box(-0.285, -0.285, 0.285, 0.285), IRON), (box(-0.05, 0.19, 0.05, 0.215), WORN), (box(-0.05, -0.215, 0.05, -0.19), WORN)]


def iron(city, rails, surface):
    """Manhole covers in the lanes, drains in the gutters, hatches in the sidewalks"""
    dice = random.Random(23)
    items = []
    mouths = unary_union([Polygon(c["quad"]).buffer(1.2) for c in city.crosswalks])
    solid = city.areas["road"].buffer(-0.55)
    paths = city.areas["sidewalk"].buffer(-0.5)
    for shape in (mouths, solid, paths):
        prepare(shape)
    for lane in city.lanes:
        if lane["kind"] != "lane":
            continue
        line, _ = graph.along(lane["path"], 1.0)
        d = graph.directions(line)
        k = dice.randint(4, 34)
        while k < len(line) - 3:
            at = line[k] + graph.left_of(d[k]) * dice.uniform(-0.7, 0.7)
            if contains_xy(solid, *at) and not contains_xy(mouths, *at):
                design = dice.choice((0, 0, 1, 2, 2))
                scale = dice.choice((1.0, 1.0, 1.0, 0.62))
                parts = cover_shapes(design) if np.hypot(*at) < DETAIL else cover_shapes(design)[:3]
                items += [stamp("cover", affine_transform(shape, (scale, 0, 0, scale, 0, 0)), at, d[k], tint) for shape, tint in parts]
            k += dice.randint(28, 75)
    for line, length in zip(rails.lines, rails.length):
        s = dice.uniform(3, 20)
        while s < length - 2:
            a, b = (np.array(line.interpolate(v).coords[0]) for v in (s - 0.3, s + 0.3))
            d = (b - a) / max(np.hypot(*(b - a)), 1e-9)
            n = next((right_of(d) * k for k in (1, -1) if contains_xy(surface.road, *((a + b) / 2 + right_of(d) * k * 0.4)) and contains_xy(surface.road, *((a + b) / 2 + right_of(d) * k * 1.5))), None)
            at = (a + b) / 2
            if n is not None and np.hypot(*(b - a)) > 0.59 and not contains_xy(mouths, *(at + n * 0.3)):
                items += [stamp("cover", shape, at + n * 0.235, d, tint) for shape, tint in (GRATE if np.hypot(*at) < DETAIL else GRATE[:2])]
                s += dice.uniform(17, 27)
            else:
                s += 2.5
    for i, a, b, d, out in rails.runs:
        length = float(np.hypot(*(b - a)))
        s = dice.uniform(2, 30)
        while s < length - 2:
            at = a + d * s + out * dice.choice((1.05, 1.2, 3.0, 3.6))
            if contains_xy(paths, *at):
                size = dice.choice(((1, 1), (1, 1), (1.5, 1), (0.62, 0.62)))
                tone = dice.uniform(0.7, 1.3)
                items += [stamp("hatch", affine_transform(shape, (size[0], 0, 0, size[1], 0, 0)), at, d, tuple(min(1.0, v * tone) for v in tint[:3]) + (tint[3],)) for shape, tint in (HATCH if np.hypot(*at) < DETAIL else HATCH[:3])]
            s += dice.uniform(14, 48)
    return items


# ---- Strips for blind people ----

def tactile(city, rails, surface):
    """Yellow bars that lead along the sidewalks, and dots where the way turns or a crosswalk begins"""
    items = []
    walk = city.areas["sidewalk"]
    good = walk.buffer(-0.72)
    prepare(walk)
    tint = (1.0, 1.0, 1.0, 0.35)
    strips = []
    corner = {}
    for at, out, one, two in rails.corners:  # where the strips of two sides meet
        p, q = one[1] + one[4] * STRIP, two[1] + two[4] * STRIP
        cross = one[3][0] * two[3][1] - one[3][1] * two[3][0]
        if abs(cross) < 0.03 or one[4] @ right_of(one[3]) * (two[4] @ right_of(two[3])) < 0:
            continue
        t = ((q - p)[0] * two[3][1] - (q - p)[1] * two[3][0]) / cross
        meet = p + one[3] * t
        if np.hypot(*(meet - at)) < 9 and contains_xy(good, *meet):
            corner[id(one), 1] = corner[id(two), 0] = meet
            if abs(graph.turn_angle(one[3], two[3])) > 12:
                items.append(bar("tactile", meet, one[3], 0.6, 0.6, tint, 0.25))
    for run in rails.runs:
        _, a, b, d, out = run
        a, b = corner.get((id(run), 0), a + out * STRIP), corner.get((id(run), 1), b + out * STRIP)
        if (b - a) @ d < 3:
            continue
        line = LineString((a, b)).intersection(good)
        for g in line.geoms if hasattr(line, "geoms") else [line]:
            if g.geom_type == "LineString" and g.length > 6 and shapely.distance(surface.road, g) > STRIP - 0.35:
                strips.append(g)
    for c in city.crosswalks:
        q = c["quad"]
        for a, b, inward in ((q[0], q[3], q[1] - q[0]), (q[1], q[2], q[0] - q[1])):
            width = float(np.hypot(*(b - a)))
            d = (b - a) / width
            out = right_of(d)
            if out @ inward > 0:
                out = -out
            size = max(0.6, math.floor((min(width, 5.0) - 0.5) / 0.3) * 0.3)
            m = (a + b) / 2 + out * 0.6
            block = bar("tactile", m, d, 0.6, size, tint, 0.25)
            if not walk.contains(block.shape.buffer(-0.05)):
                continue
            items.append(block)
            # A short piece leads from the strip to the crosswalk
            ray = LineString((m + out * 0.3, m + out * 4.5))
            hits = [ray.project(ray.intersection(s)) for s in strips if ray.intersects(s)]
            if hits and min(hits) > 0.3:
                length = min(hits) - 0.15
                items.append(bar("tactile", m + out * (0.3 + length / 2), out, 0.3, length, tint, 0.75))
                items.append(bar("tactile", m + out * (0.3 + min(hits)), out, 0.6, 0.6, tint, 0.25))
    for g in strips:
        a, b = (np.array(p) for p in g.coords)
        d = (b - a) / g.length
        for t in np.arange(0, g.length - 0.3, 2.4):
            length = min(2.4, g.length - t)
            items.append(bar("tactile", a + d * (t + length / 2), d, 0.3, length, tint, 0.75))
    for i in items:  # tiles of 30 cm need meters, with u along the bars
        i.size = (1.0, 1.0)
    return items


# ---- Repairs ----

def patches(city):
    """Places where the road was opened and closed again, framed with tar"""
    dice = random.Random(41)
    items = []
    road = city.areas["road"].buffer(-0.5)
    prepare(road)
    for lane in city.lanes:
        length = LineString(lane["path"]).length
        if lane["kind"] != "lane" or dice.random() > 0.014 * length:
            continue
        line, _ = graph.along(lane["path"], 1.0)
        k = dice.randint(1, len(line) - 2)
        d = graph.directions(line)[k]
        at = line[k] + graph.left_of(d) * dice.uniform(-0.8, 0.8)
        if dice.random() < 0.3:  # a trench from curb to curb
            left, right = graph.road_width(city.areas["road"], line[k], d, 20)
            at, width, reach = line[k] + graph.left_of(d) * (left - right) / 2, left + right - 1.0, dice.uniform(0.6, 1.1)
        else:
            width, reach = dice.uniform(0.8, 2.2), dice.uniform(1.2, 6.0)
        if width < 0.5:
            continue
        outer = bar("patch", at, d, width, reach, (0.10, 0.10, 0.10, 0.0))
        if not road.covers(outer.shape):
            continue
        tone = dice.choice((0.55, 0.62, 0.7, 1.35))
        items += [outer, bar("patch", at, d, width - 0.05, reach - 0.05, (tone, tone, tone * 1.02, 0.2))]
    return items


# ---- Tiles ----

def tiles():
    result = []
    for x in range(-480, 480, FINE):
        for y in range(-480, 480, FINE):
            result.append((x, y, FINE))
    for x in range(-640, 640, COARSE):
        for y in range(-640, 640, COARSE):
            if not (-480 <= x < 480 and -480 <= y < 480):
                result.append((x, y, COARSE))
    return result


class Builder:
    def __init__(self):
        self.city = city = graph.build()
        self.surface = surface = Surface(city)
        areas = city.areas
        road, walk, island = areas["road"], areas["sidewalk"], areas["island"]
        everything = box(-base.HALF, -base.HALF, base.HALF, base.HALF)
        raised = surface.walk
        prepare(raised)
        self.rails = Rails(surface.curbs, raised)
        near = road.buffer(EDGE, quad_segs=3)
        self.areas = {
            "round": raised.intersection(road.buffer(ROUND, quad_segs=2)),
            "curb": raised.intersection(near),
            "gutter": road.intersection(raised.buffer(GUTTER, quad_segs=3)).difference(unary_union([Polygon(c["quad"]).buffer(0.3) for c in city.crosswalks])),
        }
        wide = [g for g in island.geoms if not g.buffer(-1.4).is_empty]
        self.areas["green"] = unary_union(wide)
        self.areas["median"] = island
        self.areas["paving"] = walk
        self.areas["plaza"] = road.intersection(graph.PEDESTRIAN)
        self.areas["asphalt"] = road
        streets = unary_union([road, walk, island]).buffer(0.3)
        self.areas["under"] = unary_union([b["shape"].buffer(-0.4, join_style="mitre") for b in city.plan["buildings"]]).difference(streets)
        self.areas["lot"] = everything.difference(unary_union([road, walk, island]))
        self.low = [(b["shape"], b["low"]) for b in city.plan["buildings"]]
        self.low_tree = STRtree([s for s, _ in self.low])
        self.inner = raised.buffer(-ROUND * 0.98)
        # Lines without a meaning of their own: they place points where heights or wetness change, or where the paving turns
        rings = []
        surface.lift(0.0, 0.0)
        for m in city.mouths:
            rings += [m.buffer(r, quad_segs=3).boundary for r in (0.4, 0.9, 1.4, 1.9)]
        inner = box(-480, -480, 480, 480)
        self.sections()
        guides = [unary_union(rings).intersection(walk), road.intersection(inner).buffer(-3.0, quad_segs=2).boundary]
        self.guides = [g for part in guides for g in (part.geoms if hasattr(part, "geoms") else [part])] + self.section_cuts + self.rails.cuts()
        self.guide_tree = STRtree(self.guides)
        self.items = patches(city) + paint(city) + tactile(city, self.rails, surface) + iron(city, self.rails, surface)
        for i in self.items:
            prepare(i.shape)
        self.item_tree = STRtree([i.shape for i in self.items])
        for shape in self.areas.values():
            prepare(shape)

    def sections(self):
        """Roads are paved in sections: one per junction, and pieces of about 45 m between them. The number of a section decides what its asphalt looks like."""
        dice = random.Random(5)
        self.section_cuts, lines, self.section_number = [], [], []
        number = {}

        def pick():
            """The asphalt of M_Asphalt has a closed trench at trench +- wide for some numbers. It must end before 3 m, where the distance to the curb isn't counted any more."""
            while True:
                x = dice.random()
                trench, wide = 1.7 + (x * 13.7) % 1 * 2.0, 0.35 + 0.35 * ((x * 5.3) % 1)
                if (x * 7.31) % 1 < 0.42 or trench + wide < 2.8 and trench - wide > 0.6:
                    return x

        for s in self.city.streets:
            line = np.asarray(s.line)
            if len(line) < 3:
                continue
            a, b = (arm.stop + 1.0 for arm in s.arms) if hasattr(s, "arms") else (2.0, 2.0)
            a, b = int(round(a)), len(line) - 1 - int(round(b))
            if b - a < 6:
                a, b = 0, len(line) - 1
            stops = [int(round(v)) for v in np.linspace(a, b, max(1, round((b - a) / 45)) + 1)]
            for k in stops:
                d = graph.directions(line[max(0, k - 2):k + 3])[min(k, 2)]
                left, right = graph.road_width(self.city.areas["road"], line[k], d, 30)
                self.section_cuts.append(LineString((line[k] + graph.left_of(d) * (left + 0.01), line[k] - graph.left_of(d) * (right + 0.01))))
            for i, j, key in [(0, a, s.a), (b, len(line) - 1, s.b)] + [(i, j, None) for i, j in zip(stops, stops[1:])]:
                if j > i:
                    lines.append(LineString(line[i:j + 1]))
                    self.section_number.append(number.setdefault(key, pick()) if key is not None else pick())
        self.section_number = np.array(self.section_number)
        self.section_tree = STRtree(lines)

    def make(self, tile):
        x0, y0, size = tile
        fine = size == FINE
        rect = (x0, y0, x0 + size, y0 + size)
        square = box(*rect)
        order = ["round", "curb", "gutter", "green", "median", "paving", "plaza", "asphalt", "under", "lot"] if fine else ["curb", "median", "paving", "asphalt", "under", "lot"]
        if math.hypot(x0 + size / 2, y0 + size / 2) > DETAIL + size:
            order = [k for k in order if k != "round"]
        parts = {k: base.only_areas(shapely.clip_by_rect(self.areas[k], *rect)) for k in order}
        # The frame has points every 4 m on both sides of a border. The grid inside makes the triangles small enough to follow the ground.
        step, cell = np.arange(0, size + 1, 4.0), 4.0 if fine else 8.0
        frame = [LineString([(x0 + s, y) for s in step]) for y in (y0, y0 + size)] + [LineString([(x, y0 + s) for s in step]) for x in (x0, x0 + size)]
        grid = [LineString(((x0 + s, y0), (x0 + s, y0 + size))) for s in np.arange(cell, size, cell)] + [LineString(((x0, y0 + s), (x0 + size, y0 + s))) for s in np.arange(cell, size, cell)]
        grid = unary_union(grid).difference(parts["under"])  # nobody sees the ground below houses
        lines = [p.boundary for p in parts.values() if not p.is_empty] + frame + [grid]
        items = []
        if fine:
            lines += [shapely.clip_by_rect(self.guides[i], *rect) for i in self.guide_tree.query(square)]
            items = [self.items[i] for i in sorted(self.item_tree.query(square, predicate="intersects"))]
            for i in items:
                lines.append(i.shape.boundary.intersection(square).intersection(self.surface.road if KINDS[i.kind][1] == "road" else self.surface.walk))
        net = shapely.union_all([g for g in lines if not g.is_empty], grid_size=0.002)
        net = shapely.segmentize(net, 4.0)
        faces = [f for f in polygonize(net) if f.area > 1e-5]
        spots = np.array([f.representative_point().coords[0] for f in faces])
        kind = np.full(len(faces), "lot", dtype=object)
        found = np.zeros(len(faces), bool)
        owner = np.full(len(faces), -1)
        for k in order:
            hit = ~found & contains_xy(parts[k], spots[:, 0], spots[:, 1])
            kind[hit] = k
            found |= hit
        if items:
            hits = np.array(STRtree([i.shape for i in items]).query(shapely.points(spots), predicate="within")).T
            for f, i in sorted(hits.tolist(), key=lambda h: (RANK[items[h[1]].kind], h[1])):
                road = KINDS[items[i].kind][1] == "road"
                if kind[f] in (("asphalt", "gutter", "plaza") if road else ("paving",)):
                    owner[f] = i
        return self.mesh(tile, faces, spots, kind, owner, items)

    def mesh(self, tile, faces, spots, kind, owner, items):
        made = Mesh()
        size = tile[2]
        edges = {}  # edge -> [(surface, ends, direction into the face)]
        groups = defaultdict(list)
        for n in range(len(faces)):
            groups[items[owner[n]].kind if owner[n] >= 0 else kind[n]].append(n)
        frames = {"origin": np.array([i.origin for i in items]).reshape(-1, 2), "along": np.array([i.along for i in items]).reshape(-1, 2), "size": np.array([i.size for i in items]).reshape(-1, 2),
                  "tint": np.array([i.tint for i in items]).reshape(-1, 4)}
        for k, members in groups.items():
            material, surface = KINDS[k]
            points, triangles, which = [], [], []
            count = 0
            for m, n in enumerate(members):
                p, t = fill(faces[n])
                if not len(t):
                    continue
                points.append(p)
                triangles.append(t + count)
                which.append(np.full(len(p), m))
                count += len(p)
                for ring in [faces[n].exterior, *faces[n].interiors]:
                    c = np.asarray(ring.coords)
                    if surface != "under":
                        keys = np.rint(c * 1000).astype("i8")
                        for a, b, p0, p1 in zip(keys, keys[1:], c, c[1:]):
                            a, b = tuple(a), tuple(b)
                            edges.setdefault((min(a, b), max(a, b)), []).append((surface, p0, p1, faces[n]))
            if not count:
                continue
            p = np.concatenate(points)
            t = np.concatenate(triangles)
            which = np.concatenate(which)
            members = np.array(members)
            x, y = p[:, 0], p[:, 1]
            z = self.under(x, y) if surface == "under" else self.surface.height(surface, x, y)
            normals = self.normals(surface, x, y)
            curb = np.clip(shapely.distance(self.surface.curbs, shapely.points(x, y)) / 3.0, 0, 1)
            number = np.full(len(members), 0.5)
            uv = np.column_stack((y, -x))
            tint = np.tile((1.0, 1.0, 1.0, 0.0), (len(p), 1))
            if k in RANK:
                mine = owner[members]
                number = np.array([items[i].number if items[i].number is not None else (i * 0.61803398875) % 1 for i in mine])
                o = mine[which]
                d = p - frames["origin"][o]
                along, wide = frames["along"][o], frames["size"][o]
                ahead = np.einsum("ij,ij->i", d, along)
                right = d[:, 1] * along[:, 0] - d[:, 0] * along[:, 1]
                uv = np.column_stack((ahead, right)) if k == "tactile" else np.column_stack((right / wide[:, 0], ahead / wide[:, 1]))
                tint = frames["tint"][o]
                if k == "patch":
                    uv = np.column_stack((y, -x))
            elif k in ("round", "curb", "gutter"):
                uv = self.rails.along([faces[n] for n in members], x, y, which)
                if k == "gutter":
                    uv[:, 1] += 0.4
                    tint[:] = (0.92, 0.92, 0.90, 0.35)
            elif k in ("paving", "plaza"):
                d, side = self.rails.direction(spots[members])
                d = d[which]
                uv = np.column_stack((x * d[:, 0] + y * d[:, 1], y * d[:, 0] - x * d[:, 1]))
                number = (side * 0.61803398875) % 1
                if k == "plaza":
                    tint[:] = (0.86, 0.72, 0.62, 0.25)
            elif k == "asphalt":
                number = self.section_number[self.section_tree.query_nearest(shapely.points(spots[members]), all_matches=False)[1]]
            elif k == "green":
                tint[:] = (0.30, 0.21, 0.14, 0.7)
            elif k == "median":
                tint[:] = (1.1, 1.1, 1.08, 0.5)
            # x north, y east: counterclockwise from above in a map view means clockwise in (x, y)
            a, b, c = p[t[:, 0]], p[t[:, 1]], p[t[:, 2]]
            turn = (b[:, 0] - a[:, 0]) * (c[:, 1] - a[:, 1]) - (b[:, 1] - a[:, 1]) * (c[:, 0] - a[:, 0])
            t[turn > 0] = t[turn > 0][:, (0, 2, 1)]
            made.add(material, np.column_stack((x, y, z)), normals, uv, t, np.column_stack((number[which], curb)), tint)
        self.walls(made, edges, tile)
        return made

    def under(self, x, y):
        """Below buildings the ground stays under every floor"""
        i = self.low_tree.query_nearest(shapely.points(x, y), all_matches=False)
        z = np.empty(len(x))
        z[i[0]] = np.array([l for _, l in self.low])[i[1]] - 0.5
        return z

    def normals(self, surface, x, y):
        if surface == "under":
            return np.tile((0.0, 0.0, 1.0), (len(x), 1))
        e = 0.35
        f = lambda a, b: self.city.height(a, b) + (self.surface.lift(a, b) if surface in ("walk", "round") else 0)
        n = np.column_stack(((f(x - e, y) - f(x + e, y)) / (2 * e), (f(x, y - e) - f(x, y + e)) / (2 * e), np.ones(len(x))))
        if surface == "round":
            # The outer edge of the curb leans to the road
            ends = shapely.get_coordinates(shapely.shortest_line(shapely.points(x, y), self.inner)).reshape(-1, 2, 2)
            n[:, :2] += (ends[:, 0] - ends[:, 1]) / ROUND * 0.8
        return n / np.linalg.norm(n, axis=1)[:, None]

    def walls(self, made, edges, tile):
        """Closes steps between neighbors, and the edge of the map"""
        rows = [s for s in edges.values() if len(s) == 2 and s[0][0] != s[1][0] and {s[0][0], s[1][0]} != {"round", "walk"}]
        if rows:
            heights = {}
            for k in {s[0] for r in rows for s in r}:
                p = np.array([q for r in rows for s in r if s[0] == k for q in (s[1], s[2])])
                heights[k] = dict(zip(map(tuple, p), self.surface.height(k, p[:, 0], p[:, 1])))
            rank = {"road": 0, "lot": 1, "round": 2, "walk": 3}
            points, normals, places, sizes, triangles = [], [], [], [], []
            for one, two in rows:
                if rank[one[0]] > rank[two[0]]:
                    one, two = two, one  # two is the higher kind
                a, b = two[1], two[2]
                za, zb = heights[two[0]][tuple(a)], heights[two[0]][tuple(b)]
                la, lb = heights[one[0]].get(tuple(a)), heights[one[0]].get(tuple(b))
                if la is None or lb is None or max(abs(za - la), abs(zb - lb)) < 0.004:
                    continue
                out = -spot_side(two[3], a, b)  # away from the higher face
                if za + zb < la + lb:
                    za, zb, la, lb, out = la, lb, za, zb, -out
                n = len(points)
                points += [(*a, la - 0.02), (*b, lb - 0.02), (*b, zb), (*a, za)]
                tilt = np.array((*(out * 0.92), 0.38)) if two[0] == "round" else np.array((*out, 0.0))
                normals += [(*out, 0.0), (*out, 0.0), tilt, tilt]
                places.append(LineString((a, b)))
                sizes += [za - la, zb - lb, 0, 0]
                # Turn the quad so that it faces out
                cross = np.cross(np.array(points[n + 2]) - points[n], np.array(points[n + 1]) - points[n])
                flip = cross[:2] @ out < 0
                triangles += [(n, n + 2, n + 1), (n, n + 3, n + 2)] if flip else [(n, n + 1, n + 2), (n, n + 2, n + 3)]
            if points:
                p = np.array(points)
                uv = self.rails.along(places, p[:, 0], p[:, 1], np.repeat(np.arange(len(places)), 4))
                uv[:, 1] = sizes
                made.add("M_Curb", points, normals, uv, triangles, (0.5, 0), (1, 1, 1, 0.1))
        x0, y0, size = tile
        for x, y, out in ((-640, None, (-1, 0)), (640, None, (1, 0)), (None, -640, (0, -1)), (None, 640, (0, 1))):
            if (x is not None and x in (x0, x0 + size)) or (y is not None and y in (y0, y0 + size)):
                s = np.arange(0, size + 1, 4.0)
                px = np.full(len(s), x) if x is not None else x0 + s
                py = np.full(len(s), y) if y is not None else y0 + s
                z = self.city.height(px, py) + 0.3
                for i in range(len(s) - 1):
                    a, b = (px[i], py[i], z[i]), (px[i + 1], py[i + 1], z[i + 1])
                    if np.cross(np.array((b[0] - a[0], b[1] - a[1], 0)), (0, 0, 1))[:2] @ np.array(out) > 0:
                        a, b = b, a
                    made.quad("M_Concrete", (*a[:2], a[2] - 40), (*b[:2], b[2] - 40), b, a)


def spot_side(face, a, b):
    """Direction from an edge into the face it belongs to. Exterior rings from polygonize may run either way."""
    d = b - a
    n = np.array((-d[1], d[0])) / max(np.hypot(*d), 1e-9)
    m = (a + b) / 2
    return n if contains_xy(face, *(m + n * 0.004)) else -n


def fill(face):
    """Triangles for a polygon with holes"""
    rings = [np.asarray(face.exterior.coords)[:-1]] + [np.asarray(h.coords)[:-1] for h in face.interiors]
    points = np.concatenate(rings)
    return points, triangulate_float64(points.copy(), np.cumsum([len(r) for r in rings]).astype("u4")).reshape(-1, 3).astype("i8")


# ---- Bridges ----

CONCRETE, STEEL = "M_Concrete", "M_PaintedMetal"
# Elevated roads get piers. The rest of the official shapes stands on its own feet or is a solid dam.
EXPRESSWAY = ("3c0cc5dc", "cf3122ad", "4c46de28", "3409ec64", "ba3c4d17", "91a2c62e", "dfe719ed", "8996dcd7")
RAILWAY = ("95680199", "cb8a47ec")
FOOTBRIDGES = {"32c694b5": (0.30, 0.43, 0.38), "3ba243be": (0.28, 0.38, 0.47), "3d90539c": (0.42, 0.41, 0.37), "3c670889": (0.26, 0.38, 0.36), "6f7b39cd": (0.26, 0.38, 0.36), "7fc02a4a": (0.45, 0.40, 0.30),
               "70ed0764": (0.33, 0.44, 0.40), "69dff6f7": (0.30, 0.36, 0.44), "33a4d46c": (0.40, 0.28, 0.20), "4207822a": (0.30, 0.43, 0.38), "b172f800": (0.42, 0.41, 0.37)}
GIRDER = (0.085, 0.150, 0.160, 0.45)  # the paint of the railway
YARD = [(-16.9, 83.1), (-18.2, 51.4), (11.1, 50.9), (12.5, 79.9)]  # where the street runs below the railway
UNDERSIDE = 5.1
UP = np.array((0.0, 0.0, 1.0))


def face_normal(p):
    n = np.zeros(3)
    for i in range(1, len(p) - 1):
        n -= np.cross(p[i] - p[0], p[i + 1] - p[0])
    size = np.linalg.norm(n)
    return (n / size if size > 1e-9 else n), size / 2


def beam(mesh, material, a, b, width, height, tint, number=0.5, ends=False):
    """A box from a to b (middle of its top edge), hanging down"""
    a, b = np.asarray(a, "f8"), np.asarray(b, "f8")
    d = b - a
    side = np.cross(UP, d)
    side *= width / 2 / np.linalg.norm(side)
    down = -UP * height
    length = np.linalg.norm(d)
    ids = (number, 0)
    for s in (side, -side):
        p, q = (a, b) if s @ np.cross(UP, d) < 0 else (b, a)
        mesh.quad(material, p + s + down, q + s + down, q + s, p + s, ((0, height), (length, height), (length, 0), (0, 0)), ids, tint)
    mesh.quad(material, a - side + down, a + side + down, b + side + down, b - side + down, ((0, 0), (0, width), (length, width), (length, 0)), ids, tint)
    mesh.quad(material, a + side, a - side, b - side, b + side, ((0, 0), (0, width), (length, width), (length, 0)), ids, tint)
    if ends:
        for p, s in ((a, side), (b, -side)):
            mesh.quad(material, p + s + down, p - s + down, p - s, p + s, ((0, height), (width, height), (width, 0), (0, 0)), ids, tint)


def fix_faces(mesh):
    """Turns every triangle so that it faces the way of its normal"""
    for part in mesh.parts.values():
        start = 0
        for k, (p, n) in enumerate(zip(part[0], part[1])):
            t = part[5][k] - start
            cross = np.cross(p[t[:, 2]] - p[t[:, 0]], p[t[:, 1]] - p[t[:, 0]])
            wrong = np.einsum("ij,ij->i", cross, n[t[:, 0]]) < 0
            t[wrong] = t[wrong][:, (0, 2, 1)]
            part[5][k] = t + start
            start += len(p)


def hazard(mesh, a, b, low, high, out):
    """Yellow and black stripes on a wall from a to b"""
    a, b, out = (np.asarray(v, "f8") for v in (a, b, out))
    length = float(np.hypot(*(b - a)))
    d = (b - a) / length
    plate = box(0, low, length, high)
    for k in range(-6, int(length / 0.2) + 2):
        s = k * 0.2
        shape = Polygon(((s, low), (s + 0.2, low), (s + 0.2 + (high - low) * 0.8, high), (s + (high - low) * 0.8, high))).intersection(plate)
        if shape.area < 1e-4:
            continue
        ring = np.asarray(shape.exterior.coords)[:-1]
        points = np.column_stack((a + np.outer(ring[:, 0], d) + out[:2] * 0.012, ring[:, 1]))
        mesh.add(STEEL, points, (*out[:2], 0), np.column_stack((ring[:, 0], high - ring[:, 1])), [(0, i, i + 1) for i in range(1, len(ring) - 1)], (0.3, 0), (0.80, 0.50, 0.03, 0.5) if k % 2 else (0.02, 0.02, 0.022, 0.5))


class Bridge:
    """A bridge of the official model with materials, and what the survey left out: piers, girders, pipes, lamps."""

    def __init__(self, city, o):
        self.city, self.mesh, self.id = city, Mesh(), o["id"][5:13]
        self.lights = []
        self.dice = random.Random(int(self.id, 16))
        paint = FOOTBRIDGES.get(self.id)
        self.unders = []  # triangles seen from below, and their planes
        self.walls = []
        for rings in o["polygons"]:
            rings = [np.asarray(r, "f8") for r in rings if len(r) > 2]
            if not rings:
                continue
            normal, area = face_normal(rings[0])
            if area > 0.01:
                self.add_face(rings, normal, paint)
        fix_faces(self.mesh)

    def add_face(self, rings, normal, paint):
        points = np.concatenate(rings)
        # Flat on the plane of the face, to cut it into triangles
        u = np.cross(UP, normal)
        u = u / np.linalg.norm(u) if np.linalg.norm(u) > 1e-3 else np.array((0.0, 1.0, 0.0))
        v = np.cross(normal, u)
        flat = np.column_stack((points @ u, points @ v))
        triangles = triangulate_float64(flat.copy(), np.cumsum([len(r) for r in rings]).astype("u4")).reshape(-1, 3).astype("i8")
        if not len(triangles):
            return
        number = (self.dice.random(), 0)
        if normal[2] > 0.5:
            uv = np.column_stack((points[:, 1], -points[:, 0]))
            self.mesh.add("M_Lot", points, normal, uv, triangles, number, (0.62, 0.52, 0.46, 0.5) if paint else (0.75, 0.75, 0.75, 0.5))
        elif normal[2] < -0.5:
            uv = np.column_stack((points[:, 1] - points[:, 1].min(), points[:, 0] - points[:, 0].min() + 6))
            self.mesh.add(STEEL if paint else CONCRETE, points, normal, uv, triangles, number, (*(np.array(paint) * 0.8), 0.5) if paint else (0.85, 0.85, 0.85, 0.35))
            self.unders += [points[t] for t in triangles]
        else:
            uv = np.column_stack((points @ u, points[:, 2].max() - points[:, 2]))
            self.mesh.add(STEEL if paint else CONCRETE, points, normal, uv, triangles, number, (*paint, 0.45) if paint else (0.95, 0.95, 0.95, 0.55))
            if points[:, 2].max() - points[:, 2].min() > 3.0:
                self.walls.append((points, normal, u))

    def underside(self, x, y):
        """Height of the lowest surface above a place, or None"""
        if not hasattr(self, "under_tree"):
            self.under_tree = STRtree([Polygon(t[:, :2]) for t in self.unders])
        best = None
        for i in self.under_tree.query(Point(x, y), predicate="intersects"):
            t = self.unders[i]
            n = np.cross(t[1] - t[0], t[2] - t[0])
            if abs(n[2]) > 1e-9:
                z = t[0][2] - ((x - t[0][0]) * n[0] + (y - t[0][1]) * n[1]) / n[2]
                best = z if best is None else min(best, z)
        return best

    # ---- Piers of the expressway ----

    def add_piers(self, taken):
        """T-shaped piers on the medians, and next to the road where there is no median"""
        high = [t for t in self.unders if t[:, 2].mean() - float(self.city.height(*t[:, :2].mean(0))) > 5]
        if not high:
            return
        deck = unary_union([Polygon(t[:, :2]).buffer(0.02) for t in high])
        islands = self.city.areas["island"].intersection(deck)
        for g in base.only_areas(islands).geoms:
            frame = np.asarray(g.minimum_rotated_rectangle.exterior.coords)
            a, b = frame[1] - frame[0], frame[2] - frame[1]
            d = a if np.hypot(*a) > np.hypot(*b) else b
            length = float(np.hypot(*d))
            if length < 6:
                continue
            d = d / length
            middle = np.array(g.centroid.coords[0])
            count = max(1, round(length / 33))
            for k in range(count):
                at = middle + d * ((k + 0.5) / count - 0.5) * length
                across = LineString((at - right_of(d) * 12, at + right_of(d) * 12)).intersection(g)
                parts = [p for p in (across.geoms if hasattr(across, "geoms") else [across]) if p.geom_type == "LineString"]
                if not parts:
                    continue
                part = max(parts, key=lambda p: p.length)
                self.add_pier(np.array(part.interpolate(0.5, normalized=True).coords[0]), d, min(1.7, part.length + 0.25), deck, taken)

    def add_pier(self, at, d, width, deck, taken):
        top = self.underside(*at)
        ground = float(self.city.height(*at))
        if top is None or top - ground < 5.5 or width < 0.7 or any(np.hypot(*(at - t)) < 18 for t in taken):
            return
        taken.append(at)
        side = right_of(d)
        reach = LineString((at - side * 30, at + side * 30)).intersection(deck)
        reach = min((p for p in (reach.geoms if hasattr(reach, "geoms") else [reach])), key=lambda p: p.distance(Point(at)))
        left, right = (abs(float((np.array(p) - at) @ side)) - 0.7 for p in (reach.coords[0], reach.coords[-1]))
        if (np.array(reach.coords[0]) - at) @ side > 0:
            left, right = right, left
        left, right = max(left, width / 2 + 0.3), max(right, width / 2 + 0.3)
        depth, head = 2.3, min(1.9, (top - ground) * 0.22)
        low = ground - 0.3
        number = self.dice.random()

        def ring(l, r, along):
            return [np.array((*(at + side * s + d * t), 0.0)) for s, t in ((-l, -along), (r, -along), (r, along), (-l, along))]

        column = ring(width / 2, width / 2, depth / 2)
        wide = ring(left, right, depth / 2 + 0.1)
        middle, up = top - head, top - head * 0.42
        levels = [(column, low, column, middle), (column, middle, wide, up), (wide, up, wide, top + 0.05)]
        for lower, z0, upper, z1 in levels:
            for i in range(4):
                j = (i + 1) % 4
                p = [lower[i] + UP * z0, lower[j] + UP * z0, upper[j] + UP * z1, upper[i] + UP * z1]
                n, area = face_normal(np.array(p))
                if n @ (np.array((*(np.mean(p, 0)[:2] - at), -0.2 if z0 == middle else 0))) < 0:
                    n = -n
                w = np.linalg.norm(p[1] - p[0])
                self.mesh.add(CONCRETE, p, n, ((0, top - z0), (w, top - z0), (w, top - z1), (0, top - z1)), ((0, 1, 2), (0, 2, 3)), (number, 0), (1, 1, 1, 0.6))
        for t in (depth / 2, -depth / 2):  # stripes where cars come from, a drain pipe on one side
            a, b = at - side * width / 2 + d * t, at + side * width / 2 + d * t
            hazard(self.mesh, a, b, ground + 0.45, ground + 1.35, d * np.sign(t))
        pipe = at + side * (width / 2 + 0.09) + d * 0.5
        self.mesh.tube(STEEL, (*pipe, ground), (*pipe, middle), 0.075, 8, tint=(0.30, 0.31, 0.32, 0.6))

    # ---- The railway ----

    def add_pilasters(self):
        """Long bare walls get pilasters and a cornice"""
        for points, normal, u in self.walls:
            if abs(normal[2]) > 0.2:
                continue
            s = points @ u
            z0, z1 = points[:, 2].min(), points[:, 2].max()
            if s.max() - s.min() < 7 or z1 < 5:
                continue
            origin = points[0] - u * s[0]
            for k in range(math.ceil(s.min() / 6.5), math.floor(s.max() / 6.5) + 1):
                if s.min() + 0.6 < k * 6.5 < s.max() - 0.6:
                    at = origin + u * k * 6.5 + normal * 0.13
                    base_z = float(self.city.height(*at[:2]))
                    if base_z - 0.4 < z1 - 2 and base_z + 0.5 > z0:
                        self.mesh.box(CONCRETE, (*at[:2], base_z - 0.4), (0.26, 0.75, z1 - 0.9 - base_z + 0.4), math.degrees(math.atan2(normal[1], normal[0])), (self.dice.random(), 0), (0.9, 0.9, 0.9, 0.6), "nsewt")

    def add_girders(self):
        """Steel below the tracks where the street runs through: girders from wall to wall, braces, pipes and lamps"""
        rows = np.arange(51.9, 83, 2.55)
        yard = Polygon(YARD)
        spans = []
        for n, y in enumerate(rows):
            line = LineString(((-40, y), (40, y))).intersection(yard)
            if line.is_empty or line.length < 8:
                continue
            x0, x1 = sorted(p[0] for p in line.coords)
            edge = n == 0 or y + 2.55 > 80.5
            deep = 1.05 if edge else 0.85
            z = UNDERSIDE
            spans.append((x0, x1, y))
            beam(self.mesh, STEEL, (x0, y, z), (x1, y, z), 0.03, deep, GIRDER, n * 0.13 % 1)
            for h, w in ((0.0, 0.42), (deep - 0.03, 0.46)):
                beam(self.mesh, STEEL, (x0, y, z - h), (x1, y, z - h), w, 0.03, GIRDER, n * 0.13 % 1)
            for x in np.arange(x0 + 0.8, x1, 1.6):
                self.mesh.box(STEEL, (x, y, z - deep + 0.03), (0.02, 0.40, deep - 0.06), 0, (0.4, 0), GIRDER, "ns")
        for (a0, a1, y0), (b0, b1, y1) in zip(spans, spans[1:]):  # braces
            for x in np.arange(max(a0, b0) + 3.0, min(a1, b1) - 2, 5.2):
                self.mesh.tube(STEEL, (x, y0, UNDERSIDE - 0.12), (x, y1, UNDERSIDE - 0.72), 0.035, 6, tint=GIRDER)
                self.mesh.tube(STEEL, (x, y0, UNDERSIDE - 0.72), (x, y1, UNDERSIDE - 0.12), 0.035, 6, tint=GIRDER)
        for x, z, r, tint in ((-14.9, 4.05, 0.07, (0.40, 0.40, 0.38, 0.6)), (-14.65, 4.08, 0.04, (0.45, 0.20, 0.08, 0.6)), (8.6, 4.05, 0.09, (0.33, 0.36, 0.36, 0.6)), (8.3, 4.1, 0.045, (0.40, 0.40, 0.38, 0.6))):
            self.mesh.tube(STEEL, (x, 51.6, z), (x, 80.6, z), r, 8, tint=tint)
        # A plate with stripes warns tall trucks on both sides
        for y, out in ((51.55, -1), (81.9 if spans[-1][2] > 81 else spans[-1][2] + 0.3, 1)):
            x0, x1 = -14.4, 2.0
            hazard(self.mesh, (x0, y), (x1, y), UNDERSIDE - 1.12, UNDERSIDE - 0.82, (0, out))
            self.mesh.box(STEEL, ((x0 + x1) / 2, y - out * 0.03, UNDERSIDE - 1.14), (x1 - x0, 0.05, 0.36), 0, (0.4, 0), GIRDER)
        # Tubes over both sidewalks and the road. A few of them also light the street, one is about to die.
        for column, (x, first) in enumerate(((-16.0, 54.4), (-6.3, 57.0), (5.6, 54.4))):
            for k in range(5):
                y = first + k * 5.1
                z = 4.02
                self.mesh.box(STEEL, (x, y, z), (0.24, 1.32, 0.09), 0, (0.5, 0), (0.55, 0.56, 0.55, 0.4), "nsewt")
                state = 2 if (column, k) in ((0, 3), (2, 1)) else 0
                for dx in (-0.055, 0.055):
                    self.mesh.tube("M_PropGlow", (x + dx, y - 0.58, z - 0.03), (x + dx, y + 0.58, z - 0.03), 0.018, 6, ids=(11.0, state), tint=(0.90, 1.0, 0.97, 0))
                for dy in (-0.5, 0.5):
                    self.mesh.tube(STEEL, (x, y + dy, z + 0.09), (x, y + dy, UNDERSIDE), 0.012, 4, tint=GIRDER)
                if k % 2 == 0 and state == 0 and (column != 1 or k == 2):
                    self.lights.append({"kind": "rect", "at": [x * 100, y * 100, (z - 0.1) * 100], "turn": [-90, 0, 0], "color": [0.80, 1.0, 0.92], "candela": 75, "reach": 1300, "size": [30, 120], "shadow": True, "fog": 0.7})

    def add_wires(self, y_low, y_high, x_first, x_last, top):
        """Masts with a beam across the tracks every 32 m, and the wires between them"""
        grey = (0.26, 0.28, 0.27, 0.6)
        stops = np.arange(x_first, x_last, 32.0)
        for x in stops:
            a, b = y_low(x) + 0.7, y_high(x) - 0.7
            for y in (a, b):
                self.mesh.tube(STEEL, (x, y, top(x) - 0.3), (x, y, top(x) + 7.2), 0.13, 8, 0.10, tint=grey)
            for h in (6.0, 6.7):
                self.mesh.tube(STEEL, (x, a, top(x) + h), (x, b, top(x) + h), 0.045, 6, tint=grey)
            n = max(2, int((b - a) / 1.1))
            for k in range(n):
                y0, y1 = a + (b - a) * k / n, a + (b - a) * (k + 1) / n
                self.mesh.tube(STEEL, (x, y0, top(x) + (6.0 if k % 2 else 6.7)), (x, y1, top(x) + (6.7 if k % 2 else 6.0)), 0.022, 4, tint=grey)
        for one, two in zip(stops, stops[1:]):
            for share in (0.2, 0.4, 0.6, 0.8):
                ends = [np.array((x, y_low(x) + (y_high(x) - y_low(x)) * share, top(x) + 5.7)) for x in (one, two)]
                last = None
                for t in np.linspace(0, 1, 7):
                    p = ends[0] * (1 - t) + ends[1] * t + UP * (-0.9 * 4 * t * (1 - t))
                    if last is not None:
                        self.mesh.tube(STEEL, last, p, 0.012, 3, tint=(0.05, 0.05, 0.05, 0.3))
                    last = p
                self.mesh.tube(STEEL, ends[0] - UP * 1.1, ends[1] - UP * 1.1, 0.012, 3, tint=(0.05, 0.05, 0.05, 0.3))


def bridges(city):
    """Saves one mesh per bridge. Returns their names and the lamps."""
    names, lights, taken = [], [], []
    for o in city.plan["objects"]:
        if o["kind"] != "Bridge":
            continue
        points = np.concatenate([np.asarray(r[0]) for r in o["polygons"]])
        middle = (points.max(0) + points.min(0)) / 2
        if max(abs(middle[0]), abs(middle[1])) > base.HALF - 5:
            continue
        b = Bridge(city, o)
        if b.id in EXPRESSWAY:
            b.add_piers(taken)
        if b.id in RAILWAY:
            b.add_pilasters()
        if b.id == "95680199":
            b.add_girders()
            b.add_wires(lambda x: 51.2, lambda x: 79.5 if x > 11 else 82.0, -96.0, 60.0, lambda x: 6.1)
        if b.id == "cb8a47ec":
            edges = unary_union([Polygon(np.asarray(r[0])[:, :2]).buffer(0.01) for r in o["polygons"] if abs(face_normal(np.asarray(r[0]))[0][2]) > 0.5])
            span = lambda x: LineString(((x, 0), (x, 200))).intersection(edges).bounds
            tops = [np.asarray(r[0]) for r in o["polygons"] if face_normal(np.asarray(r[0]))[0][2] > 0.5]
            centers = np.array([t.mean(0) for t in tops])
            b.add_wires(lambda x: span(x)[1], lambda x: span(x)[3], 92.0, 490.0, lambda x: float(centers[np.abs(centers[:, 0] - x).argmin(), 2]))
        name = f"SM_Bridge_{b.id}"
        b.mesh.save(OUT / f"{name}.glb")
        names.append(name)
        lights += b.lights
        print(name, b.mesh.triangle_count(), end="  ")
    print("\nbridges", len(names), "piers", len(taken), "lights", len(lights))
    return names, lights


_builder = None


def name(tile):
    x, y, size = tile
    return f"SM_Ground_{'L' if size == COARSE else ''}{(x + 640) // 80:02d}_{(y + 640) // 80:02d}"


def work(tile):
    mesh = _builder.make(tile)
    mesh.save(OUT / f"{name(tile)}.glb")
    return name(tile), mesh.triangle_count(), {k: sum(len(t) for t in v[5]) for k, v in mesh.parts.items()}


def main(only=None):
    global _builder
    OUT.mkdir(parents=True, exist_ok=True)
    _builder = Builder()
    todo = [t for t in tiles() if only is None or only(t)]
    with Pool(4) as pool:  # forked, so the workers share the plan
        done = pool.map(work, todo, chunksize=2)
    total = defaultdict(int)
    for _, _, parts in done:
        for k, v in parts.items():
            total[k] += v
    print("items", len(_builder.items), "tiles", len(done), "triangles", sum(d[1] for d in done), dict(total))
    names, lights = bridges(_builder.city)
    place = {"meshes": [{"mesh": f"/Game/City/Ground/{n}", "at": [[0, 0, 0, 0, 1]], "collision": True, "shadow": "Bridge" in n} for n in [name(t) for t in tiles()] + names], "lights": lights}
    # The import script makes this the new place.json when all meshes have arrived in Unreal
    (OUT / "place_next.json").write_text(json.dumps(place))


if __name__ == "__main__":
    import multiprocessing
    multiprocessing.set_start_method("fork")
    if len(sys.argv) > 1:  # only the tiles around the middle
        reach = float(sys.argv[1])
        main(lambda t: max(abs(t[0] + t[2] / 2), abs(t[1] + t[2] / 2)) < reach)
    else:
        main()
