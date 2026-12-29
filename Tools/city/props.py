"""Where all the street furniture stands. Writes neon-assets/build/props/place.json for Unreal (see neon.place).

    neon-assets/tools/venv/bin/python Tools/city/props.py [picture.png]     (about 20 seconds; with a name it also draws a plan)

It works on a picture of the city with 25 cm per point: road, sidewalk, buildings and what already stands there. A thing is only
placed if its whole footprint is free, if nobody has to step on the road, and if 1.6 m stay free to walk past it.
Meters, x north, y east, yaw 0 = north, 90 = east. The front of every prop looks along its yaw.
"""
import json
import math
import random
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from scipy.spatial import cKDTree
from shapely.geometry import Point, Polygon, box
from shapely.ops import unary_union

import base
import fronts
import graph
from prop_meshes import BLACK, OUT, WIRES, Kit, cable

HALF = 480.0  # the city that can be driven ends here
EDGE = 500.0
CELL = 0.25
LIGHTS = 240  # real lamps in the streets
FREE = 1.6  # meters that stay free on every sidewalk
CITY = Path(__file__).resolve().parents[2] / "Content/City/city.json"
MESHES = "/Game/City/Props/"

FOX = graph.PLACES["FoxStatue"][:2]
SHOPPING = graph.PEDESTRIAN  # the shopping street and its alleys, for people only

ROAD, WALK, ISLAND, HOUSE = 1, 2, 3, 4  # what the ground is, 0 is a yard

# Farther away than this (meters) a prop isn't drawn. Tall and glowing things have no limit.
FAR = {"SM_GuardRail": 200, "SM_Bollard": 120, "SM_AcWall": 150, "SM_AcWallRusted": 150, "SM_TrashPile": 100, "SM_CrateStack": 100, "SM_Bicycle": 120, "SM_BicycleFallen": 100, "SM_Scooter": 130,
       "SM_LeavesA": 80, "SM_LeavesB": 80, "SM_Planter": 200, "SM_Bench": 120, "SM_PostBox": 150, "SM_NewsBox": 120, "SM_GasPipes": 160, "SM_Meters": 120, "SM_DuctRound": 200, "SM_UmbrellaStand": 60,
       "SM_PhoneBox_Glass": 60, "SM_BusShelter_Glass": 80, "SM_Koban_Glass": 80, "SM_SubwayEntrance_Glass": 80, "SM_SteamVent": 90, "SM_SteamVent_Glass": 90, "SM_metal_trash_can": 90,
       "SM_metal_trash_can_rust": 90, "SM_cardboard_box_01": 80, "SM_plastic_crate_02": 80, "SM_trashbag": 90, "SM_utility_box_01": 120, "SM_utility_box_02": 120, "SM_planter_box_01": 100,
       "SM_modular_electric_cables": 100, "SM_security_camera_01": 60, "SM_street_lamp_02": 140}


def direction(yaw):
    return np.array((math.cos(math.radians(yaw)), math.sin(math.radians(yaw))))


def angle(d):
    return math.degrees(math.atan2(d[1], d[0]))


class Town:
    """The picture of the ground, and everything that was placed on it."""

    def __init__(self, plan):
        self.plan, self.ground = plan, plan["ground"]
        self.areas = graph.make_areas(plan)
        self.kind = self.draw([(ROAD, self.areas["road"]), (WALK, self.areas["sidewalk"]), (ISLAND, self.areas["island"]), (HOUSE, unary_union([b["shape"] for b in plan["buildings"]]))])
        # Below bridges and railways nothing tall can stand.
        high = []
        for o in plan["objects"]:
            if o["kind"] == "Bridge":
                for rings in o["polygons"]:
                    p = np.array(rings[0])
                    if p[:, 2].min() - self.ground.height(p[:, 0].mean(), p[:, 1].mean()) > 2.5:
                        shape = Polygon(p[:, :2])
                        if shape.is_valid and shape.area > 0.5:
                            high.append(shape)
        self.roofed = self.draw([(1, unary_union(high).buffer(0.8))]) > 0
        self.taken = np.zeros_like(self.kind, bool)  # something stands here
        self.keep = np.zeros_like(self.kind, bool)  # has to stay free: crosswalks, doors
        self.meshes = defaultdict(list)
        self.data = {}
        self.lights = []
        self.lit = []  # where the avenue lamps with real light stand
        self.count = defaultdict(int)

    @staticmethod
    def draw(shapes):
        size = int(EDGE * 2 / CELL)
        image = Image.new("L", (size, size))
        pen = ImageDraw.Draw(image)
        for value, shape in shapes:
            for part in base.only_areas(shape).geoms:
                pen.polygon([((x + EDGE) / CELL, (y + EDGE) / CELL) for x, y, *_ in part.exterior.coords], fill=value)
                for hole in part.interiors:
                    # A hole gets back what was below. Holes in one kind of ground are filled by the next kind anyway.
                    pen.polygon([((x + EDGE) / CELL, (y + EDGE) / CELL) for x, y, *_ in hole.coords], fill=0)
        return np.asarray(image).T.copy()

    def cells(self, points):
        i = np.floor((np.asarray(points) + EDGE) / CELL).astype(int)
        return np.clip(i[..., 0], 0, self.kind.shape[0] - 1), np.clip(i[..., 1], 0, self.kind.shape[1] - 1)

    def at(self, points, layer=None):
        return (self.kind if layer is None else layer)[self.cells(points)]

    def footprint(self, x, y, yaw, size, grow=0.0):
        """Points on a grid below a box. size along the front's direction and across, or (min, max) pairs"""
        (x0, x1), (y0, y1) = (s if isinstance(s, tuple) else (-s / 2, s / 2) for s in size)
        u, v = np.meshgrid(np.arange(x0 - grow + 0.06, x1 + grow, 0.12), np.arange(y0 - grow + 0.06, y1 + grow, 0.12), indexing="ij")
        d = direction(yaw)
        side = np.array((-d[1], d[0]))
        return np.array((x, y)) + u.reshape(-1, 1) * d + v.reshape(-1, 1) * side

    def free(self, x, y, yaw, size, on=(WALK, ISLAND), grow=0.05, tall=False):
        if max(abs(x), abs(y)) > HALF + 6:
            return False
        p = self.footprint(x, y, yaw, size, grow)
        cells = self.cells(p)
        return bool(np.isin(self.kind[cells], on).all() and not self.taken[cells].any() and not self.keep[cells].any() and not (tall and self.roofed[cells].any()))

    def passes(self, x, y, across, size, yaw, on=(WALK, ISLAND)):
        """Is there still room to walk past a thing that would stand here? across: the direction from the curb to the wall."""
        side = np.array((-across[1], across[0]))
        mine = set(zip(*(c.tolist() for c in self.cells(self.footprint(x, y, yaw, size)))))
        far = np.arange(-9, 9, CELL / 2)
        for shift in (-0.6, 0, 0.6):
            line = np.array((x, y)) + side * shift + far[:, None] * across
            cells = self.cells(line)
            good = np.isin(self.kind[cells], on) & ~self.taken[cells]
            good &= np.array([(a, b) not in mine for a, b in zip(cells[0].tolist(), cells[1].tolist())])
            # The longest free piece that is still on this sidewalk
            best = run = 0
            for i, g in enumerate(good):
                run = run + 1 if g else 0
                if abs(far[i]) < 8:
                    best = max(best, run)
            if best * CELL / 2 < FREE:
                return False
        return True

    def height(self, x, y):
        kind = self.at((x, y))
        return self.ground.height(x, y) + (base.CURB if kind in (WALK, ISLAND) else 0.02)

    def put(self, mesh, x, y, yaw=0.0, z=None, up=0.0, scale=1.0, size=None, data=None):
        """Places a copy. size: the footprint that is taken now. up: meters above the ground"""
        z = self.height(x, y) if z is None else z
        self.meshes[mesh].append((x, y, z + up, yaw % 360, scale))
        if data is not None:
            self.data.setdefault(mesh, []).append(data)
        if size:
            self.taken[self.cells(self.footprint(x, y, yaw, size, 0.02))] = True
        self.count[mesh] += 1
        return z + up

    def light(self, kind, x, y, z, color, candela, reach, turn=(-90, 0, 0), angle=70, size=(12, 0), fog=0.6):
        self.lights.append({"kind": kind, "at": [round(v * 100, 1) for v in (x, y, z)], "turn": [round(v, 1) for v in turn], "color": list(color), "candela": candela,
                            "reach": reach * 100, "angle": angle, "size": list(size), "shadow": True, "fog": fog})

    def save(self, path):
        info = json.loads((OUT / "meshes.json").read_text())["meshes"]
        for name in list(self.meshes):  # glass and steam are meshes of their own
            if "partner" in info[name]:
                self.meshes[info[name]["partner"]] = self.meshes[name]
        meshes = []
        for name, at in sorted(self.meshes.items()):
            solid = bool(info[name]["solid"]) if name in info else False
            meshes.append({"mesh": MESHES + name, "at": [[round(x * 100, 1), round(y * 100, 1), round(z * 100, 1), round(yaw, 1), round(scale, 3)] for x, y, z, yaw, scale in at],
                           "data": self.data.get(name), "collision": solid, "shadow": info[name].get("nanite", True), "cull": FAR.get(name, 0) * 100})
        path.write_text(json.dumps({"meshes": meshes, "lights": self.lights}))


