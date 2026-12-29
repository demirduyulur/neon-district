"""The traffic plan: lanes, signals, crosswalks, sidewalks, places, parking. Writes Content/City/city.json and minimap.png.

    neon-assets/tools/venv/bin/python Tools/city/graph.py          (about 20 seconds)
    neon-assets/tools/venv/bin/python Tests/city_test.py           (checks the result)

The middle of every street comes from the skeleton of the road areas. Everything else follows from the width there: how many
lanes fit, where the corners end and so where crosswalks and stop lines go. Inside this file everything is in meters,
x north, y east. Cars drive on the left.

What the game needs to know about city.json besides the obvious:
heads     x, y, z is the foot of the pole on the sidewalk, yaw is where its light looks to
passages  buildings that stand above a street: "corridor" (x, y) has to stay free of walls up to "clearance" above the road
yield     lanes that a turn has to let pass first
"""
import json
import math
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np
import shapely
from PIL import Image, ImageDraw
from scipy.ndimage import distance_transform_edt, gaussian_filter1d, label
from scipy.spatial import Delaunay, cKDTree
from shapely import STRtree, contains_xy, prepare
from shapely.geometry import LineString, MultiPolygon, Point, Polygon, box
from shapely.ops import unary_union
from skimage.morphology import skeletonize

import base

# Names, all invented. Each belongs to the street that passes the point.
NAMES = [("Amagiri-dori", 100, 20), ("Suzukaze-dori", 8, -60), ("Kirisame-dori", 70, -210), ("Tsukimi-zaka", -35, -210), ("Shinonome-dori", 0, 110), ("Hinode-zaka", 30, 300),
         ("Raijin-dori", 200, 153), ("Tenryu-dori", -240, -20), ("Hotaru-gai", 45, -45), ("Kazahana-dori", 312, -60), ("Asagiri-dori", -220, 290), ("Kaminari-dori", -40, 420),
         ("Yozakura-dori", 250, -80), ("Kawasemi-dori", 230, 280), ("Shigure-dori", 118, -30), ("Komorebi-dori", 380, -120), ("Mikazuki-zaka", -260, -365)]
MORE_NAMES = """Akane Botan Chidori Enoki Fukuro Ginga Hayabusa Ibuki Izayoi Kagari Kasumi Kikyo Kirin Kochi Kogarashi Kujaku Kurage Mimizuku Minamo Mizore Momiji Nagi Natsume
Nishiki Oboro Rindo Sazanami Shion Shirasagi Soyokaze Sumire Suzuran Tanpopo Tobiuo Tsubame Tsuyukusa Uguisu Wakaba Yamabuki Yukimi Yunagi Zakuro Hibiki Kohaku Asanagi Hisui""".split()

# Spots for missions and signs. "wall" stands at the edge of the sidewalk with its back to the buildings, "walk" is the nearest place for people.
PLACES = {"Crossing": (2, -4, 315, "road"), "StationSquare": (-27, 22, 300, "walk"), "FoxStatue": (-36, 5.2, 60, "exact"), "ShoppingStreetGate": (25.5, -23.5, 314, "exact"),
          "NorthAvenue": (120, 13, 0, "walk"), "WestFork": (9, -121, 90, "walk"), "UnderTheRailway": (6, 64, 180, "walk"), "EastAvenue": (34, 172, 0, "walk"), "StationFront": (-14, 124, 60, "walk"),
          "TowerPlaza": (-139, 137, 0, "tower"), "BackAlley1": (42, -74.5, 0, "walk"), "BackAlley2": (-24, -76, 180, "walk"), "BackAlley3": (168, -76, 20, "walk"), "Garage": (225, 209, 90, "lot"),
          "PoliceBox": (-16, 37, 280, "exact"), "PowerBox1": (98, 10, 90, "wall"), "PowerBox2": (-7, -92, 0, "wall"), "PowerBox3": (-11, 112, 0, "wall")}
HALF = 480.0  # the city that can be driven
LOW = 0.02  # curb height at crosswalks
OUT = Path(__file__).resolve().parents[2] / "Content/City"

# Buildings of the official model that really stand above a street (stations, bridges, canopies). Cars drive below them.
PASSAGES = (2776, 2944, 2829, 717, 983, 800, 1247, 935, 2860, 573, 221, 2769, 2818)
# Streets for people only: the shopping street and the alleys around it.
PEDESTRIAN = Polygon(((16, -27), (30, -14), (58, -50), (76, -66), (84, -100), (100, -150), (116, -186), (96, -196), (68, -176), (38, -128), (24, -80)))
# Parts of the road surface that cars leave alone: the bus stands in front of the station.
QUIET = [Polygon(((-100, -17), (-100, 60), (-206, 60), (-206, 22), (-150, 8), (-122, -8))), Polygon(((-8, 118), (-8, 160), (-90, 178), (-90, 118))),
         Polygon(((-166, -40), (-172, -14), (-184, -10), (-222, 6), (-240, -40))),
         Polygon(((67, 446), (69, 470), (50, 463), (44, 455))), LineString(((-141, 404), (-137, 470), (-132, 510))).buffer(0.6)]

# Which way some narrow streets run: a point on the street and a direction in degrees (0 north, 90 east).
ONEWAY = [(-57, -58, 265), (-66, -80, 250), (-79, -115, 245), (-100, -150, 240), (-107, -80, 70), (-128, -110, 70),
          (110, -30, 100), (125, -90, 100), (142, -150, 110), (150, -190, 120)]
# The survey draws the median of the big road without its gaps. These junctions need one.
GAPS = [box(-182, 208, -150, 250), box(-262, 4, -222, 34), Polygon(((-338, -310), (-352, -276), (-372, -280), (-360, -316))), box(-150, 332, -136, 356)]
# Holes in the road surface that are really paved, and a sidewalk below the railway that the survey calls a road.
PAVED = [box(262, 84, 302, 122), box(390, -303, 407, -295)]
SIDEWALKS = [Polygon(((3.0, 51.8), (3.2, 76.0), (9.5, 76.0), (9.5, 51.8)))]

# The crossing in the middle: everybody walks at once. Each line runs from curb to curb, the number is its depth.
SCRAMBLE = [((24.5, -0.5), (19.5, 15.0), 5.0), ((4.5, 23.5), (-13.0, 21.0), 6.0), ((-23.0, 4.0), (-17.5, -27.0), 6.0), ((-1.5, -31.5), (15.5, -29.5), 6.0),
            ((-13.5, 9.0), (15.5, -13.5), 6.0)]


def left_of(d):
    return np.stack((d[..., 1], -d[..., 0]), -1)


def along(line, step=1.0):
    """The line again with evenly spaced points, and the distance of each from the start."""
    line = np.asarray(line, "f8")
    s = np.concatenate(((0,), np.cumsum(np.hypot(*np.diff(line, axis=0).T))))
    keep = np.concatenate(((True,), np.diff(s) > 1e-6))
    line, s = line[keep], s[keep]
    n = max(2, int(round(s[-1] / step)) + 1)
    t = np.linspace(0, s[-1], n)
    return np.stack([np.interp(t, s, line[:, k]) for k in range(line.shape[1])], 1), t


def directions(line):
    d = np.gradient(np.asarray(line, "f8")[:, :2], axis=0)
    return d / np.maximum(np.hypot(*d.T), 1e-9)[:, None]


def turn_angle(a, b):
    """Degrees from direction a to b, positive to the right"""
    return math.degrees(math.atan2(a[0] * b[1] - a[1] * b[0], a[0] * b[0] + a[1] * b[1]))


def make_areas(plan):
    """The road, sidewalk and island areas of the plan with the corrections above. The ground uses the same ones."""
    road, walk, island = (plan["areas"][k] for k in ("road", "sidewalk", "island"))
    gaps, more = unary_union(GAPS), unary_union(SIDEWALKS)
    walls = unary_union([b["shape"] for i, b in enumerate(plan["buildings"]) if i not in PASSAGES and b["shape"].intersects(unary_union(PAVED))])
    more = more.difference(unary_union([walk, island]))
    paved = [g for p in PAVED for g in base.only_areas(p.difference(unary_union([road, walk, island, walls]))).geoms if g.area < 900]
    road = base.only_areas(unary_union([road, island.intersection(gaps), *paved]).buffer(0.02).difference(unary_union([more, walk])))
    # Tiny gaps between the pieces of the survey are road as well
    others = unary_union([walk, more, island.difference(gaps)])
    holes = [Polygon(r) for g in road.geoms for r in g.interiors]
    road = base.only_areas(unary_union([road, *[h.buffer(0.01) for h in holes if h.area < 5 and h.intersection(others).area < 0.05]]))
    return {"road": road, "sidewalk": base.only_areas(unary_union([walk, more])), "island": base.only_areas(island.difference(gaps))}


# ---- From areas to middle lines ----

def raster(shape, half, cell):
    n = int(2 * half / cell)
    picture = Image.new("L", (n, n), 0)
    draw = ImageDraw.Draw(picture)
    for g in shape.geoms if hasattr(shape, "geoms") else [shape]:
        if g.geom_type != "Polygon":
            continue
        for ring, value in [(g.exterior, 1)] + [(h, 0) for h in g.interiors]:
            draw.polygon([((c[1] + half) / cell, (c[0] + half) / cell) for c in ring.coords], fill=value)
    return np.array(picture) > 0


