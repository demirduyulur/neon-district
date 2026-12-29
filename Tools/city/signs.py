"""Puts all signs, neon tubes, screens and billboards on the houses and builds one mesh per front.

    ~/UnrealProjects/neon-assets/tools/venv/bin/python Tools/city/sign_art.py      first the pictures
    ~/UnrealProjects/neon-assets/tools/venv/bin/python Tools/city/signs.py         then the meshes and place.json, about half a minute
    ue_python Tools/unreal/signs.py signs.log                                      then the import

Each front has its own axes: s runs from its left end to its right end as seen from the street, o from the wall out to the street, z up.
Everything starts above SHOP_HEIGHT and ends at most 1.6 m in front of the wall.
What the materials read from the meshes:
    M_Sign<letter>  UV0 place on the page, UV1.x random number (0.9 and more: broken, it flickers), UV1.y strength / 10, tint
    M_Neon          tint is the color, UV1.x as above, UV1.y strength / 25
    M_Screen        UV0 0 to 1 over the whole screen, UV1.x random number, UV1.y 0 wide or 1 high, tint r and g: size in meters / 64
    M_SignTicker    UV0 in lamps, UV1.x row / 16, UV1.y strength / 10, tint is the color
"""
import json
import math
import random
import sys
from collections import defaultdict
from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from scipy.ndimage import gaussian_filter, gaussian_filter1d
from shapely import STRtree
from shapely.geometry import LineString, Point, Polygon, box
from skimage import measure
from skimage.morphology import skeletonize

import base
import fronts as front_list
import names
import sign_art
from mesh import Mesh

BUILD = sign_art.BUILD
LOWEST = front_list.SHOP_HEIGHT + 0.12
FARTHEST = 1.58  # out from the wall
METAL = "M_PaintedMetal"
DARK, GREY, WHITE = (0.030, 0.032, 0.038, 0.5), (0.16, 0.165, 0.17, 0.6), (0.55, 0.55, 0.53, 0.6)
# The shopping street that starts at the crossing (x north, y east)
SHOPPING = LineString([(24, -26), (68, -67), (76, -113), (92, -150), (104, -178)])
NEON = {"red": (1, 0.035, 0.02), "orange": (1, 0.16, 0.01), "amber": (1, 0.38, 0.04), "pink": (1, 0.03, 0.30), "magenta": (0.85, 0.02, 0.9), "violet": (0.35, 0.05, 1), "blue": (0.03, 0.12, 1),
        "cyan": (0.02, 0.75, 1), "green": (0.05, 1, 0.22), "lime": (0.45, 1, 0.04), "white": (0.85, 0.9, 1), "yellow": (1, 0.72, 0.05)}


# ---- Neon: letters and drawings as lines ----

def smooth(points, closed, amount):
    if len(points) < 5 or amount <= 0:
        return points
    if closed:
        return np.column_stack([gaussian_filter1d(points[:, k], amount, mode="wrap") for k in range(2)])
    # Mirror the ends, so that they stay where they are
    ends = np.concatenate((2 * points[0] - points[len(points) - 1:0:-1], points, 2 * points[-1] - points[-2::-1]))
    n = len(points)
    return np.column_stack([gaussian_filter1d(ends[:, k], amount) for k in range(2)])[n - 1:2 * n - 1]


def thin_out(points, tolerance):
    return np.array(LineString(points).simplify(tolerance).coords)