class Curb:
    """One edge of a road as a line of points every half meter, with what is on both sides. The road is on the line's one side,
    `out` points away from it."""

    def __init__(self, town, points, out, closed):
        self.points, self.out, self.closed = points, out, closed
        far = np.arange(0.15, 14, 0.25)
        inside = town.at(points[:, None] + out[:, None] * far[None, :, None])
        self.walk = np.argmax(np.concatenate((~np.isin(inside, (WALK, ISLAND)), np.ones((len(points), 1), bool)), 1), 1) * 0.25  # width of the sidewalk
        self.kind = inside[:, 1]
        solid = np.concatenate((inside == HOUSE, np.ones((len(points), 1), bool)), 1)
        self.wall = np.argmax(solid, 1) * 0.25 + 0.15  # distance to the next building
        far = np.arange(0.4, 60, 0.5)
        beyond = town.at(points[:, None] - out[:, None] * far[None, :, None])
        self.road = np.argmax(np.concatenate((beyond != ROAD, np.ones((len(points), 1), bool)), 1), 1) * 0.5
        # Degrees that the line turns within 5 m to both sides
        n = len(points)
        heading = np.unwrap(np.arctan2(out[:, 1], out[:, 0]))
        near = [heading[np.clip(np.arange(n) + k, 0, n - 1)] for k in range(-10, 11, 2)]
        self.bend = np.degrees(np.max(near, 0) - np.min(near, 0))
        self.length = n * 0.5


def make_curbs(town):
    curbs = []
    road = unary_union([town.areas["road"].buffer(0.02)])
    for part in base.only_areas(road).geoms:
        for ring in (part.exterior, *part.interiors):
            if ring.length < 12:
                continue
            n = max(8, int(ring.length / 0.5))
            t = np.linspace(0, ring.length, n, endpoint=False)
            p = np.array([ring.interpolate(s).coords[0][:2] for s in t])
            ahead = np.roll(p, -2, 0) - np.roll(p, 2, 0)
            ahead /= np.maximum(np.linalg.norm(ahead, axis=1, keepdims=True), 1e-6)
            out = np.stack((ahead[:, 1], -ahead[:, 0]), 1)
            # The road has to be behind the line.
            if (town.at(p + out * 0.6) == ROAD).mean() > (town.at(p - out * 0.6) == ROAD).mean():
                out = -out
            good = (np.abs(p) < HALF).all(1)
            # Cuts the ring where it leaves the city
            if good.all():
                curbs.append(Curb(town, p, out, True))
                continue
            start = int(np.argmin(good))
            order = np.roll(np.arange(n), -start)
            run = []
            for i in order:
                if good[i]:
                    run.append(i)
                elif len(run) > 20:
                    curbs.append(Curb(town, p[run], out[run], False))
                    run = []
                else:
                    run = []
            if len(run) > 20:
                curbs.append(Curb(town, p[run], out[run], False))
    return curbs


def keep_free(town, city):
    """Crosswalks and the place where people wait in front of them, signal poles, the paths of the pedestrians."""
    size = town.kind.shape[0]

    def rough(shapes):
        return town.draw([(1, unary_union(shapes))]) > 0

    shapes = [Polygon([(c[0] / 100, c[1] / 100) for c in w["corners"]]).convex_hull.buffer(1.4) for w in city["crosswalks"]]
    shapes += [Polygon([(h[0] / 100 + r * a, h[1] / 100 + r * b) for a, b in ((1, 1), (1, -1), (-1, -1), (-1, 1))]) for h in city["heads"] for r in (0.45,)]
    for name, at in city["places"].items():
        if name.startswith("PowerBox"):
            shapes.append(box(at[0] / 100 - 1.3, at[1] / 100 - 1.3, at[0] / 100 + 1.3, at[1] / 100 + 1.3))
    town.keep |= rough(shapes)
    image = Image.new("L", (size, size))
    pen = ImageDraw.Draw(image)
    nodes = np.array(city["walk"]["nodes"])[:, :2] / 100
    for a, b, *_ in city["walk"]["edges"]:
        pen.line([tuple((nodes[k] + EDGE) / CELL) for k in (a, b)], fill=1, width=5)
    town.paths = np.asarray(image).T > 0  # 1.2 m wide


def blocked_by_house(town, x, y, d, far):
    """Does a wall stand within `far` meters in this direction?"""
    return (town.at(np.array((x, y)) + np.arange(0, far, 0.2)[:, None] * d) == HOUSE).any()


def in_shopping(x, y):
    return SHOPPING.contains(Point(x, y))


TONES = ((1.0, 0.86, 0.66), (0.80, 0.90, 1.0), (1.0, 0.74, 0.46), (0.90, 0.95, 1.0))  # of the lamps, by street