def trace(shape, half, cell):
    """The skeleton of an area as nodes [x, y, radius] and edges (node, node, points with [x, y, free radius])."""
    mask = raster(shape, half, cell)
    free = distance_transform_edt(mask) * cell
    thin = skeletonize(mask)
    pixels = set(zip(*(v.tolist() for v in np.nonzero(thin))))
    around = [(i, j) for i in (-1, 0, 1) for j in (-1, 0, 1) if i or j]
    near = {p: [(p[0] + i, p[1] + j) for i, j in around if (p[0] + i, p[1] + j) in pixels] for p in pixels}
    crossing = np.zeros_like(thin)
    for p, others in near.items():
        crossing[p] = len(others) != 2
    marks, count = label(crossing, np.ones((3, 3)))
    nodes = []
    where = defaultdict(list)
    for p in zip(*(v.tolist() for v in np.nonzero(crossing))):
        where[marks[p]].append(p)

    def point(p):
        return (p[0] + 0.5) * cell - half, (p[1] + 0.5) * cell - half, free[p]

    for k in range(1, count + 1):
        nodes.append(np.mean([point(p) for p in where[k]], 0))
    edges, used = [], set()
    for k in range(1, count + 1):
        for start in where[k]:
            for step in near[start]:
                if marks[step] or (start, step) in used:
                    if marks[step] and marks[step] != k and (start, step) not in used:
                        used |= {(start, step), (step, start)}
                        edges.append((k - 1, marks[step] - 1, np.array([point(start), point(step)])))
                    continue
                path = [start, step]
                while not marks[path[-1]]:
                    ahead = [q for q in near[path[-1]] if q != path[-2] and q not in path[-3:]]
                    # Prefer the crossing itself over a pixel that runs next to it
                    ahead.sort(key=lambda q: (not marks[q], abs(q[0] - path[-1][0]) + abs(q[1] - path[-1][1])))
                    if not ahead:
                        break
                    path.append(ahead[0])
                used |= {(path[0], path[1]), (path[-1], path[-2])}
                if marks[path[-1]] and (marks[path[-1]] != k or len(path) > 8):
                    edges.append((k - 1, marks[path[-1]] - 1, np.array([point(p) for p in path])))
    return np.array(nodes), edges


class Net:
    """Nodes and edges that can be joined and dropped."""

    def __init__(self, nodes, edges):
        self.nodes = {i: np.array(n) for i, n in enumerate(nodes)}
        self.edges = {i: [a, b, p] for i, (a, b, p) in enumerate(edges)}

    def at(self):
        result = defaultdict(list)
        for i, (a, b, _) in self.edges.items():
            result[a].append(i)
            result[b].append(i)
        return result

    def join(self, a, b):
        """Node b becomes part of a. Edges keep their shape."""
        if a == b:
            return
        ra, rb = self.nodes[a][2], self.nodes[b][2]
        self.nodes[a] = np.append((self.nodes[a][:2] * ra + self.nodes[b][:2] * rb) / (ra + rb), max(ra, rb))
        del self.nodes[b]
        for e in self.edges.values():
            e[0], e[1] = (a if e[0] == b else e[0]), (a if e[1] == b else e[1])

    @staticmethod
    def length(p):
        return float(np.hypot(*np.diff(p[:, :2], axis=0).T).sum())

    def tidy(self, spur, short):
        """Drops dead ends that spur() names, joins nodes whose edge short() names, and melts nodes with two edges."""
        changed = True
        while changed:
            changed = False
            at = self.at()
            for i, (a, b, p) in list(self.edges.items()):
                if i not in self.edges:
                    continue
                if a == b and self.length(p) < 40:
                    del self.edges[i]
                    changed = True
                elif (len(at[a]) == 1 or len(at[b]) == 1) and spur(self, a, b, p):
                    del self.edges[i]
                    changed = True
                    at = self.at()
                elif a != b and len(at[a]) > 1 and len(at[b]) > 1 and short(self, a, b, p):
                    del self.edges[i]
                    self.join(a, b)
                    changed = True
                    at = self.at()
            at = self.at()
            for n in list(self.nodes):
                mine = at.get(n, [])
                if not mine:
                    del self.nodes[n]
                elif len(mine) == 2 and mine[0] != mine[1]:
                    (a, b, p), (c, d, q) = self.edges[mine[0]], self.edges[mine[1]]
                    if a == n:
                        a, b, p = b, a, p[::-1]
                    if d == n:
                        c, d, q = d, c, q[::-1]
                    self.edges[mine[0]] = [a, d, np.concatenate((p, q))]
                    del self.edges[mine[1]], self.nodes[n]
                    changed = True
                    at = self.at()


# ---- Streets ----

class Street:
    """One piece of street between two junctions."""

    def __init__(self, a, b, line, width):
        self.a, self.b, self.line, self.width = a, b, line, width
        self.oneway = 0  # 1 from a to b, -1 back
        self.median = 0
        self.lanes = {1: 0, -1: 0}  # number of lanes from a to b and back
        self.wide = 3.0
        self.shift = 0.0  # moves the lanes to the left of the middle to make room for parked cars
        self.ends = {}  # node -> stop line distance and so on


_near = {}


def nearby(area, at, reach=60):
    """The part of an area around a point. Rays through a small shape are a hundred times faster."""
    cell = (id(area), math.floor(at[0] / 32), math.floor(at[1] / 32), reach)
    if cell not in _near:
        x, y = cell[1] * 32, cell[2] * 32
        _near[cell] = area.intersection(box(x - reach, y - reach, x + 32 + reach, y + 32 + reach))
    return _near[cell]


def road_width(area, at, d, reach=40):
    """Distances from a point to the end of the area on the left and right."""
    area = nearby(area, at)
    result = []
    for side in (left_of(d), -left_of(d)):
        ray = LineString((at, at + side * reach)).intersection(area)
        parts = [g for g in (ray.geoms if hasattr(ray, "geoms") else [ray]) if g.geom_type == "LineString" and g.distance(Point(at)) < 0.05]
        result.append(parts[0].length if parts else 0.0)
    return result