@lru_cache(None)
def letter_mask(text, font, px, weight):
    f = sign_art.face(font, px)
    if weight:
        f = sign_art.ImageFont.truetype(names.font(font), px)
        f.set_variation_by_axes([weight])
    w = int(f.getlength(text)) + px
    m = Image.new("L", (w, int(px * 1.7)))
    ImageDraw.Draw(m).text((px // 2, px // 5), text, 255, f)
    return np.asarray(m, "f4") / 255


def trace(skeleton):
    """The lines of a skeleton, one pixel wide, as point lists"""
    ys, xs = np.nonzero(skeleton)
    pixels = set(zip(ys.tolist(), xs.tolist()))

    def around(p):
        y, x = p
        near = [(y + dy, x + dx) for dy, dx in ((0, 1), (1, 0), (0, -1), (-1, 0)) if (y + dy, x + dx) in pixels]
        for dy, dx in ((1, 1), (1, -1), (-1, -1), (-1, 1)):
            q = (y + dy, x + dx)
            # A diagonal only counts if there's no way around the corner
            if q in pixels and (y + dy, x) not in pixels and (y, x + dx) not in pixels:
                near.append(q)
        return near

    links = {p: around(p) for p in pixels}
    done, lines = set(), []
    starts = [p for p in pixels if len(links[p]) != 2]
    for start in sorted(starts) + sorted(pixels):
        for second in links[start]:
            if (start, second) in done:
                continue
            line, last, now = [start], start, second
            done.add((start, second)), done.add((second, start))
            while True:
                line.append(now)
                if len(links[now]) != 2 or now == start:
                    break
                ahead = links[now][0] if links[now][0] != last else links[now][1]
                if (now, ahead) in done:
                    break
                done.add((now, ahead)), done.add((ahead, now))
                last, now = now, ahead
            lines.append((line, len(links[line[0]]) == 1 or len(links[line[-1]]) == 1))
    return lines


@lru_cache(None)
def strokes(text, font="noto", weight=250, px=150):
    """Text as single lines, the way a neon tube is bent. In units of the letter height, x to the right, y up."""
    mask = letter_mask(text, font, px, weight) > 0.5
    result = []
    for line, loose in trace(skeletonize(mask)):
        if len(line) < px * 0.05 and loose:
            continue
        p = np.array(line, "f8")[:, ::-1]
        closed = line[0] == line[-1]
        p = thin_out(smooth(p, closed, 2.2), 0.45)
        result.append(np.column_stack((p[:, 0], -p[:, 1])) / px)
    return center(result)


@lru_cache(None)
def outlines(text, font, px=170, grow=0.0):
    """The edges of thick letters as closed lines"""
    mask = gaussian_filter(np.pad(letter_mask(text, font, px, None), 12), 1.5 + grow * px)
    result = []
    for line in measure.find_contours(mask, 0.5 if not grow else 0.12):
        if len(line) < px * 0.12:
            continue
        p = thin_out(smooth(line[:-1, ::-1], True, 1.6), 0.5)
        result.append(np.column_stack((p[:, 0], -p[:, 1]))[:, :] / px)
        result[-1] = np.vstack((result[-1], result[-1][:1]))
    return center(result)


def center(lines):
    points = np.concatenate(lines)
    middle = (points.min(0) + points.max(0)) / 2
    return [p - middle for p in lines]


def size_of(lines):
    points = np.concatenate(lines)
    return points.max(0) - points.min(0)


def curve(*points, closed=False, steps=7):
    """A round line through the points"""
    p = [np.array(q, "f8") for q in points]
    p = [p[-1]] + p + [p[0], p[1]] if closed else [2 * p[0] - p[1]] + p + [2 * p[-1] - p[-2]]
    out = []
    for a, b, c, d in zip(p, p[1:], p[2:], p[3:]):
        for t in np.arange(steps) / steps:
            out.append(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t ** 3))
    if closed:
        out.append(out[0])
    else:
        out.append(p[-2])
    return np.array(out)


def ring(x, y, r, start=0, end=360, ry=None, n=22):
    t = np.radians(np.linspace(start, end, n))
    return np.column_stack((x + np.cos(t) * r, y + np.sin(t) * (ry or r)))


# Drawings on a field from 0 to 1, y up: (color, line)
DRAWINGS = {
    "fox": [("orange", np.array(((0.50, 0.06), (0.24, 0.34), (0.08, 0.56), (0.10, 0.96), (0.36, 0.70), (0.64, 0.70), (0.90, 0.96), (0.92, 0.56), (0.76, 0.34), (0.50, 0.06)))),
            ("white", curve((0.10, 0.52), (0.28, 0.44), (0.42, 0.26), (0.50, 0.12))), ("white", curve((0.90, 0.52), (0.72, 0.44), (0.58, 0.26), (0.50, 0.12))),
            ("cyan", curve((0.24, 0.54), (0.32, 0.56), (0.42, 0.47))), ("cyan", curve((0.76, 0.54), (0.68, 0.56), (0.58, 0.47))), ("white", ring(0.5, 0.115, 0.035)),
            ("orange", curve((0.17, 0.62), (0.17, 0.82), (0.28, 0.70))), ("orange", curve((0.83, 0.62), (0.83, 0.82), (0.72, 0.70)))],
    "fish": [("cyan", curve((0.70, 0.50), (0.48, 0.74), (0.20, 0.70), (0.03, 0.48), (0.20, 0.28), (0.48, 0.26), (0.70, 0.50), (0.86, 0.68), (0.97, 0.80), (0.90, 0.50), (0.97, 0.20), (0.86, 0.32), (0.70, 0.50))),
             ("white", ring(0.19, 0.55, 0.035)), ("pink", curve((0.31, 0.66), (0.37, 0.50), (0.31, 0.33))), ("pink", curve((0.45, 0.62), (0.49, 0.50), (0.45, 0.37))), ("pink", curve((0.58, 0.57), (0.61, 0.50), (0.58, 0.42))),
             ("cyan", curve((0.36, 0.73), (0.50, 0.90), (0.56, 0.70)))],
    "cat": [("pink", curve((0.66, 0.06), (0.30, 0.06), (0.22, 0.26), (0.30, 0.48), (0.26, 0.62))), ("pink", np.array(((0.26, 0.62), (0.24, 0.94), (0.38, 0.82), (0.54, 0.82), (0.68, 0.94), (0.66, 0.62)))),
            ("pink", curve((0.66, 0.62), (0.60, 0.48), (0.68, 0.26), (0.66, 0.06))), ("pink", curve((0.66, 0.08), (0.90, 0.10), (0.94, 0.34), (0.82, 0.46), (0.80, 0.32))),
            ("yellow", ring(0.38, 0.68, 0.032)), ("yellow", ring(0.54, 0.68, 0.032)), ("white", curve((0.40, 0.58), (0.46, 0.54), (0.52, 0.58))),
            ("white", np.array(((0.22, 0.60), (0.08, 0.63)))), ("white", np.array(((0.22, 0.55), (0.08, 0.53)))), ("white", np.array(((0.70, 0.60), (0.84, 0.63)))), ("white", np.array(((0.70, 0.55), (0.84, 0.53))))],
    "bowl": [("red", np.array(((0.05, 0.50), (0.95, 0.50)))), ("red", curve((0.08, 0.50), (0.14, 0.28), (0.30, 0.12), (0.50, 0.08), (0.70, 0.12), (0.86, 0.28), (0.92, 0.50))), ("red", np.array(((0.34, 0.04), (0.66, 0.04)))),
             ("yellow", curve((0.16, 0.52), (0.24, 0.60), (0.32, 0.52), (0.40, 0.60), (0.48, 0.52), (0.56, 0.60), (0.64, 0.52))),
             ("white", curve((0.24, 0.66), (0.20, 0.74), (0.28, 0.82), (0.24, 0.92))), ("white", curve((0.40, 0.66), (0.36, 0.74), (0.44, 0.82), (0.40, 0.92))),
             ("amber", np.array(((0.62, 0.52), (0.94, 0.94)))), ("amber", np.array(((0.70, 0.52), (1.00, 0.88)))), ("white", curve((0.18, 0.40), (0.50, 0.33), (0.82, 0.40)))],
    "note": [("cyan", np.vstack((ring(0.24, 0.16, 0.15, 0, 360, 0.11), ((0.39, 0.16), (0.39, 0.80), (0.86, 0.94), (0.86, 0.30))))), ("cyan", ring(0.71, 0.28, 0.15, 0, 360, 0.11)), ("magenta", np.array(((0.39, 0.66), (0.86, 0.80))))],
    "moon": [("yellow", np.vstack((ring(0.46, 0.50, 0.44, 52, 308, n=30), ring(0.62, 0.50, 0.36, 285, 75, n=24)))), ("white", np.array(((0.80, 0.66), (0.80, 0.86)))), ("white", np.array(((0.70, 0.76), (0.90, 0.76)))),
             ("white", np.array(((0.92, 0.42), (0.92, 0.54)))), ("white", np.array(((0.86, 0.48), (0.98, 0.48))))],
    "arrow": [("amber", curve((0.06, 0.95), (0.50, 0.92), (0.80, 0.66), (0.78, 0.30), (0.77, 0.24))), ("amber", np.array(((0.52, 0.34), (0.77, 0.06), (0.98, 0.36)))), ("red", curve((0.06, 0.80), (0.42, 0.78), (0.64, 0.58), (0.64, 0.36)))],
    "glass": [("green", np.array(((0.06, 0.92), (0.94, 0.92), (0.50, 0.44), (0.06, 0.92)))), ("green", np.array(((0.50, 0.44), (0.50, 0.08)))), ("green", curve((0.24, 0.05), (0.50, 0.09), (0.76, 0.05))),
              ("red", ring(0.60, 0.78, 0.06)), ("amber", np.array(((0.40, 0.60), (0.80, 1.00)))), ("pink", np.array(((0.22, 0.80), (0.53, 0.80))))],
    "mug": [("amber", np.array(((0.14, 0.72), (0.18, 0.06), (0.64, 0.06), (0.68, 0.72)))), ("amber", curve((0.67, 0.60), (0.90, 0.58), (0.90, 0.24), (0.65, 0.22))), ("white", curve((0.12, 0.72), (0.08, 0.86), (0.22, 0.92), (0.32, 0.98), (0.46, 0.94), (0.60, 0.96), (0.74, 0.86), (0.70, 0.72), (0.58, 0.68), (0.46, 0.74), (0.34, 0.66), (0.22, 0.74), (0.12, 0.72))),
            ("amber", np.array(((0.31, 0.56), (0.33, 0.18)))), ("amber", np.array(((0.50, 0.56), (0.49, 0.18))))],
    "umbrella": [("violet", np.vstack((ring(0.5, 0.48, 0.46, 0, 180, 0.40), curve((0.04, 0.48), (0.19, 0.56), (0.35, 0.48), (0.50, 0.56), (0.65, 0.48), (0.81, 0.56), (0.96, 0.48))))), ("white", curve((0.50, 0.96), (0.50, 0.60), (0.50, 0.20), (0.44, 0.06), (0.32, 0.08), (0.30, 0.18))),
                 ("violet", curve((0.50, 0.88), (0.36, 0.74), (0.35, 0.50))), ("violet", curve((0.50, 0.88), (0.64, 0.74), (0.65, 0.50)))],
    "mic": [("magenta", ring(0.66, 0.70, 0.24)), ("white", np.array(((0.52, 0.78), (0.74, 0.54)))), ("white", np.array(((0.58, 0.88), (0.84, 0.60)))), ("cyan", np.array(((0.46, 0.60), (0.10, 0.12), (0.20, 0.04), (0.58, 0.48))))],
    "bolt": [("yellow", np.array(((0.60, 0.98), (0.18, 0.46), (0.44, 0.46), (0.32, 0.02), (0.82, 0.60), (0.54, 0.60), (0.60, 0.98))))],
    "torii": [("red", curve((0.02, 0.92), (0.30, 0.86), (0.70, 0.86), (0.98, 0.92))), ("red", np.array(((0.08, 0.78), (0.92, 0.78)))), ("red", np.array(((0.14, 0.60), (0.86, 0.60)))), ("red", np.array(((0.26, 0.78), (0.22, 0.02)))), ("red", np.array(((0.74, 0.78), (0.78, 0.02)))),
              ("amber", np.array(((0.50, 0.78), (0.50, 0.60))))],
}
KIND_DRAWINGS = {"ramen": "bowl", "izakaya": "mug", "bar": "glass", "karaoke": "mic", "records": "note", "cafe": "moon", "club": "bolt", "sushi": "fish", "laundry": "umbrella", "parking": "arrow", "arcade": "arrow", "konbini": "arrow"}
OWN_DRAWINGS = {"foxfuse": "fox", "kirigitsune": "fox", "solefox": "fox", "kitsunenakanai": "fox", "inarivolt": "torii", "junihiki": "cat", "nekonohitai": "cat", "kaitei2": "fish", "getsumen": "moon", "dripmoon": "moon", "loanmangetsu": "moon", "echocastle": "note",
                "singfog": "note", "kasadoko": "umbrella", "kasatate": "umbrella", "lastumbrella": "umbrella", "hokennokasa": "umbrella", "kaminarizero": "bolt", "voltalley": "bolt", "kushirakurai": "bolt", "kicksshrine": "torii", "bmennoame": "umbrella", "amenouragawa": "umbrella"}


# Outline of a paper lantern: share of the radius, share of the height
LANTERN = ((0.52, 0.0), (0.78, 0.09), (0.95, 0.24), (1.0, 0.42), (1.0, 0.58), (0.95, 0.76), (0.78, 0.91), (0.52, 1.0))


# ---- One front with everything on it ----

class City:
    """What signs must not touch: other houses, bridges and each other"""

    def __init__(self, plan):
        self.plan = plan
        self.shapes = [b["shape"] for b in plan["buildings"]]
        self.tree = STRtree(self.shapes)
        bridges = [Polygon([(p[0], p[1]) for p in rings[0]]) for o in plan["objects"] if o["kind"] == "Bridge" for rings in o["polygons"] if len(rings[0]) > 3]
        self.bridges = [b for b in bridges if b.is_valid and b.area > 0.5]
        self.bridge_tree = STRtree(self.bridges)
        self.taken = defaultdict(list)

    def free(self, area, low, high, own, set_back=False):
        """area: polygon on the map. set_back: the wall stands behind the edge of its own house, like the towers do"""
        for j in self.tree.query(area):
            b = self.plan["buildings"][j]
            if b["top"] > low - 0.5 and not (set_back and j == own) and self.shapes[j].intersection(area).area > (0.02 if j == own else 0.0):
                return False
        if any(self.bridges[j].intersects(area) for j in self.bridge_tree.query(area)):
            return False
        return not any(a < high and low < b and other.intersects(area) for cell in self.cells(area) for other, a, b in self.taken[cell])

    @staticmethod
    def cells(area):
        x0, y0, x1, y1 = area.bounds
        return [(i, j) for i in range(int(x0 // 8), int(x1 // 8) + 1) for j in range(int(y0 // 8), int(y1 // 8) + 1)]

    def take(self, area, low, high):
        for cell in self.cells(area):
            self.taken[cell].append((area, low, high))


class Front:
    def __init__(self, f, city, art):
        self.f, self.city, self.art = f, city, art
        self.a, self.length = np.array(f["a"]), f["length"]
        self.right, self.out = (np.array(f["b"]) - f["a"]) / f["length"], np.array(f["out"])
        self.ground = f["za"]  # height of the mesh's origin
        self.mesh, self.lights, self.filled = Mesh(), [], []
        self.dice = random.Random(f"signs{f['units'][0]['id']}")
        self.steps, self.tops = self.wall_tops()
        self.walk = self.sidewalk() if f["kind"] != "tower" else (np.zeros(1), np.zeros(1))
        self.middle = tuple((np.array(f["a"]) + f["b"]) / 2)

    def wall_tops(self):
        """Heights of the real wall above the origin, at points along the front. Low parts of a house can stand in front of a tower."""
        steps = np.linspace(0.02, 0.98, max(5, int(self.length / 1.5))) * self.length
        tops = np.zeros(len(steps))
        for rings in self.city.plan["buildings"][self.f["building"]]["wall"]:
            w = np.array(rings[0])
            o, s = (w[:, :2] - self.a) @ self.out, (w[:, :2] - self.a) @ self.right
            if abs(o).max() < 0.5:
                inside = (steps >= s.min()) & (steps <= s.max())
                tops[inside] = np.maximum(tops[inside], w[:, 2].max() - self.ground)
        if not tops.any():
            tops[:] = self.f["top"] - self.ground
        return steps, tops

    def top(self, s0, s1):
        """How high the wall is everywhere between s0 and s1"""
        inside = (self.steps >= s0 - 0.8) & (self.steps <= s1 + 0.8)
        return float(self.tops[inside].min()) if inside.any() else 0.0

    def floor(self, s0, s1):
        """The lowest height for signs there: above the shops and everywhere high enough above the sidewalk, which isn't always an even slope"""
        slope = (self.f["zb"] - self.f["za"]) / self.length
        inside = (self.walk[0] >= s0 - 1) & (self.walk[0] <= s1 + 1)
        return LOWEST + max(0.0, s0 * slope, s1 * slope, self.walk[1][inside].max(initial=0.0))

    def sidewalk(self):
        """Heights of the ground above the origin along the front, up to 1.6 m in front of it"""
        steps = np.linspace(0, self.length, max(3, int(self.length / 0.8)))
        places = [self.a + self.right * steps[:, None] + self.out * o for o in (0.1, 0.8, 1.6)]
        return steps, np.max([self.city.plan["ground"].height(p[:, 0], p[:, 1]) for p in places], 0) + base.CURB - self.ground

    def at(self, s, o, z):
        return (o, -s, z)

    def world(self, s, o, z):
        x, y = self.a + self.right * s + self.out * o
        return (x, y, self.ground + z)

    def plan_area(self, s0, s1, o0, o1):
        return Polygon([tuple(self.a + self.right * s + self.out * o) for s, o in ((s0, o0), (s1, o0), (s1, o1), (s0, o1))])

    def claim(self, s0, s1, o1, z0, z1, gap=0.12):
        """Reserves a place on the wall, or says no"""
        if s0 < -0.02 or s1 > self.length + 0.02 or z0 < self.floor(s0, s1) - 0.01 or z1 > self.top(s0, s1):
            return False
        if any(s0 < d + gap and c - gap < s1 and z0 < h + gap and l - gap < z1 for c, d, l, h in self.filled):
            return False
        area = self.plan_area(s0, s1, 0.03, o1)
        if not self.city.free(area, self.ground + z0, self.ground + z1, self.f["building"], self.f["kind"] == "tower"):
            return False
        self.city.take(area, self.ground + z0, self.ground + z1)
        self.filled.append((s0, s1, z0, z1))
        return True

    # Building blocks

    def box(self, s0, s1, o0, o1, z0, z1, tint=DARK, material=METAL, ids=(0, 0), faces="nsewtb"):
        self.mesh.box(material, ((o0 + o1) / 2, -(s0 + s1) / 2, z0), (abs(o1 - o0), abs(s1 - s0), z1 - z0), ids=ids, tint=tint, faces=faces)

    def face(self, material, s0, s1, o, z0, z1, uv, ids=(0, 0), tint=(1, 1, 1, 0)):
        """A picture that faces the street. uv: left, top, right, bottom"""
        u0, v0, u1, v1 = uv
        self.mesh.quad(material, self.at(s0, o, z0), self.at(s1, o, z0), self.at(s1, o, z1), self.at(s0, o, z1), ((u0, v1), (u1, v1), (u1, v0), (u0, v0)), ids, tint)

    def side(self, material, s, o0, o1, z0, z1, uv, look, ids=(0, 0), tint=(1, 1, 1, 0)):
        """A picture on a sign that sticks out. look -1: for people on the left of it, 1: on the right"""
        u0, v0, u1, v1 = uv
        near, far = (o0, o1) if look < 0 else (o1, o0)
        self.mesh.quad(material, self.at(s, near, z0), self.at(s, far, z0), self.at(s, far, z1), self.at(s, near, z1), ((u0, v1), (u1, v1), (u1, v0), (u0, v0)), ids, tint)

    def bar(self, a, b, radius=0.025, tint=GREY, sides=5, material=METAL, ids=(0, 0)):
        self.mesh.tube(material, self.at(*a), self.at(*b), radius, sides, ids=ids, tint=tint)

    def picture(self, key):
        p = self.art[key]
        return f"M_Sign{chr(65 + p['page'])}", p["uv"]

    def strength(self, key, factor=1.0):
        """Pale signs glow weaker than dark ones with bright letters, so that none burns out"""
        r, g, b = self.art[key]["color"]
        return min(7.5, max(1.5, 1.35 / (0.3 * r + 0.59 * g + 0.11 * b + 0.13))) * factor

    def ids(self, key, factor=1.0, broken=0.04):
        """Random number and strength of one sign face. Some are broken, a few are dead."""
        fate = self.dice.random()
        strength = self.strength(key, factor * self.dice.uniform(0.8, 1.12))
        if fate < broken * 0.4:
            return (self.dice.random() * 0.89, 0.012)
        return (0.9 + 0.1 * self.dice.random() if fate < broken else self.dice.random() * 0.89, strength / 10)

    def light(self, s, o, z, look, color, candela, reach, size, fog=0.6):
        """look: degrees to the right of the direction out to the street"""
        x, y, h = self.world(s, o, z)
        peak = max(color) or 1
        self.lights.append({"kind": "rect", "at": [round(x * 100, 1), round(y * 100, 1), round(h * 100, 1)], "turn": [0, round(self.f["yaw"] - look, 1), 0], "color": [round(c / peak, 3) for c in color], "candela": round(candela, 1),
                            "reach": round(reach * 100), "size": [round(size[0] * 100), round(size[1] * 100)], "shadow": True, "fog": fog})

    def tubes(self, lines, place, radius, color, strength, broken=0.0, sides=6):
        """Bends glass tubes along lines. place: (x, y) in the drawing to (s, o, z)"""
        fate = self.dice.random()
        ids = (0.9 + 0.1 * self.dice.random() if fate < broken else self.dice.random() * 0.89, 0.004 if fate < broken * 0.4 else strength / 25)
        for line in lines:
            sweep(self.mesh, "M_Neon", np.array([self.at(*place(x, y)) for x, y in line]), radius, sides, ids, (*color, 0))

    # Whole signs

    def blade(self, s, z0, keys, width, cell, name=None, thick=0.26, broken=0.04):
        """Signs of all tenants in one frame that sticks out from the wall, one above the other"""
        o0, o1 = 0.30, min(0.30 + width, FARTHEST - 0.02)
        foot, head = 0.07, 0.10
        high = foot + cell * len(keys) + (0.34 if name else 0) + head
        if not self.claim(s - thick / 2, s + thick / 2, FARTHEST, z0, z0 + high, 0.35):
            return False
        t = thick / 2
        shade = self.dice.choice((DARK, GREY, WHITE, (0.05, 0.02, 0.02, 0.6)))
        self.box(s - t, s + t, o0, o1, z0, z0 + high, shade)
        self.box(s - t - 0.03, s + t + 0.03, o0 - 0.03, o1 + 0.03, z0 + high - 0.05, z0 + high, shade)
        self.box(s - t - 0.02, s + t + 0.02, o0 - 0.02, o1 + 0.02, z0, z0 + 0.045, shade)
        z = z0 + foot
        order = list(keys)
        self.dice.shuffle(order)
        for n, key in enumerate(order):
            material, uv = self.picture(key)
            ids = self.ids(key, broken=broken)
            for look in (-1, 1):
                self.side(material, s + look * (t + 0.022), o0 + 0.035, o1 - 0.035, z + 0.03, z + cell - 0.03, uv, look, ids)
            # The face is a shallow box of plastic
            for a, b in ((o0 + 0.02, o0 + 0.035), (o1 - 0.035, o1 - 0.02)):
                self.box(s - t - 0.022, s + t + 0.022, a, b, z + 0.015, z + cell - 0.015, shade, faces="nsew")
            self.box(s - t - 0.024, s + t + 0.024, o0 + 0.02, o1 - 0.02, z + cell - 0.022, z + cell + 0.022, shade, faces="ewtb")
            z += cell
        if name:
            material, uv = self.picture(name)
            for look in (-1, 1):
                self.side(material, s + look * (t + 0.022), o0 + 0.04, o1 - 0.04, z + 0.05, z + 0.32, uv, look, (0.3, self.strength(name, 0.6) / 10))
        # Arms to the wall, and a cable that carries the weight
        arms = max(2, int(high / 2.6) + 1)
        for k in range(arms):
            h = z0 + 0.35 + (high - 0.7) * k / (arms - 1)
            for side in (-0.07, 0.07):
                self.box(s + side - 0.025, s + side + 0.025, 0, o0 + 0.02, h - 0.03, h + 0.03, GREY, faces="ewtb")
            self.box(s - 0.13, s + 0.13, 0, 0.025, h - 0.12, h + 0.12, GREY, faces="newtb")
        if z0 + high + 0.9 < self.top(s, s):
            self.bar((s, 0.0, z0 + high + 0.85), (s, o1 - 0.1, z0 + high), 0.012, DARK, 4)
        if high > 4:  # power line on the wall
            self.bar((s + 0.3, 0.03, z0 - 0.02), (s + 0.3, 0.03, z0 + high * 0.6), 0.02, DARK, 4), self.bar((s + 0.3, 0.03, z0 + high * 0.6), (s + 0.05, o0, z0 + high * 0.62), 0.016, DARK, 4)
        mean = np.mean([self.art[k]["color"] for k in keys], 0)
        self.glow = (s, z0, high, mean, o1)
        return True

    def tall(self, s, z0, key, width, thick=0.24, broken=0.04):
        """One high sign that sticks out"""
        w, h = self.art[key]["size"]
        high = width * h / w
        o0 = 0.26
        o1 = o0 + width
        if o1 > FARTHEST or not self.claim(s - thick / 2, s + thick / 2, FARTHEST, z0, z0 + high + 0.12, 0.35):
            return False
        t = thick / 2
        shade = self.dice.choice((DARK, DARK, GREY, WHITE))
        self.box(s - t, s + t, o0, o1, z0, z0 + high + 0.12, shade)
        material, uv = self.picture(key)
        ids = self.ids(key, 1.05, broken)
        for look in (-1, 1):
            self.side(material, s + look * (t + 0.02), o0 + 0.045, o1 - 0.045, z0 + 0.05, z0 + high + 0.07, uv, look, ids)
        for o in (o0, o1 - 0.03):
            self.box(s - t - 0.03, s + t + 0.03, o, o + 0.03, z0, z0 + high + 0.12, shade, faces="nsewtb")
        arms = max(2, int(high / 2.2) + 1)
        for k in range(arms):
            h = z0 + 0.3 + (high - 0.5) * k / (arms - 1)
            self.box(s - 0.035, s + 0.035, 0, o0 + 0.02, h - 0.035, h + 0.035, GREY, faces="ewtb")
            self.box(s - 0.12, s + 0.12, 0, 0.025, h - 0.14, h + 0.14, GREY, faces="newtb")
        # A thin line of neon on the edge toward the street
        if self.dice.random() < 0.45:
            color = names.linear(self.accent(key))
            self.tubes([np.array(((0, 0), (0, high)))], lambda x, y: (s, o1 + 0.03, z0 + 0.06 + y), 0.014, color, 12, broken)
        self.glow = (s, z0, high, self.art[key]["color"], o1)
        return True

    def accent(self, key):
        brand = names.BY_ID.get(key.split("/")[1])
        return brand.accent if brand else "#FF6A2B"

    def panel(self, s, z0, key, width, deep=0.24, broken=0.03, halo=None):
        """A box of light flat on the wall"""
        w, h = self.art[key]["size"]
        high = width * h / w
        s0, s1 = s - width / 2, s + width / 2
        if not self.claim(s0 - 0.04, s1 + 0.04, deep + 0.05, z0, z0 + high + 0.08):
            return False
        shade = self.dice.choice((DARK, GREY, DARK, WHITE))
        self.box(s0 - 0.04, s1 + 0.04, 0.06, deep, z0, z0 + high + 0.08, shade, faces="ewtbn")
        material, uv = self.picture(key)
        self.face(material, s0, s1, deep + 0.012, z0 + 0.04, z0 + high + 0.04, uv, self.ids(key, 1.0, broken))
        for a, b, c, d in ((s0 - 0.04, s1 + 0.04, z0, z0 + 0.04), (s0 - 0.04, s1 + 0.04, z0 + high + 0.04, z0 + high + 0.08), (s0 - 0.04, s0, z0, z0 + high + 0.08), (s1, s1 + 0.04, z0, z0 + high + 0.08)):
            self.box(a, b, deep, deep + 0.035, c, d, shade, faces="newtb")
        for k in range(max(2, int(width / 1.6))):  # brackets
            x = s0 + width * (k + 0.5) / max(2, int(width / 1.6))
            self.box(x - 0.03, x + 0.03, 0, 0.07, z0 + 0.1, z0 + high, GREY, faces="ew")
        if halo:  # light on the wall around the box
            lines = [np.array(((s0, z0 + 0.03), (s1, z0 + 0.03))), np.array(((s0, z0 + high + 0.05), (s1, z0 + high + 0.05)))]
            self.tubes(lines, lambda x, y: (x, 0.035, y), 0.018, halo, 14, 0)
        self.glow = (s, z0, high, self.art[key]["color"], width)
        return True

    def disc(self, s, z, key, radius, broken=0.04):
        """A round sign that sticks out"""
        o = min(0.34 + radius, FARTHEST - radius)
        if not self.claim(s - 0.12, s + 0.12, FARTHEST, z - radius, z + radius, 0.3):
            return False
        material, (u0, v0, u1, v1) = self.picture(key)
        n, t = 28, 0.085
        turn = np.linspace(0, 2 * math.pi, n, endpoint=False)
        ids = self.ids(key, 1.0, broken)
        shade = self.dice.choice((DARK, GREY, WHITE))
        for look in (-1, 1):
            points = [self.at(s + look * t, o, z)] + [self.at(s + look * t, o + math.cos(a) * radius * 0.95, z + math.sin(a) * radius * 0.95) for a in turn]
            um, vm = (u0 + u1) / 2, (v0 + v1) / 2
            # On the left side the wall is at the left, on the right side at the right.
            uv = [(um, vm)] + [(um - look * math.cos(a) * (u1 - u0) / 2, vm - math.sin(a) * (v1 - v0) / 2) for a in turn]
            triangles = [(0, 1 + k, 1 + (k + 1) % n) for k in range(n)]
            self.mesh.add(material, points, (0, -look, 0), uv, triangles, ids)
            self.mesh._face_outward(material, n + 1, triangles)
        for r, half in ((radius, t + 0.03),):
            for k in range(n):
                a, b = turn[k], turn[(k + 1) % n]
                p = lambda q, side: self.at(s + side, o + math.cos(q) * r, z + math.sin(q) * r)
                corners = np.array((p(a, -half), p(b, -half), p(b, half), p(a, half)))
                out = np.array((math.cos((a + b) / 2), 0, math.sin((a + b) / 2)))
                self.mesh.add(METAL, corners, out, ((0, 0), (0.1, 0), (0.1, 0.2), (0, 0.2)), ((0, 1, 2), (0, 2, 3)), (0, 0), shade)
                self.mesh._face_outward(METAL, 4, ((0, 1, 2), (0, 2, 3)))
        self.box(s - 0.03, s + 0.03, 0, o - radius + 0.05, z - 0.03, z + 0.03, GREY, faces="ewtb")
        self.box(s - 0.1, s + 0.1, 0, 0.02, z - 0.16, z + 0.16, GREY, faces="newtb")
        self.bar((s, 0, z + radius * 0.9), (s, o, z + radius), 0.014, GREY, 4)
        return True

    def lanterns(self, s0, s1, key, high=0.62, broken=0.05):
        """A row of paper lanterns on a rail"""
        z0 = self.floor(s0, s1) + 0.03
        if not self.claim(s0, s1, 0.86, z0, z0 + high + 0.22):
            return False
        o, r = 0.52, high * 0.36
        self.bar((s0, o, z0 + high + 0.16), (s1, o, z0 + high + 0.16), 0.02, DARK, 5)
        for s in (s0 + 0.08, s1 - 0.08):
            self.bar((s, 0, z0 + high + 0.16), (s, o + 0.05, z0 + high + 0.16), 0.02, DARK, 5)
        count = max(1, int((s1 - s0) / (r * 2 + 0.28)))
        for k in range(count):
            self.lantern(s0 + (s1 - s0) * (k + 0.5) / count, o, z0, high, key, self.dice.uniform(-0.6, 0.6), broken)
        return True

    def lantern(self, s, o, z0, high, key, turn, broken):
        """One paper lantern on a short wire. turn 0: the writing faces the street"""
        material, (u0, v0, u1, v1) = self.picture(key)
        r, n = high * 0.36, 14
        ids = self.ids(key, 0.8, broken)
        points, normals, uv = [], [], []
        for wide, h in LANTERN:
            for i in range(n + 1):
                a = 2 * math.pi * i / n - math.pi / 2 + turn
                points.append((o + math.cos(a) * r * wide, -s - math.sin(a) * r * wide, z0 + h * high))
                normals.append((math.cos(a), -math.sin(a), (h - 0.5) * 0.9))
                uv.append((u0 + (u1 - u0) * i / n, v1 + (v0 - v1) * h))
        normals = np.array(normals) / np.linalg.norm(normals, axis=1, keepdims=True)
        triangles = [t for j in range(len(LANTERN) - 1) for i in range(n) for t in ((j * (n + 1) + i, j * (n + 1) + i + 1, (j + 1) * (n + 1) + i + 1), (j * (n + 1) + i, (j + 1) * (n + 1) + i + 1, (j + 1) * (n + 1) + i))]
        self.mesh.add(material, points, normals, uv, triangles, ids)
        self.mesh._face_outward(material, len(points), triangles)
        for h in (z0 - 0.035, z0 + high):
            self.mesh.tube(METAL, self.at(s, o, h), self.at(s, o, h + 0.035), r * 0.55, 10, tint=(0.01, 0.01, 0.01, 0.2), caps=True)
        self.bar((s, o, z0 + high + 0.03), (s, o, z0 + high + 0.16), 0.008, DARK, 4)

    def neon(self, s, z, text=None, drawing=None, high=0.8, color="pink", second=None, font="noto", style="stroke", board=True, broken=0.06, strength=17, wide=99.0, sub=None):
        """Real tubes on a dark board: writing, a drawing at its left, a line below. s, z: middle"""
        parts = []
        x = 0.0
        if drawing:
            lines = DRAWINGS[drawing]
            k = high * (1.25 if text else 1.0)
            parts.append([(c, line * k + (x, -k / 2)) for c, line in lines])
            x += k * 1.12
        if text:
            for char in ([text] if style == "script" else list(text)):
                if char in " 　":
                    x += high * 0.35
                    continue
                shapes = outlines(char, font) if style == "outline" else strokes(char, font, 250 if font == "noto" else None)
                w = size_of(shapes)[0]
                parts.append([(color, line * high + (x + w * high / 2, 0)) for line in shapes])
                if style == "outline" and second:
                    parts[-1] += [(second, line * high * 0.96 + (x + w * high / 2, 0)) for line in strokes(char, font, None)]
                x += (w + 0.13) * high
            x -= 0.13 * high
        width, low = x, -high * (0.64 if drawing and text else 0.5)
        if sub:
            shapes = strokes(sub, "tiltneon", None)
            k = min(high * 0.42, width * 0.96 / size_of(shapes)[0])
            low -= k * 0.95 + 0.06
            parts.append([(second or "white", line * k + (width / 2, low + k * 0.42)) for line in shapes])
        scale = min(1.0, wide / width)
        up = high * (0.64 if drawing and text else 0.5)
        half, tall = width * scale / 2 + 0.16, (up - low) * scale + 0.32
        z0 = z - tall / 2
        deep = 0.13
        if not self.claim(s - half, s + half, deep + 0.14, z0, z0 + tall):
            return False
        if board:
            self.box(s - half, s + half, 0.04, deep, z0, z0 + tall, DARK, faces="newtb")
            for a, b, c, d in ((s - half, s + half, z0, z0 + 0.03), (s - half, s + half, z0 + tall - 0.03, z0 + tall), (s - half, s - half + 0.03, z0, z0 + tall), (s + half - 0.03, s + half, z0, z0 + tall)):
                self.box(a, b, deep, deep + 0.03, c, d, GREY, faces="newtb")
        radius = max(0.010, min(0.045, high * scale * 0.013))
        front = (deep if board else 0.06) + 0.03 + radius * 2
        place = lambda x, y: (s + (x - width / 2) * scale, front, z0 + 0.16 + (y - low) * scale)
        for part in parts:
            by_color = defaultdict(list)
            for c, line in part:
                by_color[c].append(line)
            lucky = self.dice.random() > broken
            for c, group in by_color.items():
                self.tubes(group, place, radius, NEON[c], strength * (0.75 if c == "white" else 1), 0 if lucky else 1)
        self.glow = (s, z0, tall, NEON[color], half * 2)
        return True

    def windows(self, s0, s1, z, word, size=1.0, gap=1.55):
        """Big letters behind the windows of one floor, one per window"""
        n = len(word)
        count = n * max(1, int((s1 - s0 - size) / gap + 1) // n)
        if count < n:
            return False
        start = (s0 + s1) / 2 - gap * (count - 1) / 2
        if not self.claim(start - size / 2, start + gap * (count - 1) + size / 2, 0.16, z, z + size):
            return False
        power = self.dice.uniform(0.7, 1.1)
        for k in range(count):
            key = f"window/{word}/{word[k % n]}"
            material, uv = self.picture(key)
            s = start + gap * k
            self.box(s - size / 2 - 0.03, s + size / 2 + 0.03, 0.02, 0.075, z, z + size, GREY, faces="ewtb")
            self.face(material, s - size / 2, s + size / 2, 0.08, z + 0.02, z + size - 0.02, uv, self.ids(key, power * 0.8, 0.05))
        return True

    def ticker(self, s0, s1, z, high, row, color, strength=6.0):
        """Running text of LEDs. The text comes in from the right."""
        if not self.claim(s0, s1, 0.32, z, z + high):
            return False
        self.box(s0, s1, 0.05, 0.24, z, z + high, DARK, faces="ewtbn")
        for a, b in ((z, z + 0.05), (z + high - 0.05, z + high)):
            self.box(s0, s1, 0.24, 0.30, a, b, GREY, faces="newtb")
        lamps = (s1 - s0 - 0.1) / (high - 0.1) * 16
        self.face("M_SignTicker", s0 + 0.05, s1 - 0.05, 0.25, z + 0.05, z + high - 0.05, (0, 0, lamps, 16), ((row + 0.5) / 16, strength / 10), (*color, 0))
        return True

    def screen(self, s0, s1, z0, z1, seed, color=None, out=0.55, bezel=0.22):
        """A giant LED screen in a steel frame. color: of the light that it throws on the street"""
        if not self.claim(s0, s1, out + 0.1, z0, z1, 0.15):
            return False
        w, h = s1 - s0 - 2 * bezel, z1 - z0 - 2 * bezel
        self.box(s0, s1, 0.02, out, z0, z1, DARK, faces="newtb")
        for a, b, c, d in ((s0, s1, z0, z0 + bezel), (s0, s1, z1 - bezel, z1), (s0, s0 + bezel, z0 + bezel, z1 - bezel), (s1 - bezel, s1, z0 + bezel, z1 - bezel)):
            self.box(a, b, out - 0.02, out + 0.07, c, d, DARK, faces="newtb")
        self.face("M_Screen", s0 + bezel, s1 - bezel, out + 0.012, z0 + bezel, z1 - bezel, (0, 0, 1, 1), (seed, 1.0 if w < h else 0.0), (w / 64, h / 64, 0, 0))
        # Maintenance walkway and pipes, so that it looks like a machine and not like a sticker
        self.box(s0 + 0.2, s1 - 0.2, 0.02, out + 0.35, z0 - 0.12, z0 - 0.04, GREY) if z0 > self.floor(s0, s1) + 0.3 else None
        for k in range(max(2, int(w / 3))):
            s = s0 + 0.4 + (s1 - s0 - 0.8) * k / max(1, int(w / 3) - 1)
            self.bar((s, 0.0, z0 - 0.7), (s, out + 0.28, z0 - 0.1), 0.035, GREY, 5)
        if color:
            self.light((s0 + s1) / 2, out + 0.25, (z0 + z1) / 2, 0, color, 17 * w * h, min(30, 14 + 0.1 * w * h), (w * 0.9, h * 0.9), 0.35)
        return True

    def gate(self, s, reach, z, key):
        """A sign on a steel bridge across the whole street, from this wall to the opposite one"""
        w, h = self.art[key]["size"]
        width = min(reach - 2.4, 8.6)
        high = width * h / w
        area = self.plan_area(s - 0.5, s + 0.5, 0.0, reach)
        self.city.take(area, self.ground + z - 0.6, self.ground + z + high + 3.4)
        self.filled.append((s - 0.6, s + 0.6, z - 0.6, z + high + 0.8))
        o0, o1 = (reach - width) / 2, (reach + width) / 2
        self.box(s - 0.17, s + 0.17, o0 - 0.06, o1 + 0.06, z - 0.06, z + high + 0.06, DARK)
        material, uv = self.picture(key)
        for look in (-1, 1):
            self.side(material, s + look * 0.185, o0, o1, z, z + high, uv, look, (0.4, self.strength(key, 1.1) / 10))
        # Two trusses carry it, one in front and one behind.
        steps = max(6, int(reach / 1.1))
        for side in (-0.30, 0.30):
            for up in (-0.30, high + 0.30):
                self.bar((s + side, 0, z + up), (s + side, reach, z + up), 0.055, GREY, 6)
            for k in range(steps):
                a, b = reach * k / steps, reach * (k + 1) / steps
                if b < o0 or a > o1:
                    self.bar((s + side, a, z - 0.30), (s + side, b, z + high + 0.30), 0.022, GREY, 4), self.bar((s + side, a, z + high + 0.30), (s + side, b, z - 0.30), 0.022, GREY, 4)
        for k in range(steps + 1):
            o = reach * k / steps
            for up in (-0.30, high + 0.30):
                self.bar((s - 0.30, o, z + up), (s + 0.30, o, z + up), 0.022, GREY, 4)
        for o in (0.012, reach - 0.012):
            self.box(s - 0.5, s + 0.5, o - 0.012, o + 0.012, z - 0.55, z + high + 0.55, GREY)
        for look in (-1, 1):  # colored tubes along the edges, and a fox on top
            place = lambda x, y: (s + look * 0.40, x, y)
            self.tubes([np.array(((0.3, z - 0.30), (reach - 0.3, z - 0.30)))], place, 0.022, NEON["cyan"], 13)
            self.tubes([np.array(((0.3, z + high + 0.30), (reach - 0.3, z + high + 0.30)))], place, 0.022, NEON["magenta"], 13)
            for color, line in DRAWINGS["fox"]:
                self.tubes([line], lambda x, y: (s + look * 0.10, reach / 2 + (x - 0.5) * 2.3, z + high + 0.50 + y * 2.3), 0.036, NEON[color], 9 if color != "white" else 5)
        for o in (-0.75, 0.75):
            self.bar((s, reach / 2 + o, z + high + 0.3), (s, reach / 2 + o * 0.6, z + high + 2.0), 0.03, DARK, 5)
        self.light(s, reach / 2, z - 0.7, 0, (1, 0.45, 0.75), 260, 12, (0.5, 0.5), 0.5)
        self.lights[-1]["turn"] = [-90, round(self.f["yaw"], 1), 0]

    def garland(self, s, reach, z, key, high=0.52):
        """Paper lanterns on a cable across the street"""
        count = max(3, int(reach / 1.15))
        sag = reach * 0.045
        area = self.plan_area(s - 0.3, s + 0.3, 0.0, reach)
        if not self.city.free(area.buffer(-0.02), self.ground + z - 1.2, self.ground + z + 0.1, self.f["building"], True):
            return False
        self.city.take(area, self.ground + z - 1.2, self.ground + z + 0.1)
        self.filled.append((s - 0.3, s + 0.3, z - 0.3, z + 0.3))
        hang = lambda o: z - sag * (1 - (2 * o / reach - 1) ** 2)
        ends = np.linspace(0, reach, count + 1)
        for a, b in zip(ends, ends[1:]):
            self.bar((s, a, hang(a)), (s, b, hang(b)), 0.011, DARK, 4)
        for o in (0.0, reach):
            self.box(s - 0.06, s + 0.06, o - 0.03, o + 0.03, z - 0.08, z + 0.08, GREY)
        for o in (ends[1:] + ends[:-1]) / 2:
            # The writing is on two sides, for both directions of the street.
            self.lantern(s, o, hang(o) - high - 0.16, high, key, math.pi / 2 + self.dice.uniform(-0.35, 0.35), 0.03)
        return True

    def roof(self, s0, s1, key, back=0.9, lift=0.9):
        """A billboard on a steel frame on the roof"""
        w, h = self.art[key]["size"]
        width = s1 - s0
        high = width * h / w
        z0 = max(self.tops[(self.steps >= s0) & (self.steps <= s1)].max(), 6) + lift
        o = -back
        area = self.plan_area(s0, s1, o - 1.8, o + 0.3)
        own = self.city.shapes[self.f["building"]]
        if own.intersection(area).area < area.area * 0.93 or not self.city_free_roof(area, z0):
            return False
        self.city.take(area, self.ground + z0 - 1, self.ground + z0 + high)
        material, uv = self.picture(key)
        self.box(s0 - 0.08, s1 + 0.08, o - 0.18, o, z0 - 0.08, z0 + high + 0.08, DARK, faces="nsewtb")
        self.face(material, s0, s1, o + 0.015, z0, z0 + high, uv, (0.5, self.strength(key, 0.55) / 10))
        posts = max(3, int(width / 2.2) + 1)
        for k in range(posts):
            s = s0 + 0.3 + (width - 0.6) * k / (posts - 1)
            self.box(s - 0.06, s + 0.06, o - 0.32, o - 0.18, z0 - lift - 0.3, z0 + high, GREY, faces="nsew")
            self.box(s - 0.05, s + 0.05, o - 1.7, o - 1.6, z0 - lift - 0.3, z0 + high * 0.72, GREY, faces="nsew")
            for a, b in ((0.0, 0.45), (0.45, 0.72), (0.72, 0.45)):
                self.bar((s, o - 0.25, z0 + high * a), (s, o - 1.65, z0 + high * b), 0.035, GREY, 4)
            if k:
                q = s0 + 0.3 + (width - 0.6) * (k - 1) / (posts - 1)
                self.bar((q, o - 1.65, z0 - lift), (s, o - 1.65, z0 + high * 0.7), 0.03, GREY, 4), self.bar((s, o - 1.65, z0 - lift), (q, o - 1.65, z0 + high * 0.7), 0.03, GREY, 4)
        for h in (0.0, 0.36, 0.72):
            self.box(s0, s1, o - 1.72, o - 1.64, z0 + high * h, z0 + high * h + 0.08, GREY)
        # Lamps on arms light it from below
        for k in range(max(2, int(width / 2.6))):
            s = s0 + width * (k + 0.5) / max(2, int(width / 2.6))
            self.bar((s, o, z0 - 0.05), (s, o + 0.75, z0 - 0.35), 0.022, DARK, 4)
            self.box(s - 0.16, s + 0.16, o + 0.62, o + 0.84, z0 - 0.42, z0 - 0.32, DARK, faces="nsewb")
            self.mesh.quad("M_Neon", self.at(s - 0.13, o + 0.82, z0 - 0.318), self.at(s + 0.13, o + 0.82, z0 - 0.318), self.at(s + 0.13, o + 0.64, z0 - 0.318), self.at(s - 0.13, o + 0.64, z0 - 0.318), None, (0.2, 0.45), (1, 0.9, 0.75, 0))
        return True

    def city_free_roof(self, area, low):
        f = self.f["building"]
        return not any(j != f and self.city.plan["buildings"][j]["top"] > low and self.city.shapes[j].intersects(area) for j in self.city.tree.query(area))


def sweep(mesh, material, points, radius, sides, ids, tint):
    """A round tube along a line, with bent corners instead of gaps"""
    keep = np.concatenate(([True], np.linalg.norm(np.diff(points, axis=0), axis=1) > 1e-4))
    p = points[keep]
    if len(p) < 2:
        return
    closed = len(p) > 3 and np.linalg.norm(p[0] - p[-1]) < radius
    d = np.diff(p, axis=0)
    d /= np.linalg.norm(d, axis=1, keepdims=True)
    along = np.vstack((d[:1], d[:-1] + d[1:], d[-1:]))
    if closed:
        along[0] = along[-1] = d[0] + d[-1]
    length = np.linalg.norm(along, axis=1, keepdims=True)
    along = np.where(length > 0.2, along / np.maximum(length, 1e-9), np.vstack((d, d[-1:])))
    # All lines lie nearly flat on the wall, so the direction out to the street is a good second axis.
    u = np.array((1.0, 0.0, 0.0)) - along * along[:, :1]
    bad = np.linalg.norm(u, axis=1) < 0.05
    u[bad] = np.array((0, 1.0, 0)) - along[bad] * along[bad, 1:2]
    u /= np.linalg.norm(u, axis=1, keepdims=True)
    v = np.cross(along, u)
    turn = np.linspace(0, 2 * math.pi, sides, endpoint=False)
    out = np.cos(turn)[None, :, None] * u[:, None] + np.sin(turn)[None, :, None] * v[:, None]
    ring_points = (p[:, None] + out * radius).reshape(-1, 3)
    n = len(p)
    triangles = []
    for j in range(n - 1):
        for i in range(sides):
            a, b, c, e = j * sides + i, j * sides + (i + 1) % sides, (j + 1) * sides + (i + 1) % sides, (j + 1) * sides + i
            triangles += [(a, b, c), (a, c, e)]
    mesh.add(material, ring_points, out.reshape(-1, 3), (0, 0), triangles, ids, tint)
    mesh._face_outward(material, len(ring_points), triangles)


# ---- Where everything goes ----

class Signs:
    def __init__(self):
        self.plan = base.load()
        self.art = json.loads((BUILD / "art.json").read_text())
        self.city = City(self.plan)
        self.keys = defaultdict(list)
        for key in self.art:
            self.keys[key.split("/")[0]].append(key)
        self.fronts = [Front(f, self.city, self.art) for f in front_list.make_fronts(self.plan) if f["near"] < 385]
        self.dice = random.Random(4649)
        self.bags = {}
        self.screens = 0

    def draw(self, kind, dice):
        """The next picture of a kind. Each one comes once before any of them repeats."""
        bag = self.bags.setdefault(kind, [])
        if not bag:
            bag.extend(self.keys[kind])
            self.dice.shuffle(bag)
        return bag.pop()

    def busy(self, front):
        """0 to 1: how many signs belong there"""
        p = Point(front.middle)
        far = SHOPPING.distance(p)
        value = front.f["rank"]
        if front.f["near"] < 95:
            value = max(value, 0.9)
        if far < 11:
            value = max(value, 1.0 - SHOPPING.project(p) / 420)
        return value

    def find(self, x, y, yaw):
        """The front next to a point that looks in a direction, for the places that are planned by hand"""
        best = min(self.fronts, key=lambda f: math.hypot(f.middle[0] - x, f.middle[1] - y) + abs((f.f["yaw"] - yaw + 180) % 360 - 180) * 0.4)
        assert math.hypot(best.middle[0] - x, best.middle[1] - y) < 12, f"no front near {x}, {y}"
        return best

    def tower(self, building, x, y, yaw):
        """A wall high up that has no street below it, as a front of its own"""
        best = None
        for rings in self.plan["buildings"][building]["wall"]:
            w = np.array(rings[0])
            n = sum(np.cross(p, q) for p, q in zip(w, np.roll(w, -1, 0)))
            turn = math.degrees(math.atan2(n[1], n[0]))
            far = math.dist(w[:, :2].mean(0), (x, y)) + abs((turn - yaw + 180) % 360 - 180)
            if best is None or far < best[0]:
                best = (far, w, turn)
        far, w, turn = best
        assert far < 8, f"no wall of house {building} near {x}, {y}"
        out = np.array((math.cos(math.radians(turn)), math.sin(math.radians(turn))))
        right = np.array((out[1], -out[0]))
        s = w[:, :2] @ right
        a = out * (w[:, :2] @ out).max() + right * s.min()
        length = float(np.ptp(s))
        low = float(w[:, 2].min())
        f = Front({"building": building, "a": tuple(a), "b": tuple(a + right * length), "out": tuple(out), "yaw": turn, "length": length, "kind": "tower", "za": low, "zb": low, "top": float(w[:, 2].max()), "rank": 0.0,
                   "near": math.dist((x, y), (0, 0)), "units": [{"id": f"tower{building}_{round(turn) % 360}_0", "s0": 0, "s1": length, "seed": 0}]}, self.city, self.art)
        self.fronts.append(f)
        return f

    def giant(self, f, width, high, z, s=0.5, color=None):
        """A screen on a chosen front. s: middle, 0 to 1 along the front"""
        width = min(width, f.length - 0.3)
        middle = min(max(f.length * s, width / 2 + 0.1), f.length - width / 2 - 0.1)
        z = max(z, f.floor(middle - width / 2, middle + width / 2) + 0.05)
        high = min(high, f.top(middle - width / 2, middle + width / 2) - z - 0.3)
        self.screens += 1
        assert high > 3 and f.screen(middle - width / 2, middle + width / 2, z, z + high, (self.screens * 0.618) % 1, color), f"no room for screen {self.screens}"

    def landmarks(self):
        """Everything that is planned by hand: the giant screens, the station, the corporation's tower, the gate of the shopping street"""
        find, pink, blue, cyan, violet, amber = self.find, (1, 0.28, 0.62), (0.30, 0.45, 1), (0.25, 0.85, 1), (0.62, 0.38, 1), (1, 0.62, 0.30)
        # Northwest corner of the crossing, the highest one
        self.giant(find(29, -12, 173), 12.4, 24, 10.5, 0.52, blue)
        self.giant(find(40, -1, 102), 17.5, 9.2, 20.0, 0.5, pink)
        self.giant(find(35, -27, -136), 9.5, 19, 8.0, 0.35, violet)
        # North corner
        self.giant(find(15, 26, -136), 9.0, 17.5, 8.5, 0.5, pink)
        self.giant(find(11, 37, -175), 15.2, 8.0, 25.0, 0.5, cyan)
        # West: the tip of the triangle and its long side
        self.giant(find(28, -40, 102), 5.7, 11.0, 9.0, 0.5, cyan)
        self.giant(find(23, -56, 174), 19.0, 9.9, 13.0, 0.62, violet)
        self.giant(find(42, 26, -78), 14.0, 7.4, 23.4, 0.42, blue)
        # Southwest corner
        self.giant(find(-16, -47, 50), 10.5, 20.5, 7.5, 0.5, cyan)
        self.giant(find(-38, -46, 101), 21.0, 10.9, 14.0, 0.62, pink)
        # Up the wide street, and behind the railway
        self.giant(find(72, 5, 102), 15.0, 7.9, 14.0, 0.35, amber)
        self.giant(find(19, 83, -89), 15.0, 7.9, 30.0, 0.5, violet)
        self.giant(find(22, -88, -170), 12.0, 6.4, 14.0, 0.5, blue)
        # The gate of the shopping street, and the long house at the station
        self.giant(find(42, -51, 45), 11.0, 6.0, 11.0, 0.2, amber)
        self.giant(find(-69, -24, -7), 18.0, 9.4, 7.5, 0.72, blue)
        # High above the roofs
        self.giant(self.tower(573, -99, -61, -10), 13.6, 27.0, 28.0)
        self.giant(self.tower(573, -90, -92, 159), 24.0, 12.4, 44.0)

        for x, y, yaw, width in ((-20, 50, 0, 9.0), (-42, 46, -96, 11.0)):
            f = find(x, y, yaw)
            f.panel(f.length * (0.5 if width < 10 else 0.3), 7.2, "once/station", width, 0.4, 0, NEON["green"])

        for x, y, yaw in ((-112, 181, -113), (-154, 166, -23), (-135, 126, 67), (-94, 140, 157)):
            f = self.tower(2892, x, y, yaw)
            top = f.top(0, f.length)
            f.panel(f.length / 2 - 18, top - 17, "once/logo", 13.0, 0.6, 0)
            f.panel(f.length / 2 + 8, top - 14.5, "once/kurokawa", 36.0, 0.6, 0)
        for x, y, yaw in ((-112, 181, -113), (-94, 140, 157)):  # above the entrances at the plaza
            f = find(x, y, yaw)
            f.panel(f.length / 2, f.floor(0, f.length) + 1.2, "once/kurokawa", 9.0, 0.35, 0, NEON["red"])

        # Running text, mostly under the screens
        for x, y, yaw, part, width, z, high, row, color in ((40, -1, 102, 0.5, 17.5, 18.6, 1.1, 0, "amber"), (11, 37, -175, 0.5, 15.2, 23.5, 1.1, 1, "red"), (-38, -46, 101, 0.62, 21.0, 12.4, 1.3, 2, "cyan"),
                                                            (23, -56, 174, 0.62, 19.0, 11.5, 1.2, 3, "amber"), (72, 5, 102, 0.35, 15.0, 12.6, 1.1, 4, "green"), (-69, -24, -7, 0.25, 22.0, 9.0, 1.3, 5, "amber"),
                                                            (59, -51, -136, 0.5, 14.0, 7.6, 0.8, 6, "red"), (-20, 50, 0, 0.5, 11.0, 5.2, 0.8, 7, "green")):
            f = find(x, y, yaw)
            if not f.ticker(max(0.1, f.length * part - width / 2), min(f.length - 0.1, f.length * part + width / 2), z, high, row, NEON[color]):
                print("no room for the running text at", x, y)
        # Large neon: x, y and direction of the front, place along it (0 to 1), height above the street, drawing, size, color, writing
        for x, y, yaw, part, z, drawing, high, color, text in ((42, 26, -78, 0.22, 17.5, "bowl", 6.4, "red", None), (42, 26, -78, 0.62, 15.0, "cat", 5.0, "pink", None), (40, -1, 102, 0.5, 14.8, "note", 3.2, "cyan", "シングフォグ"),
                                                               (-38, -46, 101, 0.13, 17.0, "arrow", 5.6, "amber", None), (36, -76, 96, 0.35, 16.0, "fish", 5.2, "cyan", None), (36, -76, 96, 0.75, 13.5, "mic", 4.6, "magenta", None),
                                                               (59, -51, -136, 0.5, 10.6, "glass", 3.4, "green", None), (76, 33, -79, 0.5, 15.0, "moon", 5.0, "yellow", None), (72, 5, 102, 0.78, 14.5, "fox", 5.4, "orange", None),
                                                               (36, 46, 93, 0.5, 18.0, "torii", 5.5, "red", None), (8, 87, 179, 0.5, 20.0, "umbrella", 5.0, "violet", None)):
            f = find(x, y, yaw)
            if not f.neon(f.length * part, z, text, drawing, high if not text else high * 0.8, color, wide=f.length * 0.8, broken=0, strength=13):
                print("no room for the neon", drawing, "at", x, y)

        f = find(42, -51, 45)
        s, reach = self.across(f, 1.5, 9.0)
        f.gate(s, reach, f.floor(s, s) + 1.5, "once/street")
        # Lanterns across the shopping street, from house to house
        last = SHOPPING.project(Point(f.world(s, 0, 0)[:2]))
        for front in sorted((q for q in self.fronts if SHOPPING.distance(Point(q.middle)) < 9), key=lambda q: SHOPPING.project(Point(q.middle))):
            along = SHOPPING.project(Point(front.middle))
            if along - last < 13 or front.length < 3:
                continue
            s, reach = self.across(front, front.length * 0.4, front.length * 0.6)
            z = front.floor(s, s) + 2.6 + 0.8 * self.dice.random()
            if 4 < reach < 14 and front.top(s, s) > z + 0.4 and front.garland(s, reach, z, self.draw("lantern", self.dice)):
                last = along

    def across(self, f, s0, s1):
        """Where a street is narrowest in front of a house, and how wide it is there"""
        best = (99.0, s0)
        for s in np.linspace(s0, s1, 12):
            a = Point(f.world(s, 0.05, 0)[:2])
            line = LineString([a, f.world(s, 25, 0)[:2]])
            for j in self.city.tree.query(line):
                shape = self.city.shapes[j]
                if self.plan["buildings"][j]["top"] > f.ground + 9 and shape.intersects(line):
                    best = min(best, (shape.intersection(line).distance(a) + 0.05, s))
        return best[1], best[0]

    def fill(self, f):
        """All other signs of one front"""
        busy, length = self.busy(f), f.length
        height = f.top(0, length)
        if height < LOWEST + 1.2 or busy < 0.16 or (busy < 0.45 and (f.f["near"] > 170 or length < 4) and f.dice.random() < 0.55):
            return
        broken = 0.03 + 0.22 * max(0, 0.5 - busy)
        self.stacks(f, busy, length, height, broken)
        self.boards(f, busy, length, height, broken)
        self.small_things(f, busy, length, height, broken)

    def stacks(self, f, busy, length, height, broken):
        """What sticks out from the wall. Narrow houses have one stack at an end, long ones several."""
        dice = f.dice
        places = [0.35, length - 0.35] if dice.random() < 0.5 else [length - 0.35, 0.35]
        if length < 15:
            places = places[:2 if busy > 0.7 and length > 5 else 1]
        else:
            step = 4.6 + 10 * (1 - busy)
            places += list(np.arange(step, length - 3, step) + dice.uniform(-1, 1))
        for k, s in enumerate(places):
            if dice.random() > (0.35 + 0.75 * busy if k == 0 else 0.15 + 0.8 * busy ** 1.5):
                continue
            z = f.floor(s, s) + (dice.uniform(0.05, 0.5) if dice.random() < 0.62 or height < 13 else dice.uniform(1.0, 4.2))
            room = min(f.top(s, s) - z - 0.4, 7 + 22 * busy)
            if dice.random() < 0.62 or room < 4:
                width = dice.choice((0.86, 0.96, 1.06, 1.16)) if busy > 0.4 else dice.choice((0.62, 0.74, 0.86))
                cell = width * dice.choice((1.0, 1.0, 1.08, 1.18))
                count = min(int((room - 0.6) / cell), max(1, int(dice.uniform(0.45, 1.05) * (2 + 8 * busy))))
                if count > 0:
                    f.blade(s, z, [self.draw("cell", dice) for _ in range(count)], width, cell, self.draw("house", dice) if count > 2 else None, broken=broken)
            else:
                key = self.draw("tall" if dice.random() < 0.72 else "word", dice)
                w, h = self.art[key]["size"]
                width = min(FARTHEST - 0.28, dice.uniform(0.8, 1.3) if busy > 0.4 else dice.uniform(0.55, 0.85), room * w / h)
                if width > 0.45:
                    f.tall(s, z, key, width, broken=broken)

    def boards(self, f, busy, length, height, broken):
        """What lies flat on the wall: boards above each shop, high banners of light, more boards higher up"""
        dice, low = f.dice, f.floor(0, length)
        halo = lambda key, share: names.linear(f.accent(key)) if dice.random() < share else None
        for u in f.f["units"]:
            s, w = (u["s0"] + u["s1"]) / 2, u["s1"] - u["s0"]
            if dice.random() < 0.20 + 0.5 * busy:
                key = self.draw("panel", dice)
                f.panel(s, f.floor(u["s0"], u["s1"]) + dice.uniform(0.08, 0.35), key, min(w * dice.uniform(0.62, 0.9), 5.6), broken=broken, halo=halo(key, 0.3))
            elif dice.random() < 0.30:
                f.lanterns(s - min(w * 0.42, 2.2), s + min(w * 0.42, 2.2), self.draw("lantern", dice), dice.uniform(0.5, 0.75), broken)
            if busy > 0.35 and dice.random() < 0.10 + 0.22 * busy:
                self.glow_writing(f, s, dice, w, broken, busy)
        if height > 13 and length > 6:
            for _ in range(int(length / 11 * busy + dice.random())):
                key = self.draw("tall", dice)
                width = dice.uniform(1.5, 2.6) if busy > 0.6 else dice.uniform(1.0, 1.6)
                high = width * self.art[key]["size"][1] / self.art[key]["size"][0]
                for _ in range(6):  # not every place is free
                    z = dice.uniform(low + 2.2, low + 13)
                    if z + high + 0.6 < height and f.panel(dice.uniform(width, length - width), z, key, width, 0.3, broken, halo(key, 0.5)):
                        break
        if height > 11 and busy > 0.45:
            for _ in range(int(length / 7 * busy + dice.random())):
                key, width = self.draw("panel", dice), dice.uniform(2.6, 5.8)
                for _ in range(6):
                    if width < length - 1 and f.panel(dice.uniform(width / 2 + 0.3, length - width / 2 - 0.3), low + dice.uniform(2.5, min(height - 8, 17)), key, width, broken=broken, halo=halo(key, 0.2)):
                        break
        if 9 < height < 48 and length > 9 and dice.random() < busy * 0.6:
            width = min(length - 1.5, dice.uniform(8, 15))
            middle = dice.uniform(width / 2 + 0.5, length - width / 2 - 0.5)
            f.roof(middle - width / 2, middle + width / 2, self.draw("board", dice))

    def small_things(self, f, busy, length, height, broken):
        """Letters in the windows, round signs, running text"""
        dice, low = f.dice, f.floor(0, length)
        for level in range(1, 6):
            z = low + 0.6 + 3.3 * level
            if z + 1.2 < height and dice.random() < 0.10 + 0.22 * busy:
                f.windows(0.8, min(length - 0.8, 14), z, dice.choice(list(sign_art.WINDOW_WORDS)), dice.uniform(0.85, 1.15))
        for u in f.f["units"]:
            if dice.random() < 0.18 + 0.30 * busy:
                r = dice.uniform(0.34, 0.56)
                f.disc(dice.uniform(u["s0"] + 0.3, u["s1"] - 0.3), f.floor(u["s0"], u["s1"]) + r + dice.uniform(0.05, 0.9), self.draw("disc", dice), r, broken)
        if length > 6 and busy > 0.5 and dice.random() < 0.5:
            width = min(length - 0.4, dice.uniform(6, 14))
            for _ in range(8):
                s = dice.uniform(0.2, length - width - 0.2)
                if f.ticker(s, s + width, low + dice.uniform(0.1, min(12, height - 7)), dice.choice((0.7, 0.9, 1.1)), dice.randrange(16), NEON[dice.choice(("amber", "red", "green", "cyan"))]):
                    break

    def glow_writing(self, f, s, dice, w, broken, busy):
        """One neon sign: a brand's name and drawing"""
        brand = dice.choice([b for b in names.BRANDS if b.kind in KIND_DRAWINGS])
        drawing = OWN_DRAWINGS.get(brand.id, KIND_DRAWINGS[brand.kind])
        pairs = [("pink", "cyan"), ("red", "white"), ("orange", "yellow"), ("cyan", "magenta"), ("green", "white"), ("violet", "pink"), ("blue", "white"), ("amber", "red")]
        first, second = dice.choice(pairs)
        z = f.floor(s, s) + dice.uniform(1.0, 5.5)
        name = brand.japanese.replace(" ", "")
        way = dice.random()
        if way < 0.35:
            f.neon(s, z, drawing=drawing, high=dice.uniform(1.1, 2.0), color=first, broken=broken)
        elif way < 0.7 and len(name) < 8:
            f.neon(s, z, name, drawing if dice.random() < 0.6 else None, dice.uniform(0.5, 0.85), first, second, wide=w * 0.92, broken=broken, sub=brand.latin if dice.random() < 0.5 else None)
        elif len(name) < 7:
            f.neon(s, z, name, None, dice.uniform(0.6, 1.0), first, second, brand.font if brand.font in ("dela", "potta", "rocknroll", "maru", "reggae") else "dela", "outline", wide=w * 0.92, broken=broken)
        else:
            f.neon(s, z, brand.latin, None, dice.uniform(0.45, 0.8), first, second, "tiltneon", "stroke", wide=w * 0.92, broken=broken)

    def lamps(self):
        """Real lights only for the largest signs. The surfaces themselves light the rest."""
        lights = [l for f in self.fronts for l in f.lights]
        offers = []
        most = 205
        for f in self.fronts:
            glow = getattr(f, "glow", None)
            if glow:
                s, z0, high, color, reach = glow
                offers.append((f.f["near"] / (0.4 + self.busy(f)) / (1 + high * 0.15), f, glow))
        offers.sort(key=lambda o: o[0])
        for _, f, (s, z0, high, color, width) in offers:
            place = Point(f.world(s, 2.1, 0)[:2])
            # A lamp next to a wall would only burn a white spot into it.
            space = min((self.city.shapes[j].distance(place) for j in self.city.tree.query(place.buffer(4))), default=4)
            if space < 1.7 or len(lights) >= most:
                continue
            before = len(f.lights)
            f.light(s, 2.1, z0 + min(high / 2, 3), 0, color, (60 + 20 * min(high, 8)) * min(space / 2, 1.4), 12, (min(1.0, width), min(high, 5)), 0.5)
            lights += f.lights[before:]
        return lights

    def write(self):
        folder = BUILD / "meshes"
        folder.mkdir(exist_ok=True)
        items, triangles, names_now = [], 0, set()
        for f in self.fronts:
            if not f.mesh.parts:
                continue
            name = f"SM_Signs_{f.f['units'][0]['id'].rsplit('_', 1)[0]}"
            f.mesh.save(folder / f"{name}.glb", name)
            names_now.add(name)
            triangles += f.mesh.triangle_count()
            x, y = f.f["a"]
            items.append({"mesh": f"/Game/City/Signs/{name}", "at": [[round(x * 100, 2), round(y * 100, 2), round(f.ground * 100, 2), round(f.f["yaw"], 4), 1]], "collision": False, "shadow": True})
        for old in folder.glob("*.glb"):
            if old.stem not in names_now:
                old.unlink()
        lights = self.lamps()
        (BUILD / "place.json").write_text(json.dumps({"meshes": items, "lights": lights}))
        print("meshes", len(items), "triangles", triangles, "lights", len(lights), "size %.1f MB" % (sum(p.stat().st_size for p in folder.glob("*.glb")) / 1e6))


def main():
    signs = Signs()
    signs.landmarks()
    for f in signs.fronts:
        if f.f["kind"] != "tower":
            signs.fill(f)
    signs.write()


if __name__ == "__main__":
    main()