def street_tone(city):
    """A function that tells the color of the lamps at a place: every street has its own"""
    points, owner = [], []
    for i, street in enumerate(city["streets"]):
        p = np.array(street["points"], "f8")[:, :2] / 100
        for a, b in zip(p, p[1:]):
            n = max(2, int(np.hypot(*(b - a)) / 6))
            points += list(np.linspace(a, b, n))
            owner += [i] * n
    tree = cKDTree(np.array(points))
    return lambda x, y: TONES[owner[tree.query((x, y))[1]] * 7 % 4]


def lamps(town, curbs, tone):
    """Avenue lamps along the large streets, lanterns in the shopping street. The nearest ones to the crossing come first."""
    spots = []
    for c in curbs:
        for i in range(0, len(c.points), 3):
            if c.kind[i] != WALK or c.bend[i] > 35:
                continue
            x, y = c.points[i]
            spots.append((math.hypot(x, y), c, i, in_shopping(x, y)))
    spots.sort(key=lambda s: s[0])
    stands = np.zeros((0, 3))  # x, y, side of the road as an angle
    for near, c, i, shopping in spots:
        if shopping or c.road[i] < 7.5 or c.walk[i] < 2.0:
            continue
        x, y = c.points[i] + c.out[i] * 0.62
        spacing = 25 if near < 140 else 30 if near < 300 else 52  # around the crossing the shops help, far out the road needs few but strong lamps
        if len(stands):
            far = np.hypot(stands[:, 0] - x, stands[:, 1] - y)
            same = np.cos(stands[:, 2] - math.atan2(c.out[i][1], c.out[i][0])) > 0.5
            if (far < np.where(same, spacing, spacing * 0.42)).any():
                continue
        yaw = angle(-c.out[i])
        if not town.free(x, y, yaw, (0.5, 0.5), tall=True) or not town.passes(x, y, c.out[i], (0.5, 0.5), yaw):
            continue
        d = direction(yaw)
        if town.at(np.array((x, y)) + d * 2.2, town.roofed) or blocked_by_house(town, x, y, -d, 1.4):
            continue
        z = town.put("SM_LampAvenue", x, y, yaw, size=(0.5, 0.5))
        stands = np.vstack((stands, (x, y, math.atan2(c.out[i][1], c.out[i][0]))))
        head = np.array((x, y)) + d * 2.2
        if len(town.lights) < 190:
            town.light("spot", head[0], head[1], z + 8.45, tone(x, y), 650 if near < 300 else 950, 17 if near < 300 else 18, turn=(-82, yaw + 180, 0), angle=72, size=(22, 0))
            town.lit.append((x, y))
    count = len(town.lights)
    # The shopping street and its alleys belong to the people. Lanterns stand at the walls, first left, then right.
    lanterns = np.zeros((0, 2))
    for near, c, i, shopping in sorted((s for s in shop_spots(town, curbs)), key=lambda s: s[0]):
        x, y = c.points[i] - c.out[i] * 0.45 if c.walk[i] < 0.8 else c.points[i] + c.out[i] * 0.45
        if len(lanterns) and np.hypot(*(lanterns - (x, y)).T).min() < 15.5:
            continue
        yaw = angle(-c.out[i])
        if not town.free(x, y, yaw, (0.45, 0.45), on=(WALK, ROAD), tall=True) or town.at((x, y), town.paths):
            continue
        z = town.put("SM_LampShopping", x, y, yaw, size=(0.45, 0.45))
        lanterns = np.vstack((lanterns, (x, y)))
        if len(town.lights) - count < 18:
            town.light("point", x, y, z + 4.95, (1.0, 0.70, 0.40), 62, 13, size=(16, 0))
    print("lamps", len(stands), "lanterns", len(lanterns), "lights", len(town.lights))


def shop_spots(town, curbs):
    for c in curbs:
        for i in range(0, len(c.points), 4):
            x, y = c.points[i]
            if in_shopping(x, y) and c.road[i] > 3.4 and c.bend[i] < 30:
                yield math.hypot(x, y), c, i, True


def rails(town, curbs):
    """White fences along the large streets, 2 m each, in rows with a few gaps."""
    dice = random.Random(11)
    for c in curbs:
        i, row = 0, 0
        while i + 4 < len(c.points):
            m = i + 2
            x, y = c.points[m] + c.out[m] * 0.34
            good = (c.kind[m] == WALK and c.road[i:i + 5].min() >= 9 and c.walk[i:i + 5].min() >= 2.4 and c.bend[m] < 26 and not in_shopping(x, y))
            across = c.points[i + 4] - c.points[i]
            yaw = angle(-c.out[m])
            if not good or abs(np.hypot(*across) - 2) > 0.12 or not town.free(x, y, yaw, (0.16, 2.0)):
                i, row = i + 1, 0
                continue
            if row > 14 and dice.random() < 0.12:
                i, row = i + 7, 0  # a gap to get out of a taxi
                continue
            town.put("SM_GuardRail", x, y, yaw, size=(0.12, 1.96))
            i, row = i + 4, row + 1
    print("rails", town.count["SM_GuardRail"])


def poles(town, curbs):
    """Utility poles on one side of the narrow streets. Returns the rows of poles for the cables."""
    rows = []
    stands = np.zeros((0, 2))
    order = sorted(curbs, key=lambda c: -c.length)
    dice = random.Random(5)
    for c in order:
        n = len(c.points)
        row, last = [], -999
        i = 0
        while i < n:
            x, y = c.points[i] + c.out[i] * (0.42 if c.walk[i] > 1 else 0.28)
            narrow = 2.8 <= c.road[i] < 9.5
            if not narrow or i - last < 50 or (len(stands) and np.hypot(*(stands - (x, y)).T).min() < 24):
                i += 1
                if i - last > 90 and len(row) > 0:
                    rows.append(row)
                    row = []
                continue
            yaw = angle(-c.out[i])
            on = (WALK, 0, ISLAND)
            if town.free(x, y, yaw, (0.42, 0.42), on=on, tall=True) and not town.at((x, y), town.paths) and (c.walk[i] < 1 or town.passes(x, y, c.out[i], (0.42, 0.42), yaw)):
                kind = "SM_UtilityPoleLamp" if len(row) % 2 == 0 else "SM_UtilityPolePower" if dice.random() < 0.55 else "SM_UtilityPole"
                z = town.put(kind, x, y, yaw, size=(0.42, 0.42))
                stands = np.vstack((stands, (x, y)))
                row.append((x, y, z, yaw, kind))
                last = i
                i += 50
            else:
                i += 1
        if row:
            rows.append(row)
    lit = sorted((p for r in rows for p in r if p[4] == "SM_UtilityPoleLamp"), key=lambda p: math.hypot(p[0], p[1]))
    room = LIGHTS - 32 - len(town.lights)  # the rest is for shelters, drinks machines and the edges of the map
    for x, y, z, yaw, _ in lit[:room]:
        d = direction(yaw)
        town.light("spot", x + d[0] * 1.55, y + d[1] * 1.55, z + 5.55, (0.86, 0.94, 1.0), 170, 14, turn=(-85, yaw + 180, 0), angle=74, size=(16, 0))
    print("poles", len(stands), "rows", len(rows), "with lamp", len(lit), "lights", len(town.lights))
    return rows