def make_streets(plan, areas):
    footprints = unary_union([b["shape"].buffer(0.3) for i, b in enumerate(plan["buildings"]) if i not in PASSAGES and b["shape"].intersects(areas["road"])])
    window = box(-HALF - 20, -HALF - 20, HALF + 20, HALF + 20)
    cars = areas["road"].buffer(0.02).intersection(window)
    cars = cars.difference(unary_union([areas["island"].buffer(0.45), footprints, PEDESTRIAN, *QUIET]))
    cars = MultiPolygon([g for g in cars.buffer(-1.0).buffer(1.0).geoms if g.area > 60])
    net = Net(*trace(cars, HALF + 20, 0.5))

    def outside(n):
        return max(abs(n[0]), abs(n[1])) > HALF - 1

    def spur(net, a, b, p):
        ends = net.at()
        dead = a if len(ends[a]) == 1 else b
        return not outside(net.nodes[dead])

    def short(net, a, b, p):
        return net.length(p) < 0.85 * (net.nodes[a][2] + net.nodes[b][2]) + 3 and not (outside(net.nodes[a]) or outside(net.nodes[b]))

    net.tidy(spur, short)
    prepare(cars)
    streets = []
    for a, b, p in net.edges.values():
        line, s = along(p, 1.0)
        width = 2 * line[:, 2]
        inner = width[len(width) // 5: -len(width) // 5 or None]
        usual = float(np.percentile(inner, 35))
        # Corners make the street wider. Where that ends, the street begins.
        cut = []
        for w in (width, width[::-1]):
            good = w < usual * 1.13 + 0.3
            i = next((i for i in range(len(w) - 3) if good[i:i + 3].all()), len(w) // 3)
            cut.append(min(i, int(len(w) * 0.42)))
        cut = [min(c, int(1.6 * net.nodes[n][2] + 4)) for c, n in zip(cut, (a, b))]
        if min(cut) < 0 or len(line) - cut[0] - cut[1] < 4:
            continue
        core = line[cut[0]:len(line) - cut[1], :2]
        smooth = np.stack([gaussian_filter1d(core[:, k], min(float(np.clip(usual * 0.6, 4, 12)), len(core) / 6), mode="nearest") for k in (0, 1)], 1)
        # The filter pulls the ends inward, so blend back to the raw line there
        middle, _ = along(smooth, 1.0)
        street = Street(a, b, middle, float(np.percentile(width[cut[0]:len(width) - cut[1]], 25)))
        street.nodes = (net.nodes[a], net.nodes[b])
        streets.append(street)
    return streets, net.nodes, cars


class Arm:
    """One end of a street at a junction. out: the middle line, leading away from the junction."""

    def __init__(self, street, end):
        self.street, self.end = street, end
        self.out = street.line if end == 0 else street.line[::-1]
        self.away = directions(self.out[:6])[0]
        self.stop = 0.5  # where lanes begin and end, measured along out
        self.crosswalk = None

    @property
    def arriving(self):
        return self.street.lanes[-1 if self.end == 0 else 1]

    @property
    def leaving(self):
        return self.street.lanes[1 if self.end == 0 else -1]

    def at(self, s):
        """Point and direction at the distance s. Before the start it goes on straight."""
        if s <= 0:
            return self.out[0] + self.away * s, self.away
        i = min(int(s), len(self.out) - 2)
        d = self.out[i + 1] - self.out[i]
        return self.out[i] + d * (s - i), d / max(np.hypot(*d), 1e-9)


def find_medians(streets, islands):
    """A street with an island all along one side is one half of a divided road, so it's one-way with the island on its right."""
    big = unary_union([g for g in islands.geoms if g.length > 25]).buffer(0.5)
    prepare(big)
    for s in streets:
        d = directions(s.line)
        hits = []
        for side in (1, -1):
            points = s.line + left_of(d) * side * (s.width / 2 + 0.6)
            hits.append(np.mean(contains_xy(big, points[:, 0], points[:, 1])))
        if max(hits) > 0.55 and len(s.line) > 12:
            s.median = s.oneway = 1 if hits[1] > hits[0] else -1


def choose_lanes(streets, nodes):
    """How many lanes, and which way the narrow streets run."""
    for s in streets:
        w = s.width
        if s.median:
            n = min(4, int((w - 0.8) / 2.9))
            if n < 1:
                continue
            s.lanes[s.oneway] = n
            s.wide = min(3.25, (w - 1.0) / n)
            spare = w - n * s.wide
            s.shift = -s.median * (spare / 2 - 0.45) if spare > 2.4 else 0.0  # the free strip is at the curb
        elif w >= 6.6:
            n = min(3, max(1, int((w - 0.9) / 5.8)))
            s.lanes = {1: n, -1: n}
            s.wide = float(np.clip((w - 1.2) / (2 * n), 2.7, 3.2))
            spare = w - 2 * n * s.wide
            s.shift = spare / 2 - 0.4 if 2.6 < spare < 4.4 and n == 1 else 0.0
        elif w >= 3.4:
            s.wide = 2.7
            s.oneway = 2  # decided below
            s.shift = w / 2 - 1.75 if w > 5.2 else 0.0
    # Where only two streets meet, both are one-way if one of them is.
    for _ in range(6):
        at = defaultdict(list)
        for s in streets:
            if s.oneway or s.lanes[1]:
                at[s.a].append(s)
                at[s.b].append(s)
        for pair in at.values():
            if len(pair) == 2 and {pair[0].oneway, pair[1].oneway} == {0, 2}:
                s = pair[0] if pair[0].oneway == 0 else pair[1]
                if s.width < 8.4:
                    s.oneway, s.lanes, s.wide, s.shift = 2, {1: 0, -1: 0}, 2.7, s.width / 2 - 1.75
    # One-way streets get directions so that every place can be reached and left again (depth first search:
    # forward along new streets, backward where a street leads to a place that was found before).
    group = {n: n for n in nodes}

    def top(n):
        while group[n] != n:
            n = group[n]
        return n

    for s in streets:
        if s.oneway != 2 and (s.lanes[1] or s.lanes[-1]):
            group[top(s.a)] = top(s.b)
    links = defaultdict(list)
    for s in streets:
        if s.oneway == 2:
            links[top(s.a)].append(s)
            links[top(s.b)].append(s)
    order, low, bridges = {}, {}, []

    def visit(n, came):
        order[n] = low[n] = len(order)
        for s in links[n]:
            if s is came or s.oneway != 2:
                continue
            forward = top(s.a) == n
            other = top(s.b) if forward else top(s.a)
            s.oneway = 1 if forward else -1
            if other in order:
                low[n] = min(low[n], order[other])
            else:
                visit(other, s)
                low[n] = min(low[n], low[other])
                if low[other] > order[n]:
                    bridges.append(s)

    sizes = defaultdict(int)
    for n in nodes:
        sizes[top(n)] += 1
    for n in sorted(sizes, key=sizes.get, reverse=True):
        if n not in order:
            visit(n, None)
    for x, y, yaw in ONEWAY:
        s = min(streets, key=lambda s: np.hypot(*(s.line - (x, y)).T).min())
        i = np.hypot(*(s.line - (x, y)).T).argmin()
        d = directions(s.line)[i]
        if s.oneway and not s.median:
            s.oneway = 1 if d @ (math.cos(math.radians(yaw)), math.sin(math.radians(yaw))) > 0 else -1
            s.fixed = True
    settle(streets, nodes)
    for s in streets:
        if s.oneway in (1, -1) and not s.median:
            s.lanes[s.oneway] = 1
            s.shift *= s.oneway


def settle(streets, nodes):
    """Turns single one-way streets around as long as that lets cars reach more of the city."""
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    used = [s for s in streets if s.oneway or s.lanes[1]]
    length = np.array([len(s.line) for s in used for _ in (0, 1)], "f8")
    # Each street is two states, one per direction. Links lead to every street ahead that isn't a U-turn.
    links, at = [], defaultdict(list)
    for i, s in enumerate(used):
        at[s.a].append((2 * i, 2 * i + 1, directions(s.line[:6])[0]))
        at[s.b].append((2 * i + 1, 2 * i, directions(s.line[::-1][:6])[0]))
    for n, arms in at.items():
        for go, come, away in arms:
            for go2, _, away2 in arms:
                if go2 != go and (abs(turn_angle(-away, away2)) < 152 or len(arms) == 2):
                    links.append((come, go2))
        if max(abs(nodes[n][0]), abs(nodes[n][1])) > HALF - 1:  # beyond the edge of the map, traffic turns around
            links += [(come, go) for go, come, _ in arms]
    links = np.array(links)

    def reached():
        opened = np.array([way in ((1, -1) if not s.oneway else (s.oneway,)) for s in used for way in (1, -1)])
        good = links[opened[links[:, 0]] & opened[links[:, 1]]]
        size = len(opened)
        _, part = connected_components(coo_matrix((np.ones(len(good)), (good[:, 0], good[:, 1])), (size, size)), connection="strong")
        weight = np.bincount(part, length * opened)
        return weight.max(), part == weight.argmax()

    best, inside = reached()
    for _ in range(4):
        before = best
        for i, s in enumerate(used):
            if s.oneway and not s.median and not hasattr(s, "fixed") and not inside[2 * i + (s.oneway < 0)]:
                s.oneway = -s.oneway
                now, inside_now = reached()
                if now > best:
                    best, inside = now, inside_now
                else:
                    s.oneway = -s.oneway
        if best == before:
            break


def curbs(road, at, d, reach=60):
    left, right = road_width(road, at, d, reach)
    return at + left_of(d) * left, at - left_of(d) * right, left + right


def find_crosswalk(arm, road, walk, depth):
    """The best place for a crosswalk near the start of an arm: both ends on a sidewalk, and as short as possible."""
    best = None
    for s in np.arange(-5.0, min(6.0, len(arm.out) * 0.5), 0.5):
        rows = []
        for t in (s, s + depth):
            at, d = arm.at(t)
            a, b, w = curbs(road, at, d)
            good = [bool(contains_xy(walk, *(p + q * 0.8))) for p, q in ((a, left_of(d)), (b, -left_of(d)))]
            rows.append((a, b, w, all(good)))
        if not (rows[0][3] and rows[1][3]):
            continue
        cost = max(rows[0][2], rows[1][2]) + abs(rows[0][2] - rows[1][2]) + 0.12 * abs(s - 0.5)
        if best is None or cost < best[0]:
            best = (cost, [rows[0][0], rows[0][1], rows[1][1], rows[1][0]], rows[0][2])
    if best is None or best[2] > 50:
        return None
    return np.array(best[1])


def bend(p0, d0, p1, d1, inside):
    """A smooth curve for a turn that stays inside the road. Returns points and the smallest radius, or None."""
    chord = float(np.hypot(*(p1 - p0)))
    if chord < 0.3:
        return None
    best = None
    t = np.linspace(0, 1, 25)[:, None]
    for h0 in (0.33, 0.45, 0.58, 0.7, 0.22):
        for h1 in (0.33, 0.45, 0.58, 0.7, 0.22):
            a, b = p0 + d0 * h0 * chord, p1 - d1 * h1 * chord
            q = (1 - t) ** 3 * p0 + 3 * (1 - t) ** 2 * t * a + 3 * (1 - t) * t ** 2 * b + t ** 3 * p1
            v = np.diff(q, axis=0)
            length = np.hypot(*v.T)
            if length.min() < 1e-4:
                continue
            angle = np.unwrap(np.arctan2(v[:, 1], v[:, 0]))
            curve = np.abs(np.diff(angle)) / ((length[1:] + length[:-1]) / 2)
            out = 1 - float(np.mean(contains_xy(inside, q[:, 0], q[:, 1])))
            cost = curve.max() + abs(curve).mean() + out * 8
            if best is None or cost < best[0]:
                best = (cost, q, 1 / max(curve.max(), 1e-4), out)
    return best


class City:
    def __init__(self, plan):
        self.plan, self.height = plan, plan["ground"].height
        areas = self.areas = make_areas(plan)
        self.streets, self.nodes, self.cars = make_streets(plan, areas)
        find_medians(self.streets, areas["island"])
        choose_lanes(self.streets, self.nodes)
        thin = [g for g in areas["island"].geoms if g.buffer(-1.4).is_empty]
        self.road = unary_union([areas["road"], *thin]).buffer(0.05)
        self.walk = areas["sidewalk"].buffer(0.05)
        for shape in (self.road, self.walk):
            prepare(shape)
        self.city_islands = areas["island"].buffer(0.2)
        prepare(self.city_islands)
        self.inside = self.cars.buffer(-0.95)
        self.tight = self.cars.buffer(-0.55)
        prepare(self.inside)
        prepare(self.tight)
        self.lanes, self.signals, self.crosswalks, self.heads = [], [], [], []
        self.groups = 0

    def group(self):
        self.groups += 1
        return self.groups - 1

    def lift(self, x, y):
        """Height of the sidewalk above the road. Curbs go down where a crosswalk begins."""
        if getattr(self, "mouths", None) is None or len(self.mouths) != 2 * len(self.crosswalks):
            self.mouths = []
            for c in self.crosswalks:
                q = c["quad"]
                for a, b in ((q[0], q[3]), (q[1], q[2])):
                    self.mouths.append(LineString((a + (b - a) * 0.06, b - (b - a) * 0.06)))
            self.mouth_tree = STRtree(self.mouths)
        at = shapely.points(np.atleast_1d(x), np.atleast_1d(y))
        result = np.full(len(at), base.CURB)
        i, d = self.mouth_tree.query_nearest(at, max_distance=2.2, return_distance=True, all_matches=False)
        t = np.clip((d - 0.4) / 1.5, 0, 1)
        result[i[0]] = LOW + (base.CURB - LOW) * t * t * (3 - 2 * t)
        return result

    # ---- Junctions ----

    def make_junctions(self):
        self.arms = defaultdict(list)
        for s in self.streets:
            if s.lanes[1] or s.lanes[-1]:
                s.arms = (Arm(s, 0), Arm(s, 1))
                self.arms[s.a].append(s.arms[0])
                self.arms[s.b].append(s.arms[1])
        self.middle = min(self.nodes, key=lambda n: np.hypot(*self.nodes[n][:2]))
        self.kind = {}
        for n, arms in self.arms.items():
            self.kind[n] = "end"
            if len(arms) < 2:
                continue
            axis = [math.atan2(a.away[1], a.away[0]) for a in arms]
            bends = [abs((x - axis[0] + math.pi / 2) % math.pi - math.pi / 2) for x in axis]
            big = [a for a in arms if a.street.width >= 8.4 or a.street.median]
            if max(bends) < math.radians(24) or len(arms) == 2:
                self.kind[n] = "join"  # the road only splits, narrows or bends here
            elif n == self.middle:
                self.kind[n] = "scramble"
            elif len(big) >= 3:
                self.kind[n] = "signal"
            else:
                self.kind[n] = "small"

    def make_crosswalks(self):
        for n, arms in self.arms.items():
            quads = []
            if self.kind[n] == "scramble":
                for a, b, depth in SCRAMBLE:
                    a, b = np.array(a), np.array(b)
                    d = (b - a) / np.hypot(*(b - a))
                    side = left_of(d) * depth / 2
                    # Both long sides reach from curb to curb
                    rows = []
                    for m in ((a + b) / 2 + side, (a + b) / 2 - side):
                        back, ahead = road_width(self.road, m, np.array((d[1], -d[0])), 60)
                        rows.append((m - d * back, m + d * ahead))
                    quads.append((np.array((rows[0][0], rows[0][1], rows[1][1], rows[1][0])), None))
            elif self.kind[n] in ("signal", "small"):
                through = max((a.street.width for a in arms))
                for arm in arms:
                    if any(arm is x for _, x in quads):
                        continue
                    main = arm.street.width > 0.8 * through and through > 8.4
                    if self.kind[n] == "small" and (main or arm.street.median):
                        continue
                    if len(arm.out) < 9:
                        continue
                    quad = find_crosswalk(arm, self.road, self.walk, 4.0 if arm.street.width > 8 else 3.0)
                    if quad is None or any(Polygon(quad).distance(Polygon(q)) < 14 and abs(math.sin(math.radians(turn_angle(quad[1] - quad[0], q[1] - q[0])))) < 0.4 for q, _ in quads):
                        continue
                    quads.append((quad, arm))
            if self.kind[n] == "small":  # room for a car to swing around the corner
                for arm in arms:
                    if len(arm.out) > 14:
                        arm.stop = 3.6 if arm.street.width < 8.4 else 2.4
            # Everything stops behind the crosswalks that it passes
            for quad, _ in quads:
                shape = Polygon(quad).buffer(0.01)
                for arm in arms:
                    reach = min(30, len(arm.out) * 0.6)
                    s = np.arange(-6, reach, 0.25)
                    p = np.array([arm.at(t)[0] for t in s])
                    hit = np.nonzero(contains_xy(shape, p[:, 0], p[:, 1]))[0]
                    if len(hit) and abs(math.sin(math.radians(turn_angle(quad[1] - quad[0], arm.away)))) > 0.5:
                        arm.stop = max(arm.stop, float(s[hit[-1]]) + 1.4)
                        arm.crosswalk = quad
            if self.kind[n] == "join":  # room to move sideways where the lanes change
                for arm in arms:
                    arm.stop = min(7.0, len(arm.out) * 0.25)
            for quad, arm in quads:
                self.crosswalks.append({"node": n, "quad": quad, "arm": arm, "group": -1})
        # Short streets: keep at least a car's length between the stop lines
        for s in self.streets:
            if hasattr(s, "arms"):
                length = len(s.line) - 1
                a, b = s.arms
                if a.stop + b.stop > length - 5:
                    scale = max(0.2, (length - 5) / (a.stop + b.stop)) if length > 7 else 0.3
                    a.stop, b.stop = a.stop * scale, b.stop * scale
                    s.short = True

    # ---- Lanes ----

    def add_lane(self, **lane):
        lane["id"] = len(self.lanes)
        lane.setdefault("next", [])
        lane.setdefault("left", -1)
        lane.setdefault("right", -1)
        lane.setdefault("signal", -1)
        self.lanes.append(lane)
        return lane

    def make_lanes(self):
        for s in self.streets:
            if not hasattr(s, "arms"):
                continue
            a, b = s.arms
            line = s.line[int(math.ceil(a.stop)): len(s.line) - int(math.ceil(b.stop))]
            if len(line) < 3:
                line = s.line
            normal = left_of(directions(line))
            total = s.lanes[1] + s.lanes[-1]
            s.made = {1: [], -1: []}
            speed = 1350 if total >= 4 or s.median else 1000 if s.width > 7.5 else 700 if total == 2 else 600
            for way in (1, -1):
                n = s.lanes[way]
                for k in range(n):  # 0 is the leftmost lane in the direction of travel
                    if s.lanes[-way]:
                        offset = (n - k - 0.5) * s.wide
                    else:
                        offset = (n / 2 - k - 0.5) * s.wide
                    path = line + normal * (offset * way + s.shift)
                    path = path if way == 1 else path[::-1]
                    lane = self.add_lane(kind="lane", street=s, way=way, index=k, path=self.free_path(path), width=s.wide, speed=speed)
                    if s.made[way]:
                        lane["left"] = s.made[way][-1]["id"]
                        s.made[way][-1]["right"] = lane["id"]
                    s.made[way].append(lane)

    def free_path(self, path):
        """Moves a lane away from curbs and walls where it comes too close, and rounds sharp bends."""
        path = along(path, 1.0)[0]
        if not self.inside.covers(LineString(path)):
            d = directions(path)
            push = np.zeros(len(path))
            for i, at in enumerate(path):
                left, right = road_width(self.cars, at, d[i], 12)
                if min(left, right) < 1.05 and left + right > 2.0:
                    push[i] = np.clip((left - right) / 2, -(1.1 - min(left, right)), 1.1 - min(left, right)) if left + right > 2.2 else (left - right) / 2
                elif left + right == 0:  # outside: the nearest way back in
                    a, b = shapely.get_coordinates(shapely.shortest_line(Point(at), self.inside))
                    push[i] = (b - a) @ left_of(d[i])
            if np.abs(push).max() > 0:
                wide = np.array([push[max(0, i - 3):i + 4][np.abs(push[max(0, i - 3):i + 4]).argmax()] for i in range(len(push))])
                path = path + left_of(d) * gaussian_filter1d(wide, 2.0, mode="nearest")[:, None]
        for _ in range(8):  # the sharpest corner first, replaced by the smoothest curve that stays on the road
            v = np.diff(path, axis=0)
            angle = np.abs(np.degrees(np.diff(np.unwrap(np.arctan2(v[:, 1], v[:, 0])))))
            if angle.max(initial=0) < 12:
                break
            k = int(angle.argmax()) + 1
            curves = []
            for reach in (4, 6, 8, 10, 13):
                i, j = max(0, k - reach), min(len(path) - 1, k + reach)
                if j - i > 3:
                    d0, d1 = ((path[m + 1] - path[m]) / np.hypot(*(path[m + 1] - path[m])) for m in (i, j - 1))
                    made = bend(path[i], d0, path[j], d1, self.tight)
                    if made is not None and made[3] == 0:
                        curves.append((made[0], i, j, made[1]))
            if not curves:
                break
            _, i, j, curve = min(curves, key=lambda c: c[0])
            path = np.concatenate((path[:i], along(curve, 1.0)[0], path[j + 1:]))
        v = np.diff(path, axis=0)
        angle = np.abs(np.degrees(np.diff(np.unwrap(np.arctan2(v[:, 1], v[:, 0])))))
        # Bends need closer points
        return along(path, 1.5 if angle.max(initial=0) > 6 else 3.0)[0]

    def arriving(self, arm):
        return arm.street.made[-1 if arm.end == 0 else 1]

    def leaving(self, arm):
        return arm.street.made[1 if arm.end == 0 else -1]

    def make_turns(self):
        self.dropped, self.why = 0, []
        for n, arms in self.arms.items():
            for arm in arms:
                comes = self.arriving(arm)
                if not comes:
                    continue
                choices = []
                for other in arms:
                    goes = self.leaving(other)
                    if other is arm or not goes:
                        continue
                    angle = turn_angle(-arm.away, other.away)
                    if abs(angle) < 152 or len(arms) == 2:
                        choices.append((angle, other, goes))
                if not choices:
                    continue
                choices.sort(key=lambda c: c[0])
                ahead = min(choices, key=lambda c: abs(c[0]))
                limit = 32 if abs(ahead[0]) < 40 else -1
                m = len(comes)
                for angle, other, goes in choices:
                    side = "ahead" if abs(angle) <= limit or other is ahead[1] and abs(angle) < 40 else "left" if angle < 0 else "right"
                    k = len(goes)
                    if side == "ahead":
                        first = 0
                        last = m if m < 3 or not any(c[0] > 40 for c in choices) else m - 1
                        pairs = [(i, min(k - 1, round((i + 0.5) * k / m - 0.5) if m > k else i)) for i in range(first, last)]
                        pairs += [(last - 1, j) for j in range(last, k)][:1] if k > last else []
                    elif side == "left":
                        many = [c for c in choices if c[0] < -limit]
                        lanes = [0] if len(choices) > len(many) else range(max(1, math.ceil(m / 2)))
                        pairs = [(i, min(i, k - 1)) for i in lanes]
                    else:
                        many = [c for c in choices if c[0] > limit]
                        lanes = [m - 1] if len(choices) > len(many) else range(m // 2, m)
                        pairs = [(i, max(0, k - (m - i))) for i in lanes]
                    for i, j in pairs:
                        self.connect(comes[i], goes[j], side, n)
                # Nobody may get stuck: a lane without a turn takes the nearest one that works
                for i, lane in enumerate(comes):
                    if not lane["next"]:
                        for angle, other, goes in sorted(choices, key=lambda c: abs(c[0])):
                            k = min(len(goes) - 1, round(i * (len(goes) - 1) / max(m - 1, 1)))
                            for j in sorted(range(len(goes)), key=lambda j: abs(j - k)):
                                self.connect(lane, goes[j], "ahead" if abs(angle) < 40 else "left" if angle < 0 else "right", n)
                                if lane["next"]:
                                    break
                            if lane["next"]:
                                break
            # And a lane that nobody turns into gets the nearest one that goes there
            fed = {l["target"] for l in self.lanes if l["kind"] == "turn" and l["node"] == n} | {x for a in arms for l in self.arriving(a) for x in l["next"]}
            for other in arms:
                for j, lane in enumerate(self.leaving(other)):
                    if lane["id"] in fed:
                        continue
                    for arm in sorted((a for a in arms if a is not other and self.arriving(a)), key=lambda a: abs(turn_angle(-a.away, other.away))):
                        angle = turn_angle(-arm.away, other.away)
                        comes = self.arriving(arm)
                        if abs(angle) > 60 and len(arms) > 2:
                            continue
                        i = min(len(comes) - 1, j)
                        count = len(comes[i]["next"])
                        self.connect(comes[i], lane, "ahead" if abs(angle) < 40 else "left" if angle < 0 else "right", n)
                        if len(comes[i]["next"]) > count:
                            break

    def connect(self, a, b, side, node):
        p0, p1 = a["path"][-1], b["path"][0]
        d0, d1 = directions(a["path"][-3:])[-1], directions(b["path"][:3])[0]
        for inside in (self.inside, self.tight):
            made = bend(p0, d0, p1, d1, inside)
            if made is None or (made[3] == 0 and made[2] > 3.2):
                break
        if made is None:
            a["next"].append(b["id"])
            return
        _, path, radius, out = made
        if out > 0.041 or radius < 2.9 or LineString(path).intersects(self.city_islands):
            self.dropped += 1
            self.why.append((a["id"], b["id"], side, round(radius, 1), round(out, 2), np.round(p0), np.round(p1)))
            return
        speed = min(a["speed"], b["speed"], 100 * math.sqrt(3.2 * radius))
        turn = self.add_lane(kind="turn", street=a["street"], way=0, index=0, path=along(path, min(2.0, max(0.7, radius * 0.2)))[0], width=min(a["width"], b["width"]), speed=max(320, speed), side=side, node=node, source=a["id"], target=b["id"])
        turn["next"] = [b["id"]]
        a["next"].append(turn["id"])

    def prune(self):
        """Keeps the largest set of lanes that can all reach each other, and the lanes that enter or leave the map from there."""
        from scipy.sparse import coo_matrix
        from scipy.sparse.csgraph import connected_components
        links = [(l["id"], n) for l in self.lanes for n in l["next"]]
        links += [(l["id"], l[side]) for l in self.lanes for side in ("left", "right") if l[side] >= 0]
        size = len(self.lanes)
        a, b = np.array(links).T
        graph = coo_matrix((np.ones(len(a)), (a, b)), (size, size)).tocsr()
        _, part = connected_components(graph, connection="strong")
        main = part == np.bincount(part).argmax()
        edge = np.array([max(abs(l["path"][-1])) > HALF - 5 for l in self.lanes])
        start = np.array([max(abs(l["path"][0])) > HALF - 5 for l in self.lanes])
        after, before = main.copy(), main.copy()
        for _ in range(60):
            after |= graph.T @ after > 0
            before |= graph @ before > 0
        # A lane stays if it leads from the main part to an exit, or from an entrance to the main part
        leaves, enters = edge.copy(), start.copy()
        for _ in range(60):
            leaves |= graph @ leaves > 0
            enters |= graph.T @ enters > 0
        keep = main | (after & leaves) | (before & enters)
        while True:  # a lane that ends inside the map would be a trap, even if there is another lane next to it
            stuck = [l["id"] for l in self.lanes if keep[l["id"]] and not edge[l["id"]] and not any(keep[n] for n in l["next"])]
            if not stuck:
                break
            keep[stuck] = False
        new = np.cumsum(keep) - 1
        lanes = []
        for l in self.lanes:
            if keep[l["id"]]:
                l["next"] = [int(new[n]) for n in l["next"] if keep[n]]
                for side in ("left", "right"):
                    l[side] = int(new[l[side]]) if l[side] >= 0 and keep[l[side]] else -1
                for end in ("source", "target"):
                    if end in l:
                        l[end] = int(new[l[end]])
                l["id"] = len(lanes)
                lanes.append(l)
        print("lanes kept", len(lanes), "of", size, "turns dropped", self.dropped)
        self.lanes = lanes
        alive = {id(l) for l in lanes}
        for s in self.streets:
            if hasattr(s, "made"):
                s.made = {w: [l for l in m if id(l) in alive] for w, m in s.made.items()}

    # ---- Signals ----

    def make_signals(self):
        for n, arms in self.arms.items():
            if self.kind[n] not in ("signal", "scramble"):
                continue
            comes = [a for a in arms if self.arriving(a)]
            if len(comes) < 2:
                continue
            # Roads that are in line with each other share a phase, the widest ones come first
            way = {id(a): a.out[min(25, len(a.out) - 1)] - a.out[min(5, len(a.out) - 2)] for a in arms}
            axis = {k: math.degrees(math.atan2(d[1], d[0])) % 180 for k, d in way.items()}

            def off(a, b):
                return abs((axis[id(a)] - axis[id(b)] + 90) % 180 - 90)

            straight = {id(a): [] for a in arms}  # the paths that go nearly straight on
            for arm in comes:
                for lane in self.arriving(arm):
                    for i in lane["next"]:
                        path = np.asarray(self.lanes[i]["path"])
                        if self.lanes[i]["kind"] == "turn" and abs(turn_angle(path[1] - path[0], path[-1] - path[-2])) < 30:
                            straight[id(arm)].append(LineString(path))
            sides = []
            for arm in sorted(comes, key=lambda a: -a.street.width * (1 + sum(off(a, b) < 25 for b in arms if b is not a))):
                side = next((s for s in sides if all(off(arm, b) < 28 and not any(p.crosses(q) for p in straight[id(arm)] for q in straight[id(b)]) for b in s)), None)
                if side is None:
                    sides.append([arm])
                else:
                    side.append(arm)
            groups = [self.group() for _ in sides]
            streams = [[p for arm in side for p in straight[id(arm)]] for side in sides]
            for side, group in zip(sides, groups):
                for arm in side:
                    for lane in self.arriving(arm):
                        lane["signal"] = group
            mine = [c for c in self.crosswalks if c["node"] == n]
            at = self.nodes[n]
            if self.kind[n] == "scramble":
                people = self.group()
                for c in mine:
                    c["group"] = people
                phases = [{"green": [g], "seconds": 20} for g in groups[:2]] + [{"green": [people], "seconds": 26}]
                phases[1]["green"] += groups[2:]
                self.scramble = people
            else:
                phases = [{"green": [g], "seconds": 20 if k == 0 else 15} for k, g in enumerate(groups)]
                for c in mine:
                    shape = Polygon(c["quad"])
                    d = c["quad"][1] - c["quad"][0]
                    crossed = min(arms, key=lambda a: Point(a.at(1.0)[0]).distance(shape))
                    free = [k for k, side in enumerate(sides) if not any(crossed is a for a in side) and not any(s.intersects(shape) for s in streams[k])]
                    c["group"] = self.group()
                    # Wide roads need longer green for people: 1.4 m per second
                    seconds = int(np.hypot(*d) / 1.4 + 4)
                    if free:
                        k = max(free, key=lambda k: off(sides[k][0], crossed))
                        phases[k]["green"].append(c["group"])
                        phases[k]["seconds"] = max(phases[k]["seconds"], seconds)
                    else:  # a phase of their own, together with others who found none
                        if phases[-1]["green"][0] in groups:
                            phases.append({"green": [], "seconds": seconds})
                        phases[-1]["green"].append(c["group"])
                        phases[-1]["seconds"] = max(phases[-1]["seconds"], seconds)
            self.signals.append({"id": len(self.signals), "at": at[:2], "phases": phases, "node": n})
            self.make_heads(n, arms)

    def make_heads(self, n, arms):
        """Poles: for cars at the far left corner of the junction, or at the near one if there's no street ahead. For people at both ends of a crosswalk."""
        for arm in arms:
            lanes = self.arriving(arm)
            if not lanes or lanes[0]["signal"] < 0:
                continue
            travel = -arm.away
            yaw = math.degrees(math.atan2(arm.away[1], arm.away[0]))
            spots = []
            for other in arms:
                if other is not arm and abs(turn_angle(travel, other.away)) < 35:
                    at, d = other.at(max(0.5, other.stop - 1.0))
                    spots.append(curbs(self.road, at, d)[0] + left_of(d) * 0.7)
            at, d = arm.at(max(0.3, arm.stop - 5.5))
            spots.append(curbs(self.road, at, d)[1] - left_of(d) * 0.7)
            for spot in spots:
                if contains_xy(self.walk, *spot):
                    self.heads.append((spot, yaw, lanes[0]["signal"], "car"))
                    break
        for c in self.crosswalks:
            if c["node"] != n or c["group"] < 0:
                continue
            q = c["quad"]
            for a, b, inward in ((q[0], q[1], q[3]), (q[2], q[3], q[1])):
                d = (b - a) / np.hypot(*(b - a))
                spot = a - d * 0.8 + (a - inward) / np.hypot(*(a - inward)) * 0.5
                if contains_xy(self.walk, *spot):
                    self.heads.append((spot, math.degrees(math.atan2(d[1], d[0])), c["group"], "walk"))

    def make_yields(self):
        turns = [l for l in self.lanes if l["kind"] == "turn"]
        paths = [LineString(l["path"]) for l in turns]
        rank = {"ahead": 0, "left": 1, "right": 2}
        by_node = defaultdict(list)
        for i, l in enumerate(turns):
            by_node[l["node"]].append(i)
        for n, items in by_node.items():
            for i in items:
                a = turns[i]
                a["yield"] = []
                for j in items:
                    b = turns[j]
                    if a["source"] == b["source"] or not paths[i].distance(paths[j]) < 1.6:
                        continue
                    sa, sb = self.lanes[a["source"]], self.lanes[b["source"]]
                    if sa["signal"] >= 0 and sa["signal"] != sb["signal"]:
                        continue  # never green at the same time
                    weight = lambda l: (rank[l["side"]], -l["street"].width) if sa["signal"] >= 0 else (-round(l["street"].width / 3), rank[l["side"]])
                    if weight(b) < weight(a):
                        a["yield"].append(b["id"])


# ---- Sidewalks ----

class Walk:
    """Where people walk: nodes in the middle of the sidewalks, more of them where it's wide, joined by edges that stay on the sidewalk."""

    def __init__(self, city):
        self.city = city
        plan, areas = city.plan, city.areas
        window = box(-HALF - 10, -HALF - 10, HALF + 10, HALF + 10)
        streets = areas["road"].intersection(PEDESTRIAN)
        solid = unary_union([b["shape"].buffer(0.35) for i, b in enumerate(plan["buildings"]) if i not in PASSAGES and b["shape"].intersects(window) and b["top"] - b["level"] > 2.5])
        area = unary_union([areas["sidewalk"].buffer(0.05), streets.buffer(0.05)]).intersection(window).difference(solid)
        # Narrow alleys that no car uses belong to people as well
        used = unary_union([LineString(l["path"]).buffer(2.4) for l in city.lanes])
        alleys = [g for g in base.only_areas(areas["road"].intersection(window).difference(unary_union([used, solid])).buffer(-0.7).buffer(0.7)).geoms if g.area > 60 and g.length > 40]
        self.alleys = unary_union([g for g in alleys if g.distance(used) < 6])
        area = base.only_areas(unary_union([area, self.alleys.buffer(0.3)]).buffer(0.2).buffer(-0.2))
        self.area = MultiPolygon([g for g in area.geoms if g.area > 14])
        self.inner = self.area.buffer(-0.25)
        prepare(self.area)
        prepare(self.inner)
        self.nodes, self.edges, self.keys = [], [], set()

    def add(self, x, y, free):
        self.nodes.append((float(x), float(y), float(free)))
        return len(self.nodes) - 1

    def link(self, a, b, width, group=-1):
        key = (min(a, b), max(a, b))
        if a != b and key not in self.keys:
            self.keys.add(key)
            self.edges.append((a, b, width, group))

    def clear(self, a, b, shape=None):
        return (shape or self.inner).covers(LineString((self.nodes[a][:2], self.nodes[b][:2])))

    def build(self):
        nodes, edges = trace(self.area, HALF + 10, 0.25)
        net = Net(nodes, edges)
        net.tidy(lambda net, a, b, p: net.length(p) < 1.5 * max(net.nodes[a][2], net.nodes[b][2]) + 2.0,
                 lambda net, a, b, p: net.length(p) < 0.6 * (net.nodes[a][2] + net.nodes[b][2]) + 1)
        name = {}

        def corner(n):
            if n not in name:
                x, y, r = net.nodes[n]
                name[n] = self.add(x, y, r)
            return name[n]

        for a, b, p in net.edges.values():
            line, s = along(p, 0.5)
            self.string(line, corner(a), corner(b))
        self.fill_wide()
        far = [bool(np.hypot(*np.subtract(self.nodes[a][:2], self.nodes[b][:2])) > 24) for a, b, _, _ in self.edges]
        self.edges = [e for e, f in zip(self.edges, far) if not f]
        self.join_crosswalks()
        self.join_parts()

    def string(self, line, first, last):
        """Nodes along a line, about 11 m apart, closer in bends so that the straight pieces stay on the sidewalk."""
        def split(i, j, a, b):
            length = (j - i) * 0.5
            piece = LineString((self.nodes[a][:2], self.nodes[b][:2]))
            if length < 3 or (length < 14 and self.inner.covers(piece)):
                self.link(a, b, round(2 * float(np.percentile(line[i:j + 1, 2], 20)), 2))
                return
            k = (i + j) // 2
            m = self.add(*line[k])
            split(i, k, a, m)
            split(k, j, m, b)
        n = len(line) - 1
        # Even pieces first, so that nodes don't bunch up
        count = max(1, round(n * 0.5 / 11))
        stops = [round(n * i / count) for i in range(count + 1)]
        ids = [first] + [self.add(*line[k]) for k in stops[1:-1]] + [last]
        for i, j, a, b in zip(stops, stops[1:], ids, ids[1:]):
            split(i, j, a, b)

    def fill_wide(self):
        """Squares and wide sidewalks get a loose grid of extra nodes."""
        free = distance_transform_edt(raster(self.area, HALF + 10, 0.5)) * 0.5
        have = np.array(self.nodes)[:, :2]
        extra = []
        half = HALF + 10
        for i, x in enumerate(np.arange(-HALF, HALF, 7.0)):
            for y in np.arange(-HALF + 3.5 * (i % 2), HALF, 7.0):
                room = free[int((x + half) / 0.5), int((y + half) / 0.5)]
                if room > 2.2 and np.hypot(*(have - (x, y)).T).min() > 4.5:
                    extra.append(self.add(x, y, room))
        points = np.array(self.nodes)[:, :2]
        new = set(extra)
        for tri in Delaunay(points).simplices:
            for a, b in ((tri[0], tri[1]), (tri[1], tri[2]), (tri[2], tri[0])):
                if (a in new or b in new) and np.hypot(*(points[a] - points[b])) < 15 and self.clear(a, b):
                    self.link(int(a), int(b), round(2 * min(self.nodes[a][2], self.nodes[b][2]), 2))

    def nearest(self, at, count, reach, skip=()):
        points = np.array(self.nodes)[:, :2]
        order = np.argsort(np.hypot(*(points - at).T))
        found = []
        for k in order[:60]:
            if len(found) == count or np.hypot(*(points[k] - at)) > reach:
                break
            if int(k) not in skip and self.area.covers(LineString((at, points[k]))):
                found.append(int(k))
        return found

    def join_crosswalks(self):
        """Every crosswalk gets a node at both curbs, or two of them if it's wide."""
        self.crossing_nodes = set()
        landings = defaultdict(list)
        for c in self.city.crosswalks:
            q = c["quad"]
            across = (q[1] - q[0]) / np.hypot(*(q[1] - q[0]))
            depth = np.hypot(*(q[3] - q[0]))
            parts = (0.27, 0.73) if depth > 4.5 else (0.5,)
            for t in parts:
                ends = []
                for p, out in ((q[0] * (1 - t) + q[3] * t, -across), (q[1] * (1 - t) + q[2] * t, across)):
                    for reach in (1.0, 0.6, 1.6, 2.4, 0.2, 3.4):
                        at = p + out * reach
                        if contains_xy(self.area, *at):
                            ends.append(at)
                            break
                if len(ends) < 2:
                    continue
                ids = []
                for at in ends:
                    near = self.nearest(at, 3, 16, self.crossing_nodes)
                    k = self.add(at[0], at[1], min(1.5, depth / 2))
                    self.crossing_nodes.add(k)
                    for other in near:
                        self.link(k, other, 2.0)
                    ids.append(k)
                    if c["group"] == getattr(self.city, "scramble", None):
                        landings[c["node"]].append(k)
                self.link(ids[0], ids[1], round(float(depth / len(parts)), 2), c["group"])
        # The scramble: straight lines between all corners
        for ids in landings.values():
            for i, a in enumerate(ids):
                for b in ids[i + 1:]:
                    p, q = np.array(self.nodes[a][:2]), np.array(self.nodes[b][:2])
                    line = LineString((p, q))
                    if 9 < np.hypot(*(p - q)) < 48 and line.intersection(self.city.areas["road"]).length > 0.55 * line.length:
                        self.link(a, b, 3.0, self.city.scramble)

    def parts(self):
        from scipy.sparse import coo_matrix
        from scipy.sparse.csgraph import connected_components
        a, b = np.array([e[:2] for e in self.edges]).T
        return connected_components(coo_matrix((np.ones(len(a)), (a, b)), (len(self.nodes),) * 2), directed=False)[1]

    def join_parts(self):
        """Side streets without a crosswalk cut the sidewalks into pieces. Each piece gets a crosswalk at the shortest way over a narrow road."""
        road = self.city.areas["road"]
        ground = unary_union([road.buffer(0.1), self.area.buffer(0.3)])
        prepare(ground)
        points = np.array(self.nodes)[:, :2]
        part = self.parts()
        size = np.bincount(part)
        owner = {k: k for k in range(len(size))}

        def top(k):
            while owner[k] != k:
                k = owner[k]
            return k

        lanes = [LineString(l["path"]) for l in self.city.lanes if l["kind"] == "lane"]
        lane_tree = STRtree(lanes)
        quads = [Polygon(c["quad"]) for c in self.city.crosswalks]
        pairs = [(float(np.hypot(*(points[a] - points[b]))), a, b) for a, b in cKDTree(points).query_pairs(17) if part[a] != part[b]]
        made = 0
        for length, a, b in sorted(pairs):
            if top(part[a]) == top(part[b]) or min(size[part[a]], size[part[b]]) < 4:
                continue
            line = LineString((points[a], points[b]))
            wet = line.intersection(road).length
            if wet > 12.5 or not ground.covers(line) or len({round(lanes[i].coords[0][0], 2) for i in lane_tree.query(line, predicate="intersects")}) > 2:
                continue
            group = -1
            if wet > 1.5:
                d = (points[b] - points[a]) / length
                middle = line.intersection(road).centroid
                at = np.array((middle.x, middle.y))
                rows = []
                for side in (1.5, -1.5):
                    m = at + left_of(d) * side
                    back, ahead = road_width(self.city.road, m, np.array((d[1], -d[0])), 20)
                    rows.append((m - d * back, m + d * ahead, back + ahead))
                quad = np.array((rows[0][0], rows[0][1], rows[1][1], rows[1][0]))
                if max(rows[0][2], rows[1][2]) > 15 or min(rows[0][2], rows[1][2]) < 1.5 or any(Polygon(quad).intersects(q) for q in quads):
                    continue
                self.city.crosswalks.append({"node": None, "quad": quad, "arm": None, "group": -1})
                quads.append(Polygon(quad))
                made += 1
            self.link(a, b, 3.0 if wet > 1.5 else 1.5, group)
            owner[top(part[a])] = top(part[b])
        print("crosswalks added to join sidewalks:", made)

    def keep_connected(self):
        """Drops what nobody could reach."""
        part = self.parts()
        size = np.bincount(part)
        keep = part == size.argmax()
        new = np.cumsum(keep) - 1
        print("walk nodes", len(self.nodes), "kept", int(keep.sum()))
        self.nodes = [n for n, k in zip(self.nodes, keep) if k]
        self.edges = [(int(new[a]), int(new[b]), w, g) for a, b, w, g in self.edges if keep[a]]


# ---- Names, places, parking ----

def name_streets(city):
    """Joins pieces that go straight on into whole streets and gives them names. Returns [(name, points)]."""
    streets = [s for s in city.streets if len(s.line) > 3]
    group = {id(s): s for s in streets}

    def top(s):
        while group[id(s)] is not s:
            s = group[id(s)]
        return s

    at = defaultdict(list)
    for s in streets:
        at[s.a].append((s, directions(s.line[:8])[0]))
        at[s.b].append((s, directions(s.line[::-1][:8])[0]))
    follow = defaultdict(dict)
    for n, ends in at.items():
        pairs = sorted((abs(turn_angle(-d, e)), abs(s.width - o.width), i, j) for i, (s, d) in enumerate(ends) for j, (o, e) in enumerate(ends) if i < j)
        taken = set()
        for angle, wide, i, j in pairs:
            if angle < 38 and i not in taken and j not in taken and wide < 7:
                taken |= {i, j}
                a, b = ends[i][0], ends[j][0]
                if top(a) is not top(b):
                    group[id(top(a))] = top(b)
                    follow[id(a)][n], follow[id(b)][n] = b, a
    chains = defaultdict(list)
    for s in streets:
        chains[id(top(s))].append(s)
    names = {}
    for name, x, y in NAMES:
        s = min(streets, key=lambda s: np.hypot(*(s.line - (x, y)).T).min())
        names.setdefault(id(top(s)), name)
    pool = iter(f"{n}-{e}" for e in ("dori", "zaka", "komichi", "suji") for n in MORE_NAMES)
    result = []
    for key, chain in sorted(chains.items(), key=lambda c: -sum(len(s.line) for s in c[1])):
        length = sum(len(s.line) for s in chain)
        name = names.get(key) or next(pool)
        for s in chain:
            s.name = name
        if length < 45:
            continue
        # Walk along the chain from one end
        s = next((s for s in chain if len(follow[id(s)]) < 2), chain[0])
        n = next((n for n in (s.a, s.b) if n not in follow[id(s)]), s.a)
        line, seen = [], set()
        while s is not None and id(s) not in seen:
            seen.add(id(s))
            line.append(s.line if s.a == n else s.line[::-1])
            n = s.b if s.a == n else s.a
            s = follow[id(s)].get(n)
        points = np.concatenate(line)
        simple = LineString(points).simplify(0.8) if len(points) > 2 else LineString(points)
        result.append((name, [list(p) for p in simple.coords]))
    for s in city.streets:  # short links take the name of the street next to them
        if not hasattr(s, "name"):
            s.name = min(streets, key=lambda o: np.hypot(*(o.line - s.line[0]).T).min()).name
    # The shopping street has no cars, so the lanes don't know it
    result.append(("Hotaru-gai", [[21, -20], [40, -40], [66, -65.5], [73, -95], [80, -121], [91, -155], [103, -181]]))
    return result


def find_places(city):
    walk, plan = city.people, city.plan
    points = np.array(walk.nodes)
    streets = unary_union([city.areas["road"]])
    result = {}
    for name, (x, y, yaw, how) in PLACES.items():
        at = np.array((x, y), "f8")
        if how == "walk":
            near = np.hypot(*(points[:, :2] - at).T) - np.minimum(points[:, 2], 2) * 0.5
            at = points[near.argmin(), :2]
        elif how == "tower":
            tower = max(plan["buildings"], key=lambda b: b["top"] - b["level"])["shape"]
            good = [i for i, p in enumerate(points) if p[2] > 1.4]
            at = points[min(good, key=lambda i: tower.distance(Point(points[i, :2]))), :2]
            aim = np.array(tower.centroid.coords[0]) - at
            yaw = math.degrees(math.atan2(aim[1], aim[0]))
        elif how == "wall":
            # From here, look for the closest edge of the sidewalk that isn't a curb
            best = None
            start = Point(at) if walk.area.contains(Point(at)) else Point(points[np.hypot(*(points[:, :2] - at).T).argmin(), :2])
            for turn in range(0, 360, 10):
                d = np.array((math.cos(math.radians(turn)), math.sin(math.radians(turn))))
                ray = LineString((start, Point(*(np.array(start.coords[0]) + d * 12)))).intersection(walk.area)
                ray = next((g for g in (ray.geoms if hasattr(ray, "geoms") else [ray]) if g.distance(start) < 0.05), None)
                if ray is None or ray.length > 11:
                    continue
                end = np.array(start.coords[0]) + d * ray.length
                if streets.distance(Point(*(end + d * 0.4))) > 0.5 and (best is None or ray.length < best[0]):
                    best = (ray.length, end - d * 0.42, turn + 180)
            at, yaw = best[1], best[2]
        z = city.height(*at) + (base.CURB if contains_xy(city.walk, *at) or how == "exact" else 0)
        result[name] = (at, z, (yaw + 180) % 360 - 180)
    return result


def find_parking(city):
    """Free spots at the curb: a car fits between the lane and the sidewalk, and it isn't near a junction or a crosswalk."""
    road = city.areas["road"]
    quads = unary_union([Polygon(c["quad"]).buffer(5.5) for c in city.crosswalks])
    turns = unary_union([LineString(l["path"]).buffer(2.0) for l in city.lanes if l["kind"] == "turn"])
    lanes = unary_union([LineString(l["path"]) for l in city.lanes])
    inside = road.buffer(-0.02)
    for shape in (inside, quads, turns, lanes):
        prepare(shape)
    spots, taken = [], []
    for lane in city.lanes:
        if lane["kind"] != "lane":
            continue
        line, _ = along(lane["path"], 1.0)
        d = directions(line)
        sides = [-1] if lane["index"] == 0 else []
        street = lane["street"]
        if street.lanes[1] + street.lanes[-1] == 1:
            sides.append(1)
        for side in sides:
            last = -99
            for i in range(9, len(line) - 9):
                if i - last < 6.6:
                    continue
                left, right = road_width(road, line[i], d[i], 12)
                room = left if side < 0 else right
                at = line[i] - left_of(d[i]) * side * (room - 1.08)
                if room - 1.08 < 2.25 or room > 7.5:
                    continue
                u, v = d[i], left_of(d[i])
                body = Polygon([at + u * a * 2.45 + v * b * 1.0 for a, b in ((1, 1), (1, -1), (-1, -1), (-1, 1))])
                if not inside.contains(body) or quads.intersects(body) or turns.intersects(body) or lanes.distance(body) < 1.15 or any(np.hypot(*(at - t)) < 6.0 for t in taken):
                    continue
                taken.append(at)
                spots.append((at, math.degrees(math.atan2(u[1], u[0])), street.width > 9.5 and side < 0))
                last = i
    return spots


# ---- Output ----

def cm(*values):
    return [round(float(v) * 100, 1) for v in values]


def save(city, folder=OUT):
    height, walk = city.height, city.people
    names = name_streets(city)
    lanes = []
    for l in city.lanes:
        p = np.asarray(l["path"])
        lane = {"id": l["id"], "road": l["street"].name, "points": [cm(x, y, z) for (x, y), z in zip(p, height(p[:, 0], p[:, 1]))], "width": round(l["width"] * 100), "speed": round(l["speed"]),
                "next": l["next"], "left": l["left"], "right": l["right"], "signal": l["signal"], "kind": l["kind"]}
        if l.get("yield"):
            lane["yield"] = l["yield"]
        lanes.append(lane)
    p = np.array(walk.nodes)
    z = height(p[:, 0], p[:, 1]) + np.where(contains_xy(city.walk, p[:, 0], p[:, 1]), city.lift(p[:, 0], p[:, 1]), 0.0)
    window = 512.0
    data = {
        "lanes": lanes,
        "signals": [{"id": s["id"], "at": cm(*s["at"], height(*s["at"])), "phases": s["phases"]} for s in city.signals],
        "walk": {"nodes": [cm(a, b, c, r) for (a, b, r), c in zip(p, z)], "edges": [[a, b, round(w * 100), g] for a, b, w, g in walk.edges]},
        "crosswalks": [{"group": c["group"], "corners": [cm(*q, height(*q)) for q in c["quad"]]} for c in city.crosswalks],
        "heads": [cm(*spot, height(*spot) + city.lift(*spot)[0]) + [round((yaw + 180) % 360 - 180, 1), group, kind] for spot, yaw, group, kind in city.heads],
        "places": {name: cm(*at, z) + [round(yaw, 1)] for name, (at, z, yaw) in city.places.items()},
        "streets": [{"name": name, "points": [cm(*q) for q in line]} for name, line in names],
        "parking": [cm(*at, height(*at)) + [round(yaw, 1)] for at, yaw, _ in city.parking],
        "passages": find_passages(city),
        "minimap": {"file": "minimap.png", "min": cm(-window, -window), "max": cm(window, window)},
    }
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "city.json").write_text(json.dumps(data, separators=(",", ":"), ensure_ascii=False))
    print("lanes %d (%.1f km), signals %d, crosswalks %d, heads %d, walk nodes %d, edges %d, streets %d, parking %d" % (
        len(lanes), sum(LineString(l["path"]).length for l in city.lanes if l["kind"] == "lane") / 1000, len(city.signals), len(city.crosswalks), len(city.heads), len(p), len(walk.edges), len(names), len(city.parking)))
    return data


def find_passages(city):
    """Where cars and people pass below a building."""
    paths = unary_union([LineString(l["path"]).buffer(l["width"] / 2 + 1.2, cap_style="flat") for l in city.lanes])
    result = []
    for i in PASSAGES:
        b = city.plan["buildings"][i]
        opening = base.only_areas(b["shape"].intersection(unary_union([paths, city.areas["road"], city.areas["sidewalk"]])).buffer(-0.3).buffer(0.3))
        for g in opening.geoms:
            if g.area > 12:
                result.append({"building": i, "id": b["id"], "corridor": [cm(*q) for q in g.exterior.simplify(0.1).coords[:-1]], "clearance": 520})
    return result


def draw_minimap(city, folder=OUT, size=2048, window=512.0, fine=2):
    """Clean shapes on dark navy: north is up."""
    n = size * fine
    picture = Image.new("RGB", (n, n), (8, 12, 25))
    scale = n / (2 * window)
    view = box(-window, -window, window, window)

    def fill(shape, color, line=None, strength=255):
        """Through a mask, so that holes stay open"""
        mask = Image.new("L", (n, n), 0)
        draw = ImageDraw.Draw(mask)
        rings = []
        for g in base.only_areas(shape).geoms:
            if g.intersects(view):
                for ring, value in [(g.exterior, strength)] + [(h, 0) for h in g.interiors]:
                    rings.append([((c[1] + window) * scale, (window - c[0]) * scale) for c in ring.coords])
                    draw.polygon(rings[-1], fill=value)
        picture.paste(color, (0, 0), mask)
        if line:
            draw = ImageDraw.Draw(picture)
            for ring in rings:
                draw.line(ring, fill=line, width=fine)

    areas, houses = city.areas, city.plan["buildings"]
    road, streets = areas["road"], unary_union([areas["road"], areas["sidewalk"], areas["island"]])
    fill(streets.buffer(7).buffer(-5.5), (15, 21, 40))
    for low, high, color, line in ((-99, 12, (24, 32, 58), (33, 44, 77)), (12, 45, (28, 38, 68), (41, 54, 92)), (45, 999, (35, 47, 84), (57, 74, 120))):
        fill(MultiPolygon([p for b in houses if low <= b["top"] - b["level"] < high for p in base.only_areas(b["shape"]).geoms]), color, line)
    fill(areas["sidewalk"], (44, 57, 90))
    fill(road, (88, 107, 150))
    fill(road.intersection(PEDESTRIAN), (68, 85, 126))
    for q in QUIET[:3]:
        fill(road.intersection(q), (76, 94, 136))
    fill(areas["island"], (36, 98, 84))
    fill(unary_union([Polygon(c["quad"]) for c in city.crosswalks]), (138, 157, 198))
    rails = [Polygon([q[:2] for q in ring]) for o in city.plan["objects"] if o["kind"] == "Bridge" for rings in o["polygons"] for ring in rings[:1] if len(ring) > 2]
    fill(unary_union([r.buffer(0.05) for r in rails if r.is_valid and r.area > 0.5]).buffer(0.4).buffer(-0.4), (30, 40, 74), (116, 138, 188), 105)  # the street below stays visible
    for i in PASSAGES:
        fill(houses[i]["shape"].buffer(-0.4).intersection(streets), (52, 67, 108))
    picture = picture.resize((size, size), Image.LANCZOS)
    picture.save(Path(folder) / "minimap.png", optimize=True)


def build(plan=None):
    """The whole traffic plan. streets.py uses it as well."""
    sys.setrecursionlimit(5000)
    city = City(plan or base.load())
    city.make_junctions()
    city.make_crosswalks()
    city.make_lanes()
    city.make_turns()
    city.prune()
    city.make_signals()
    city.make_yields()
    city.people = Walk(city)
    city.people.build()
    city.people.keep_connected()
    city.places, city.parking = find_places(city), find_parking(city)
    return city


if __name__ == "__main__":
    city = build()
    save(city)
    draw_minimap(city)