def cables(town, rows):
    """Cables between neighboring poles and from the poles to the houses, as a few meshes of 160 x 160 m."""
    dice = random.Random(8)
    tiles = {}

    def tile(p):
        key = tuple(min(max(int((v + HALF) // 160), 0), 5) for v in p[:2])
        if key not in tiles:
            tiles[key] = (Kit(), np.array((key[0] * 160 - 400.0, key[1] * 160 - 400.0, 0)))
        return tiles[key]

    def point(pole, x, z):
        d = direction(pole[3])
        return np.array((pole[0] + d[0] * x, pole[1] + d[1] * x, pole[2] + z))

    spans = 0
    for row in rows:
        for a, b in zip(row, row[1:]):
            far = math.hypot(a[0] - b[0], a[1] - b[1])
            line = np.linspace(a[:2], b[:2], int(far / 0.5) + 2)[1:-1]
            if not 8 < far < 48 or (town.at(line) == HOUSE).mean() > 0.04:
                continue
            spans += 1
            k, origin = tile(((a[0] + b[0]) / 2, (a[1] + b[1]) / 2))
            for x, z, r in WIRES:
                cable(k, point(a, x, z) - origin, point(b, x, z) - origin, far * (0.018 if z > 9 else 0.03) * dice.uniform(0.8, 1.25), r, sides=5 if r > 0.02 else 4, pieces=max(6, int(far / 2.5)))
        for pole in row:
            # Every pole feeds the houses around it.
            for _ in range(dice.randrange(2, 5)):
                yaw = pole[3] + dice.uniform(-115, 115)
                d = direction(yaw)
                line = np.array(pole[:2]) + np.arange(1.5, 15, 0.2)[:, None] * d
                hit = np.flatnonzero(town.at(line) == HOUSE)
                if not len(hit):
                    continue
                far = 1.5 + hit[0] * 0.2
                z = dice.choice((9.9, 6.9, 6.6, 6.4))
                k, origin = tile(pole)
                end = np.array((pole[0] + d[0] * (far + 0.15), pole[1] + d[1] * (far + 0.15), pole[2] + min(z, dice.uniform(3.6, 7.5))))
                cable(k, point(pole, 0, z) - origin, end - origin, far * 0.03, dice.choice((0.008, 0.011, 0.015)), sides=4, pieces=8)
    (OUT / "meshes").mkdir(parents=True, exist_ok=True)
    listing = json.loads((OUT / "meshes.json").read_text())
    listing["meshes"] = {n: m for n, m in listing["meshes"].items() if not n.startswith("SM_Cables_")}
    total = 0
    for (i, j), (k, origin) in sorted(tiles.items()):
        name = f"SM_Cables_{i}{j}"
        k.save(OUT / "meshes" / f"{name}.glb")
        low, high = k.bounds()
        total += k.triangle_count()
        # Rays don't need cables: they are thinner than anything a reflection could show.
        listing["meshes"][name] = {"triangles": k.triangle_count(), "low": low.round(3).tolist(), "high": high.round(3).tolist(), "slots": sorted(k.parts), "solid": [], "ray": 0}
        town.meshes[name].append((origin[0], origin[1], 0.0, 0.0, 1.0))
    (OUT / "meshes.json").write_text(json.dumps(listing, indent=1))
    print("cable spans", spans, "tiles", len(tiles), "triangles", total)


def at_wall(town, f, s, depth, width, off=0.04, on=(WALK, 0, ISLAND)):
    """Is there room for a box of this depth and width at s meters along a front? Returns x, y, yaw or None."""
    d = (np.array(f["b"]) - f["a"]) / f["length"]
    p = np.array(f["a"]) + d * s + np.array(f["out"]) * (off + depth / 2)
    return (p[0], p[1], f["yaw"]) if town.free(p[0], p[1], f["yaw"], (depth, width), on=on, grow=0.0) else None


def unit_kinds(plan):
    """What the shops package makes of every unit, as {unit id: kind}. Only its decisions run here, not the furnishing."""
    import shops

    class Nothing:
        def __init__(self, *_):
            pass

        def bake(self):
            pass

    kept = shops.KINDS, shops.dress, shops.sidewalk, shops.Shop
    shops.KINDS = {key: (lambda s: None, *row[1:]) for key, row in kept[0].items()}
    shops.dress = shops.sidewalk = lambda *_: None
    shops.Shop = Nothing
    kinds = {u["unit"]["id"]: u["kind"] for u in shops.build_units(plan, None)}
    shops.KINDS, shops.dress, shops.sidewalk, shops.Shop = kept
    return kinds


def vending_machines(town, plan_fronts, kinds):
    """Drinks machines in front of closed shops and blank walls, alone or in groups of two or three. Never in front of an open shop."""
    dice = random.Random(21)
    sorts = (("SM_VendingA", 1.2, 0.76), ("SM_VendingB", 1.06, 0.72), ("SM_VendingC", 1.34, 0.8))
    stands = np.zeros((0, 2))
    lit_groups = 0
    walls = [(f, u) for f in sorted(plan_fronts, key=lambda f: f["near"]) if f["near"] < HALF for u in f["units"] if u["s1"] - u["s0"] > 1.5 and kinds.get(u["id"], "none") in ("shutters", "service", "none", "snack")]
    for f, u in walls:
        along = (np.array(f["b"]) - f["a"]) / f["length"]
        p = np.array(f["a"]) + along * (u["s0"] + u["s1"]) / 2
        near = math.hypot(*p)
        if len(stands) and np.hypot(*(stands - p).T).min() < (15 if near < 150 else 24 if near < 300 else 40):
            continue
        for count in dice.choice(((3, 2, 1), (2, 1), (2, 1), (1,))):
            group = dice.sample(sorts, count)
            wide = sum(k[1] for k in group)
            if wide > u["s1"] - u["s0"] - 0.1:
                continue
            begin = dice.choice((u["s0"] + 0.05, u["s1"] - wide - 0.05))
            spots, t = [], begin
            for name, width, depth in group:
                spot = at_wall(town, f, t + width / 2, depth, width - 0.06)
                if spot is None or town.at(spot[:2], town.paths) or (town.at(spot[:2]) == WALK and not town.passes(spot[0], spot[1], np.array(f["out"]), (depth, width), spot[2])):
                    break
                spots.append((name, spot, depth, width))
                t += width
            if len(spots) < count:
                continue
            for name, spot, depth, width in spots:
                town.put(name, *spot, size=(depth, width - 0.06))
            lit_groups += 1
            if len(town.lights) < LIGHTS - 12 and (near > 330 or lit_groups % 3 == 0):  # they light the street in front of them
                m, d = np.mean([q[1][:2] for q in spots], 0), np.array(f["out"])
                front = m + d * (max(q[2] for q in spots) / 2 + 0.06)
                town.light("rect", *front, town.height(*m) + 1.15, (0.84, 0.93, 1.0) if spots[0][0] == "SM_VendingA" else (1.0, 0.88, 0.72), round(13 * count ** 0.7), 6.5, turn=(-14, f["yaw"], 0), size=(round(wide * 88), 120), fog=0.4)
            # People stand in front of it.
            town.keep[town.cells(town.footprint(*spots[0][1], (0.5, 0.5)) + np.array(f["out"]) * 0.8)] = True
            stands = np.vstack((stands, p))
            break
    print("vending machines", sum(town.count[k[0]] for k in sorts), "in", len(stands), "groups")


def back_walls(town, plan_fronts):
    """What hangs on the walls of the alleys: air conditioners, ducts, pipes, cables. In rows, like somebody fitted them floor by floor."""
    dice = random.Random(31)
    for f in plan_fronts:
        if f["near"] > HALF or f["wide"] > 9 or f["rank"] > 0.45 or f["length"] < 4:
            continue
        d = (np.array(f["b"]) - f["a"]) / f["length"]
        high = f["top"] - f["z"]
        if f["near"] > 330 and dice.random() < 0.6:
            continue

        def wall(name, s, up, off=0.0):
            p = np.array(f["a"]) + d * s + np.array(f["out"]) * off
            z = f["za"] + (f["zb"] - f["za"]) * s / f["length"]
            town.put(name, p[0], p[1], f["yaw"], z=z, up=up)

        used = []
        for side in range(2):
            if dice.random() < 0.55:
                s = 0.75 if side == 0 else f["length"] - 0.75
                kind = "SM_AcWallRusted" if dice.random() < 0.4 else "SM_AcWall"
                for floor in range(min(int((high - 4.6) // 3.3), 5)):
                    if dice.random() < 0.82:
                        wall(kind, s, 5.1 + floor * 3.3)
                used.append(s)
        middle = f["length"] / 2
        shops_here = f["near"] < 330  # below 4.4 m the wall belongs to the shops there
        if f["length"] > 6 and high > 15.5 and dice.random() < 0.34:
            if dice.random() < 0.5:
                wall("SM_modular_airduct_rectangular_01", middle + dice.uniform(-1, 1), dice.uniform(2.0, 2.6))
            else:
                wall("SM_DuctRound", middle + dice.uniform(-1, 1), dice.uniform(1.7, 2.2))
        if dice.random() < 0.5 and high > 14 and shops_here:
            wall("SM_GasPipes", 0.45 if dice.random() < 0.5 else f["length"] - 0.45, 4.45)
        if not shops_here and high > 10:
            if dice.random() < 0.6:
                wall("SM_GasPipes", 0.45 if dice.random() < 0.5 else f["length"] - 0.45, 0)
            if dice.random() < 0.5:
                wall("SM_Meters", min(2.2, middle), 0)
        if dice.random() < 0.4 and high > 9:
            wall("SM_modular_electric_cables", min(1.6, middle), 4.6 if shops_here else 0.4)
        if dice.random() < 0.16 and high > 5 and f["length"] > 5:
            wall("SM_street_lamp_02", f["length"] * dice.uniform(0.3, 0.7), 2.9)
        if dice.random() < 0.12:
            wall("SM_security_camera_01", f["length"] - 0.5, 3.4)
    print("on walls", town.count["SM_AcWall"] + town.count["SM_AcWallRusted"], "air conditioners", town.count["SM_modular_airduct_rectangular_01"], "ducts")


def clutter(town, plan_fronts, kinds):
    """Trash bags, crates, cans and boxes at the walls of the alleys, but not in front of shops"""
    dice = random.Random(41)
    things = (("SM_TrashPile", 0.95, 2.4, 3), ("SM_CrateStack", 0.5, 1.3, 3), ("SM_metal_trash_can", 0.6, 0.8, 2), ("SM_metal_trash_can_rust", 0.6, 0.8, 2), ("SM_cardboard_box_01", 0.4, 0.55, 3),
              ("SM_utility_box_01", 0.45, 0.55, 1), ("SM_utility_box_02", 0.45, 0.95, 1), ("SM_planter_box_01", 0.45, 0.95, 2), ("SM_plastic_crate_02", 0.45, 0.55, 2), ("SM_trashbag", 0.55, 0.55, 3))
    names = [t for t in things for _ in range(t[3])]
    for f in plan_fronts:
        if f["near"] > HALF or f["wide"] > 12 or f["rank"] > 0.6:
            continue
        s = dice.uniform(0.6, 3)
        while s < f["length"] - 0.8:
            name, depth, width, _ = dice.choice(names)
            kind = next((kinds.get(u["id"], "none") for u in f["units"] if u["s0"] <= s <= u["s1"]), "none")
            if dice.random() < (0.42 if kind in ("shutters", "service", "none") else 0.12 if kind in ("snack", "ramen", "izakaya", "bar") else 0):
                spot = at_wall(town, f, s, depth, width, off=0.08)
                if spot and not town.at(spot[:2], town.paths) and (town.at(spot[:2]) != WALK or town.passes(spot[0], spot[1], np.array(f["out"]), (depth, width), spot[2])):
                    back = np.array(f["out"]) * (depth / 2 if name in ("SM_TrashPile", "SM_CrateStack") else 0)
                    turned = dice.uniform(-14, 14) if name not in ("SM_TrashPile", "SM_CrateStack", "SM_utility_box_01", "SM_utility_box_02") else 0
                    town.put(name, spot[0] - back[0], spot[1] - back[1], spot[2] + turned)
                    town.taken[town.cells(town.footprint(*spot, (depth, width)))] = True
            s += dice.uniform(2.2, 7)
    print("clutter", sum(town.count[t[0]] for t in things))


def curb_spots(town, curbs, walk, road, near=HALF, bend=14):
    """Points behind the curbs where something could stand, the ones near the crossing first: (distance, x, y of the curb, out, curb, index)"""
    result = []
    for c in curbs:
        good = (c.kind == WALK) & (c.walk >= walk) & (c.road >= road) & (c.bend <= bend)
        for i in np.flatnonzero(good)[::2]:
            x, y = c.points[i]
            if math.hypot(x, y) < near:
                result.append((math.hypot(x, y), x, y, c.out[i], c, i))
    return sorted(result, key=lambda s: s[0])


def line_up(town, spots, mesh, size, behind, spacing, limit, face=180, chance=1.0, seed=1, tall=False, wall=0.0, by_group=True, then=None):
    """Puts copies along the curbs. behind: meters from the curb to the middle. face: 180 looks at the road, 0 at the houses.
    spacing: meters between two copies of this mesh. wall: at least so far from the next building. then(x, y, z, yaw, spot) runs after each copy."""
    dice = random.Random(seed)
    stands = np.array([(a[0], a[1]) for a in town.meshes[mesh]]).reshape(-1, 2)
    for spot in spots:
        if len(stands) >= limit:
            break
        _, cx, cy, out, c, i = spot
        x, y = cx + out[0] * behind, cy + out[1] * behind
        if (len(stands) and np.hypot(*(stands - (x, y)).T).min() < spacing) or dice.random() > chance or c.wall[i] < wall or in_shopping(x, y):
            continue
        if math.hypot(x - FOX[0], y - FOX[1]) < 17:  # everybody has to see the fox from the crossing
            continue
        yaw = angle(out) + face
        if not town.free(x, y, yaw, size, grow=0.15, tall=tall) or not town.passes(x, y, out, size, yaw):
            continue
        z = town.put(mesh, x, y, yaw, size=size)
        if mesh in ("SM_BusShelter", "SM_TaxiStand"):  # no fence where people get in
            town.keep[town.cells(town.footprint(cx + out[0] * 0.3, cy + out[1] * 0.3, yaw, (0.6, size[1] + 1.2)))] = True
        stands = np.vstack((stands, (x, y)))
        if then:
            then(x, y, z, yaw, spot)
    if not len(stands):
        town.meshes.pop(mesh, None)
    print(mesh, len(stands))


def level(town, x, y, yaw, size):
    """Lowest and highest ground below a footprint"""
    p = town.footprint(x, y, yaw, size)[::7]
    heights = [town.height(*q) for q in p]
    return min(heights), max(heights)


def station_square(town, city):
    """What stands at fixed places: the fox where people meet, and the police box"""
    places = {name: (at[0] / 100, at[1] / 100, at[3]) for name, at in city["places"].items()}
    x, y, yaw = places["FoxStatue"]
    town.put("SM_FoxStatue", x, y, yaw, size=(1.8, 1.8))
    town.light("spot", x + 1.7 * math.cos(math.radians(yaw + 25)), y + 1.7 * math.sin(math.radians(yaw + 25)), town.height(x, y) + 0.25, (1.0, 0.72, 0.42), 70, 5, turn=(47, yaw + 205, 0), angle=34, size=(4, 0), fog=0.3)
    x, y, yaw = places["PoliceBox"]
    size = (3.7, 4.8)
    z = level(town, x, y, yaw, size)[1] - 0.03
    town.put("SM_Koban", x, y, yaw, z=z, size=size)
    d = direction(yaw)
    town.light("rect", x + d[0] * 0.3, y + d[1] * 0.3, z + 2.9, (0.93, 0.97, 1.0), 34, 9, turn=(-80, yaw, 0), size=(150, 200), fog=0.2)
    town.keep[town.cells(town.footprint(x + d[0] * 3, y + d[1] * 3, yaw, (2.4, 3.0)))] = True


def green_island(town):
    """Hedges, trees and benches on the island of the station square"""
    from shapely.geometry import LineString
    for part in base.only_areas(unary_union([town.areas["island"]])).geoms:
        middle = part.centroid
        if part.area < 25 or math.hypot(middle.x, middle.y) > 90:
            continue
        # A hedge follows the edge
        edge = part.buffer(-0.55)
        for ring in ([edge.exterior] if edge.geom_type == "Polygon" and not edge.is_empty else []):
            n = int(ring.length / 2.42)
            for k in range(n):
                a, b = (np.array(ring.interpolate((k + t) / n, normalized=True).coords[0][:2]) for t in (0.02, 0.98))
                p, d = (a + b) / 2, (b - a) / np.linalg.norm(b - a)
                yaw = angle((d[1], -d[0]))
                if np.hypot(*(b - a)) > 2.0 and town.free(p[0], p[1], yaw, (0.7, 2.2), on=(ISLAND, WALK), grow=0) and k % 7 != 3:
                    town.put("SM_Planter", p[0], p[1], yaw, size=(0.7, 2.2))
        inner = part.buffer(-2.6)
        if not inner.is_empty:
            low_x, low_y, high_x, high_y = inner.bounds
            dice = random.Random(3)
            trees = np.zeros((0, 2))
            for _ in range(400):
                x, y = dice.uniform(low_x, high_x), dice.uniform(low_y, high_y)
                if len(trees) < 3 and inner.contains(Point(x, y)) and town.free(x, y, 0, (1.2, 1.2), on=(ISLAND,), tall=True) and (not len(trees) or np.hypot(*(trees - (x, y)).T).min() > 6):
                    town.put("SM_GinkgoLights", x, y, dice.uniform(0, 360), size=(1.2, 1.2))
                    trees = np.vstack((trees, (x, y)))


def subway_entrances(town, curbs):
    """Three entrances to the station on wide sidewalks, along the curb"""
    size = (6.2, 3.1)
    stands = []
    for near, x, y, out, c, i in curb_spots(town, curbs, 6.4, 9, 330, bend=8):
        p = np.array((x, y)) + out * 2.6
        if any(math.hypot(p[0] - q[0], p[1] - q[1]) < 95 for q in stands) or c.wall[i] < 6 or len(stands) >= 4:
            continue
        side = np.array((-out[1], out[0]))
        yaw = angle(side if side @ -p > 0 else -side)  # the stairs begin on the side of the crossing
        if not town.free(p[0], p[1], yaw, size, grow=0.1, tall=True):
            continue
        d = direction(yaw)
        if not all(town.passes(*(p + d * t), out, (0.3, 3.1), yaw) for t in (-2.5, 0, 2.5)):
            continue
        z = level(town, p[0], p[1], yaw, (5.6, 2.6))[1] - 0.02
        town.put("SM_SubwayEntrance", p[0], p[1], yaw, z=z, size=size)
        town.keep[town.cells(town.footprint(*(p + d * 4.2), yaw, (2.2, 2.6)))] = True
        town.light("rect", *(p + d * 0.9), z + 2.68, (1.0, 0.93, 0.80), 95, 9, turn=(-72, yaw, 0), size=(120, 300))
        stands.append(p)
    print("subway entrances", len(stands))


def stops(town, curbs):
    """Bus shelters, taxi stands, telephones, mailboxes and newspapers along the avenues"""
    wide, medium = curb_spots(town, curbs, 4.4, 9), curb_spots(town, curbs, 3.0, 8)

    def lit(x, y, z, yaw, spot):
        if spot[0] < 150:
            d = direction(yaw)
            town.light("rect", x + d[0] * 0.35, y + d[1] * 0.35, z + 2.48, (0.86, 0.93, 1.0), 75, 9, turn=(-78, yaw, 0), size=(380, 12), fog=0.3)

    line_up(town, wide, "SM_BusShelter", (1.7, 4.6), 1.55, 105, 14, tall=True, wall=3.2, then=lit)
    line_up(town, wide, "SM_TaxiStand", (0.5, 1.3), 0.95, 90, 9, tall=True)
    line_up(town, wide, "SM_PhoneBox", (1.05, 1.05), 1.3, 75, 14, face=0, tall=True)
    line_up(town, medium, "SM_PostBox", (0.5, 0.6), 0.85, 85, 18, face=0)
    line_up(town, medium, "SM_NewsBox", (0.45, 0.6), 0.85, 60, 20, face=0)


def trees(town, curbs):
    """Ginkgos in autumn yellow along the avenues, zelkovas in the side streets, wrapped in lights near the crossing"""
    dice = random.Random(17)
    lamps_at = np.array([a[:2] for a in town.meshes["SM_LampAvenue"]])
    stands = np.zeros((0, 2))
    for near, cx, cy, out, c, i in curb_spots(town, curbs, 3.4, 7, bend=20):
        x, y = cx + out[0] * 0.95, cy + out[1] * 0.95
        if len(stands) >= 330:
            break
        if c.wall[i] < 4.3 or in_shopping(x, y) or (len(stands) and np.hypot(*(stands - (x, y)).T).min() < 9.5) or np.hypot(*(lamps_at - (x, y)).T).min() < 5.2:
            continue
        yaw = angle(-out)
        if not town.free(x, y, yaw, (0.9, 0.9), tall=True) or not town.passes(x, y, out, (0.5, 0.5), yaw):
            continue
        ginkgo = c.road[i] >= 10
        name = dice.choice(("SM_GinkgoA", "SM_GinkgoB")) if ginkgo else dice.choice(("SM_ZelkovaA", "SM_ZelkovaB"))
        if near < 190 and ginkgo and dice.random() < 0.6:
            name = "SM_GinkgoLights"
        town.put(name, x, y, dice.uniform(0, 360), scale=dice.uniform(0.82, 1.08) * min(1, c.wall[i] / 5.2), size=(0.9, 0.9))
        stands = np.vstack((stands, (x, y)))
        # Leaves only where the ground is almost level, otherwise they would float.
        low, high = level(town, x + out[0] * 0.55, y + out[1] * 0.55, yaw, (2.6, 2.6))
        if ginkgo and high - low < 0.05 and near < 300:
            town.put(dice.choice(("SM_LeavesA", "SM_LeavesB")), x + out[0] * 0.6, y + out[1] * 0.6, dice.uniform(0, 360))
    print("trees", len(stands))
    spots = curb_spots(town, curbs, 4.6, 8)
    line_up(town, spots, "SM_Planter", (0.8, 2.45), 0.95, 13, 130, chance=0.5, seed=5)
    lit = np.array(town.lit)
    line_up(town, [s for s in spots if 1.5 < np.hypot(*(lit - s[1:3]).T).min() < 6], "SM_Bench", (0.65, 1.85), 1.0, 26, 46, face=0, chance=0.6, seed=6)


PAINTS = ((0.60, 0.61, 0.62), (0.02, 0.02, 0.025), (0.30, 0.02, 0.025), (0.03, 0.07, 0.22), (0.55, 0.50, 0.36), (0.02, 0.14, 0.12), (0.45, 0.12, 0.02), (0.62, 0.30, 0.34), (0.12, 0.13, 0.14))


def bicycles(town, curbs, plan_fronts, kinds):
    """Rows of bicycles behind the curbs near the station and single ones at the walls of the alleys. Some have fallen over."""
    dice = random.Random(51)

    def ride(x, y, yaw, fallen=False, size=(1.8, 0.5)):
        town.put("SM_BicycleFallen" if fallen else "SM_Bicycle", x, y, yaw, size=size, data=[round(v * dice.uniform(0.8, 1.15), 3) for v in dice.choice(PAINTS)])

    rows = []
    for near, cx, cy, out, c, i in curb_spots(town, curbs, 3.6, 6, 380, bend=8):
        far = math.hypot(cx + 20, cy - 60)  # the station
        slanted = c.walk[i] < 4.4  # narrow sidewalks have slanted stands
        deep = 1.45 if slanted else 1.85
        if len(rows) >= 40 or (rows and min(math.hypot(cx - q[0], cy - q[1]) for q in rows) < (26 if far < 160 else 60)):
            continue
        count = dice.randrange(5, 13) if far < 160 else dice.randrange(3, 8)
        step = 0.74 if slanted else 0.6
        width = count * step + 0.5
        side = np.array((-out[1], out[0]))
        p = np.array((cx, cy)) + out * (0.55 + deep / 2)
        yaw = angle(out)
        if not town.free(p[0], p[1], yaw, (deep, width), grow=0.05) or not all(town.passes(*(p + side * t), out, (deep, 0.5), yaw) for t in (-width / 2 + 0.3, 0, width / 2 - 0.3)):
            continue
        rows.append((cx, cy))
        turned = dice.choice((52, -52)) if slanted else dice.choice((0, 0, 20, -20))
        for k in range(count):
            if dice.random() < 0.1:
                continue
            q = p + side * ((k + 0.5) * step + 0.25 - width / 2) + out * dice.uniform(-0.08, 0.08)
            last = k in (0, count - 1) and dice.random() < 0.3 and not slanted
            ride(q[0], q[1], yaw + turned + dice.uniform(-5, 5) + (180 if dice.random() < 0.12 else 0), fallen=last)
        town.taken[town.cells(town.footprint(p[0], p[1], yaw, (deep, width)))] = True
    singles = 0
    for f in plan_fronts:
        if f["near"] > HALF or f["wide"] > 13 or f["length"] < 3 or dice.random() > 0.30:
            continue
        s = dice.uniform(1.1, f["length"] - 1.1)
        kind = next((kinds.get(u["id"], "none") for u in f["units"] if u["s0"] <= s <= u["s1"]), "none")
        if kind not in ("shutters", "service", "none", "snack"):
            continue
        scooter = dice.random() < 0.38
        spot = at_wall(town, f, s, 0.72 if scooter else 0.66, 1.85, off=0.12)
        if spot is None or town.at(spot[:2], town.paths) or (town.at(spot[:2]) == WALK and not town.passes(spot[0], spot[1], np.array(f["out"]), (0.7, 1.85), spot[2])):
            continue
        along = spot[2] + dice.choice((90, 270)) + dice.uniform(-4, 4)
        if scooter:
            town.put("SM_Scooter", spot[0], spot[1], along, size=(1.85, 0.7), data=[round(v, 3) for v in dice.choice(PAINTS)])
        else:
            ride(spot[0], spot[1], along, fallen=dice.random() < 0.14, size=(1.8, 0.62))
        singles += 1
    print("bicycles", town.count["SM_Bicycle"], "fallen", town.count["SM_BicycleFallen"], "in", len(rows), "rows, scooters", town.count["SM_Scooter"], "at walls", singles)


def building_sites(town, curbs):
    """White fences in front of empty lots, with cones and plastic foxes at their ends"""
    dice = random.Random(61)
    total = 0
    for c in curbs:
        n, i = len(c.points), 0
        while i + 6 < n:
            good = 0
            while i + good + 6 < n and c.kind[i + good] in (0, WALK) and c.walk[i + good] < 0.6 + 6 * (c.kind[i + good] == WALK) and c.bend[i + good] < 12 and good < 120:
                m = i + good
                behind = c.points[m] + c.out[m] * (c.walk[m] + 0.8)
                if max(abs(behind)) > HALF - 3 or (town.at(behind + np.arange(0, 7, 0.5)[:, None] * c.out[m]) != 0).any():
                    break
                good += 1
            panels = good // 6
            if panels < 3:
                i += max(good, 1) + 2
                continue
            for k in range(panels):
                a, b = (c.points[i + 6 * (k + t)] + c.out[i + 6 * (k + t)] * (c.walk[i + 6 * (k + t)] + 0.45) for t in (0, 1)) if i + 6 * (k + 1) < n else (None, None)
                if a is None or abs(np.hypot(*(b - a)) - 3) > 0.25:
                    continue
                p, d = (a + b) / 2, (b - a) / np.linalg.norm(b - a)
                yaw = angle((-d[1], d[0]))
                if direction(yaw) @ c.out[i + 6 * k + 3] > 0:
                    yaw += 180
                if town.free(p[0], p[1], yaw, ((-0.9, 0.1), 2.8), on=(0, WALK), grow=0) and not town.at(p, town.paths):
                    town.put("SM_FencePanelSign" if k % 4 == 1 else "SM_FencePanel", p[0], p[1], yaw, size=((-0.9, 0.1), 2.9))
                    total += 1
            i += good + 4
    print("fence panels", total)


def corners(town, curbs):
    """Bollards on the round corners of the sidewalks, where cars like to cut them"""
    last = np.zeros((0, 2))
    for c in curbs:
        for i in range(0, len(c.points), 2):
            x, y = c.points[i] + c.out[i] * 0.4
            if c.kind[i] == WALK and c.walk[i] > 2.4 and c.bend[i] > 24 and c.road[i] > 5 and not in_shopping(x, y) and math.hypot(x, y) < 330 and (not len(last) or np.hypot(*(last - (x, y)).T).min() > 1.75) and town.free(x, y, 0, (0.2, 0.2), grow=0.2):
                town.put("SM_Bollard", x, y, 0, size=(0.2, 0.2))
                last = np.vstack((last, (x, y)))
    print("bollards", len(last))


def steam(town, curbs):
    """Warm air from manholes in the shopping street and the side streets near the crossing"""
    dice = random.Random(71)
    stands = []
    spots = [(math.hypot(*c.points[i]), c, i) for c in curbs for i in range(0, len(c.points), 5) if 3.5 < c.road[i] < 12]
    for near, c, i in sorted(spots, key=lambda s: s[0]):
        p = c.points[i] - c.out[i] * c.road[i] * dice.uniform(0.25, 0.4)
        if near > 230 or len(stands) >= 14:
            break
        if town.at(p) != ROAD or town.at(p, town.keep) or any(math.hypot(p[0] - q[0], p[1] - q[1]) < 34 for q in stands):
            continue
        town.put("SM_SteamVent", p[0], p[1], dice.uniform(0, 360))
        stands.append(p)
    print("steam", len(stands))


def edges(town):
    """Concrete barriers where a road leaves the city"""
    for axis in (0, 1):
        for sign in (-1, 1):
            line = sign * (HALF - 1.5)
            t = np.arange(-HALF, HALF, 0.25)
            p = np.stack((np.full_like(t, line), t) if axis == 0 else (t, np.full_like(t, line)), 1)
            road = town.at(p) == ROAD
            start = None
            for i in range(len(t) + 1):
                if i < len(t) and road[i]:
                    start = i if start is None else start
                    continue
                if start is not None and (i - start) * 0.25 > 2.5:
                    a, b = t[start], t[i - 1] + 0.25
                    count = max(1, round((b - a) / 1.62))
                    for k in range(count):
                        s = a + (k + 0.5) * (b - a) / count
                        x, y = (line, s) if axis == 0 else (s, line)
                        town.put("SM_concrete_road_barrier", x, y, (180 if sign > 0 else 0) if axis == 0 else (270 if sign > 0 else 90))
                    # In front of them the plastic foxes, a sign and cones
                    yaw = (180 if sign > 0 else 0) if axis == 0 else (270 if sign > 0 else 90)
                    count = max(1, int((b - a) / 3.4))
                    for k in range(count):
                        s = a + (k + 0.5) * (b - a) / count
                        inner = line - sign * 3.2
                        x, y = (inner, s) if axis == 0 else (s, inner)
                        if k == count - 1 and b - a > 5:  # the road crew left its light on
                            p = (line - sign * 4.6, s) if axis == 0 else (s, line - sign * 4.6)
                            z = town.put("SM_BalloonLight", *p, yaw)
                            if len(town.lights) < LIGHTS:
                                town.light("point", *p, z + 2.72, (1.0, 0.92, 0.78), 90, 12, size=(30, 0))
                        town.put("SM_FoxBarrierSign" if k == count // 2 else "SM_FoxBarrier" if k % 2 else "SM_ConesBar", x, y, yaw)
                start = None
    print("barriers", town.count["SM_concrete_road_barrier"], "plastic foxes", town.count["SM_FoxBarrier"] + town.count["SM_FoxBarrierSign"])


def picture(town, path):
    """A plan to look at: gray ground, props as dots"""
    colors = np.array(((24, 24, 30), (62, 62, 70), (120, 108, 86), (60, 110, 66), (38, 52, 92)), "u1")
    image = Image.fromarray(colors[town.kind][::-1].copy())  # north is up
    pen = ImageDraw.Draw(image)
    tones = {"SM_SubwayEntrance": "#ffff00", "SM_BusShelter": "#00e0ff", "SM_Koban": "#ffff00", "SM_FoxStatue": "#ffff00", "SM_Bicycle": "#ff80c0", "SM_FencePanel": "#a0a0a0", "SM_FencePanelSign": "#a0a0a0",
             **{f"SM_{t}": "#40c040" for t in ("GinkgoA", "GinkgoB", "GinkgoLights", "ZelkovaA", "ZelkovaB", "Planter")}, "SM_LampAvenue": "#ffd070", "SM_LampShopping": "#ff9040", "SM_GuardRail": "#ffffff", "SM_UtilityPole": "#c080ff", "SM_UtilityPolePower": "#c080ff", "SM_UtilityPoleLamp": "#ff80ff"}
    for name, at in town.meshes.items():
        if name.startswith("SM_Cables"):
            continue
        r = 5 if "Lamp" in name or "Pole" in name else 3
        for x, y, *_ in at:
            u, v = (y + EDGE) / CELL, (EDGE - x) / CELL
            pen.ellipse((u - r, v - r, u + r, v + r), fill=tones.get(name, "#40ff80" if "Vending" in name else "#ff5050"))
    image.save(path)


def main():
    plan = base.load()
    city = json.loads(CITY.read_text())
    town = Town(plan)
    plan_fronts = fronts.make_fronts(plan)
    keep_free(town, city)
    kinds = unit_kinds(plan)
    curbs = make_curbs(town)
    station_square(town, city)
    subway_entrances(town, curbs)
    lamps(town, curbs, street_tone(city))
    rows = poles(town, curbs)
    cables(town, rows)
    stops(town, curbs)
    trees(town, curbs)
    green_island(town)
    rails(town, curbs)
    corners(town, curbs)
    vending_machines(town, plan_fronts, kinds)
    bicycles(town, curbs, plan_fronts, kinds)
    building_sites(town, curbs)
    back_walls(town, plan_fronts)
    clutter(town, plan_fronts, kinds)
    steam(town, curbs)
    edges(town)
    town.save(OUT / "place.json")
    print("things", sum(town.count.values()), "in", len(town.meshes), "groups, lights", len(town.lights))
    if len(sys.argv) > 1:
        picture(town, sys.argv[1])


if __name__ == "__main__":
    main()
