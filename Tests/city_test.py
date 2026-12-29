"""Checks the traffic plan Content/City/city.json and the ground made from it. Prints every failure and ends with 1 if there is one.

    neon-assets/tools/venv/bin/python Tests/city_test.py        (about 20 seconds)

The tiles of the ground are only checked if they exist in neon-assets/build/streets.
"""
import json
import math
import struct
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np
import shapely
from PIL import Image
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
from scipy.spatial import cKDTree
from shapely import STRtree, prepare
from shapely.geometry import LineString, MultiPolygon, Point, Polygon
from shapely.ops import unary_union

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "Tools/city"))
import base
import graph

BUILD = Path.home() / "UnrealProjects/neon-assets/build/streets"
PLACES = {"Crossing", "StationSquare", "FoxStatue", "ShoppingStreetGate", "NorthAvenue", "WestFork", "UnderTheRailway", "EastAvenue", "StationFront", "TowerPlaza",
          "BackAlley1", "BackAlley2", "BackAlley3", "Garage", "PoliceBox", "PowerBox1", "PowerBox2", "PowerBox3"}
failures = 0


def check(good, name, details=""):
    global failures
    failures += not good
    print("ok  " if good else "FAIL", name, details)


def some(items):
    return f"{len(items)} wrong, for example {items[:4]}" if items else ""


def turn(a, b):
    return abs(math.degrees(math.atan2(a[0] * b[1] - a[1] * b[0], a[0] * b[0] + a[1] * b[1])))


def parts(count, links):
    a, b = np.array(links).T
    return coo_matrix((np.ones(len(a)), (a, b)), (count, count)).tocsr()


def lanes(city, plan, areas):
    all_lanes = city["lanes"]
    paths = [np.array(l["points"]) / 100 for l in all_lanes]
    lines = [LineString(p[:, :2]) for p in paths]
    check(all(l["id"] == i for i, l in enumerate(all_lanes)), "lane numbers are positions in the list")
    total = sum(g.length for g, l in zip(lines, all_lanes) if l["kind"] == "lane") / 1000
    check(total >= 5, "at least 5 km of lanes", f"{total:.1f} km")

    road = areas["road"].buffer(0.15)
    prepare(road)
    check(not (bad := [i for i, g in enumerate(lines) if not road.covers(g) and g.difference(road).length > 0.3]), "lanes stay on the road", some(bad))
    houses = [b["shape"] for i, b in enumerate(plan["buildings"]) if i not in graph.PASSAGES]
    tree = STRtree(houses)
    bodies = [g.buffer(0.9, cap_style="flat") for g in lines]
    hits = tree.query(bodies, predicate="intersects").T
    check(not (bad := sorted({int(i) for i, k in hits if bodies[i].intersection(houses[k]).area > 0.05})), "cars don't touch buildings", some(bad))

    apart, kinks = [], []
    for i, l in enumerate(all_lanes):
        end = paths[i][-1, :2] - paths[i][-2, :2]
        for n in l["next"]:
            start = paths[n][1, :2] - paths[n][0, :2]
            if np.hypot(*(paths[n][0, :2] - paths[i][-1, :2])) > 0.3 or turn(end, start) > 15:
                apart.append((i, n))
        steps = np.diff(paths[i][:, :2], axis=0)
        if any(turn(a, b) > 34 for a, b in zip(steps, steps[1:])):
            kinks.append(i)
    check(not apart, "the next lane starts where the last one ends", some(apart))
    check(not kinks, "no sharp kinks", some(kinks))
    gaps = np.concatenate([np.hypot(*np.diff(p[:, :2], axis=0).T) for p in paths])
    check(gaps.max() < 6, "points at most 6 m apart", f"{np.median(gaps):.1f} m in the middle, {gaps.max():.1f} m at most")
    height = np.concatenate([p[:, 2] - plan["ground"].height(p[:, 0], p[:, 1]) for p in paths])
    check(np.abs(height).max() < 0.02, "lanes lie on the ground", f"{np.abs(height).max() * 100:.1f} cm off at most")

    links = [(i, n) for i, l in enumerate(all_lanes) for n in l["next"]] + [(i, l[s]) for i, l in enumerate(all_lanes) for s in ("left", "right") if l[s] >= 0]
    net = parts(len(all_lanes), links)
    _, part = connected_components(net, connection="strong")
    main = part == np.bincount(part).argmax()
    ends, starts = main.copy(), main.copy()
    for _ in range(200):
        starts |= net @ starts > 0  # these lead into the main part
        ends |= net.T @ ends > 0  # these are reached from it
    out = np.array([not l["next"] for l in all_lanes])
    border = np.array([max(abs(p[-1, 0]), abs(p[-1, 1])) > graph.HALF - 12 for p in paths])
    check(not (bad := np.nonzero(~(starts | ends))[0].tolist()), "every lane belongs to the network", some(bad))
    check(not (bad := np.nonzero(out & ~border)[0].tolist()), "lanes only end at the edge of the map", some(bad))
    length = sum(lines[i].length for i in np.nonzero(main)[0]) / 1000
    check(main.sum() > 300, "one large part where every lane reaches every other", f"{main.sum()} of {len(main)} lanes, {length:.1f} km")
    for i, l in enumerate(all_lanes):
        for side, back in (("left", "right"), ("right", "left")):
            if l[side] >= 0 and all_lanes[l[side]][back] != i:
                check(False, "neighbors know each other", f"{i} {side}")
    return paths, lines


def signals(city, lines):
    groups = {g for s in city["signals"] for p in s["phases"] for g in p["green"]}
    used = {l["signal"] for l in city["lanes"]} | {c["group"] for c in city["crosswalks"]} | {e[3] for e in city["walk"]["edges"]} | {h[4] for h in city["heads"]}
    check(used - {-1} <= groups, "every group turns green in some phase", str(sorted(used - {-1} - groups)[:5]))
    together = {(a, b) for s in city["signals"] for p in s["phases"] for a in p["green"] for b in p["green"]}
    quads = [(c["group"], Polygon([q[:2] for q in c["corners"]])) for c in city["crosswalks"] if c["group"] >= 0]
    check(all(q.is_valid for _, q in quads), "crosswalks are clean shapes")
    # Straight on over a crosswalk whose people have green at the same time. Cars that turn have to wait for them, that's normal.
    bad = []
    for l in city["lanes"]:
        if l["signal"] < 0:
            continue
        for n in l["next"]:
            m = city["lanes"][n]
            path = np.array(m["points"])[:, :2]
            if m["kind"] == "turn" and turn(path[1] - path[0], path[-1] - path[-2]) < 25:
                bad += [(l["id"], g) for g, q in quads if (l["signal"], g) in together and LineString(path).intersects(q)]
    check(not bad, "nobody drives straight through people who have green", some(bad))
    # Two streams that cross, both going straight, never have green together
    bad = []
    at = defaultdict(list)
    for l in city["lanes"]:
        for n in l["next"]:
            m = city["lanes"][n]
            path = np.array(m["points"])[:, :2]
            if l["signal"] >= 0 and m["kind"] == "turn" and turn(path[1] - path[0], path[-1] - path[-2]) < 25:
                at[next(i for i, s in enumerate(city["signals"]) if any(l["signal"] in p["green"] for p in s["phases"]))].append((l["signal"], LineString(path), n))
    for streams in at.values():
        for i, (g, a, m) in enumerate(streams):
            bad += [(m, n) for h, b, n in streams[:i] if (g, h) in together and a.crosses(b) and turn(np.subtract(a.coords[-1], a.coords[0]), np.subtract(b.coords[-1], b.coords[0])) > 40]
    check(not bad, "crossing streams never have green together", some(bad))
    scramble = max(city["signals"], key=lambda s: len(s["phases"]) * 100 - math.hypot(*s["at"][:2]) / 100)
    check(any(p["seconds"] >= 25 for p in scramble["phases"]) and math.hypot(*scramble["at"][:2]) < 3000, "the crossing has a long phase for everybody on foot", str([p["seconds"] for p in scramble["phases"]]))
    waiting = [c for c in city["crosswalks"] if c["group"] >= 0]
    check(len(waiting) >= 20, "crosswalks with signals", f"{len(waiting)} of {len(city['crosswalks'])}, {len(city['signals'])} signals, {len(city['heads'])} heads")


def walking(city, plan, areas):
    nodes, edges = np.array(city["walk"]["nodes"]) / 100, city["walk"]["edges"]
    _, part = connected_components(parts(len(nodes), [e[:2] for e in edges]), directed=False)
    check(part.max() == 0, "all sidewalks hang together", f"{len(nodes)} nodes, {len(edges)} edges, {part.max() + 1} parts")
    lines = [LineString(nodes[e[:2], :2]) for e in edges]
    quads = unary_union([Polygon([(x / 100, y / 100) for x, y, _ in c["corners"]]).buffer(1.2) for c in city["crosswalks"]])
    cars = unary_union([LineString(np.array(l["points"])[:, :2] / 100) for l in city["lanes"]])
    prepare(cars)
    # Alleys without lanes belong to people, so what counts is whether cars drive there
    bad = [i for i, (g, e) in enumerate(zip(lines, edges)) if e[3] < 0 and g.intersects(cars) and not quads.covers(g.intersection(cars))]
    check(not bad, "walking paths only cross lanes on crosswalks", some([(i, [round(v) for v in lines[i].coords[0]]) for i in bad]))
    road = areas["road"].difference(unary_union([graph.PEDESTRIAN, quads, *[q for q in graph.QUIET if q.geom_type == "Polygon"]]))
    near = unary_union([LineString(np.array(l["points"])[:, :2] / 100).buffer(1.3) for l in city["lanes"]]).intersection(road)
    prepare(near)
    bad = [i for i, (g, e) in enumerate(zip(lines, edges)) if e[3] < 0 and near.intersects(g) and near.intersection(g).length > 1.5]
    check(len(bad) < len(edges) * 0.01, "walking paths stay off the lanes", some(bad))
    houses = [b["shape"].buffer(-0.35) for i, b in enumerate(plan["buildings"]) if i not in graph.PASSAGES and b["top"] - b["level"] > 2.5]
    hits = STRtree(houses).query(lines, predicate="intersects").T
    bad = sorted({int(i) for i, k in hits if lines[i].intersection(houses[k]).length > 0.4})
    check(len(bad) < len(edges) * 0.01, "walking paths don't lead through buildings", some(bad))
    length = np.array([g.length for g in lines])
    check(length.max() < 52, "edges aren't too long", f"{np.median(length):.1f} m in the middle, {length.max():.1f} m at most")
    return nodes


def places(city, plan, areas, nodes):
    found = city["places"]
    check(PLACES <= set(found), "all places exist", str(sorted(PLACES - set(found))))
    tree = cKDTree(nodes[:, :2])
    lanes = STRtree([LineString(np.array(l["points"])[:, :2] / 100) for l in city["lanes"]])
    houses = STRtree([b["shape"] for i, b in enumerate(plan["buildings"]) if i not in graph.PASSAGES])
    for name, (x, y, z, yaw) in sorted(found.items()):
        x, y, z = x / 100, y / 100, z / 100
        walk = tree.query((x, y))[0]
        drive = lanes.geometries[lanes.query_nearest(Point(x, y))[0]].distance(Point(x, y))
        inside = len(houses.query(Point(x, y), predicate="within")) > 0
        above = z - float(plan["ground"].height(x, y))
        check(min(walk, drive if name in ("Garage", "Crossing") else 99) < 9 and not inside and -0.05 < above < 0.2, f"{name} can be reached", f"walk {walk:.1f} m, lane {drive:.1f} m, {above:.2f} m above the road")
    middle = np.array(found["Crossing"][:2]) / 100
    for name in ("PowerBox1", "PowerBox2", "PowerBox3"):
        far = float(np.hypot(*(np.array(found[name][:2]) / 100 - middle)))
        check(50 < far < 170, f"{name} is at the right distance", f"{far:.0f} m")
    spots = np.array(city["parking"])
    check(len(spots) >= 80, "enough parking", str(len(spots)))
    points = shapely.points(spots[:, :2] / 100)
    centers = STRtree([LineString(np.array(l["points"])[:, :2] / 100) for l in city["lanes"]])
    apart = centers.query_nearest(points, return_distance=True, all_matches=False)[1]
    check(apart.min() > 1.9, "parked cars leave the lanes free", f"{apart.min():.2f} m to the middle of a lane at least")
    check(cKDTree(spots[:, :2] / 100).query(spots[:, :2] / 100, k=2)[0][:, 1].min() > 5, "parked cars don't overlap")
    walk = unary_union([areas["sidewalk"], areas["island"]]).buffer(0.1)
    bad = [i for i, h in enumerate(city["heads"]) if not walk.contains(Point(h[0] / 100, h[1] / 100))]
    check(not bad, "signals stand on the sidewalk", some(bad))
    check(len({s["name"] for s in city["streets"]}) > 40, "streets have names", str(len(city["streets"])))
    picture = Image.open(ROOT / "Content/City" / city["minimap"]["file"])
    check(picture.size == (2048, 2048), "the minimap has the right size", str(picture.size))


def triangles(file):
    """All corners of the triangles in a .glb, in meters, x north, y east, z up"""
    data = file.read_bytes()
    size = struct.unpack("<I", data[12:16])[0]
    head = json.loads(data[20:20 + size])
    blob = data[28 + size:]
    result = []

    def read(k, kind, width):
        a = head["accessors"][k]
        return np.frombuffer(blob, kind, a["count"] * width, head["bufferViews"][a["bufferView"]]["byteOffset"]).reshape(-1, width)

    for p in head["meshes"][0]["primitives"]:
        points = read(p["attributes"]["POSITION"], "<f4", 3)[:, (0, 2, 1)]
        result.append(points[read(p["indices"], "<u4", 1).ravel()].reshape(-1, 3, 3))
    return np.concatenate(result)


def ground():
    files = sorted(BUILD.glob("SM_Ground_*.glb"))
    if not files:
        print("--   no tiles to check")
        return
    rims, holes, wrong, count = {}, [], [], 0
    for file in files:
        size = 160 if "_L" in file.stem else 80
        t = triangles(file).astype("f8")
        count += len(t)
        a, b = t[:, 1, :2] - t[:, 0, :2], t[:, 2, :2] - t[:, 0, :2]
        flat = (a[:, 0] * b[:, 1] - a[:, 1] * b[:, 0]) / 2  # clockwise in (x, y) looks up
        if abs(-flat.sum() - size * size) > 0.5:
            holes.append((file.stem, round(-flat.sum() - size * size, 2)))
        # Files have 32 bits per number, which leaves thin slivers with a little area on either side
        if (flat > 0.02).any():
            wrong.append((file.stem, round(float(flat[flat > 0.02].sum()), 3)))
        x, y = ((int(v) * 80 - 640) for v in file.stem.replace("L", "").split("_")[2:])
        top = t[np.abs(flat) > 1e-9].reshape(-1, 3)
        for axis, value, key in ((0, x, ("x", x)), (0, x + size, ("x", x + size)), (1, y, ("y", y)), (1, y + size, ("y", y + size))):
            mine = defaultdict(set)
            for p in top[np.abs(top[:, axis] - value) < 1e-4]:
                mine[int(round(p[1 - axis] * 250))].add(round(float(p[2]), 3))
            rims.setdefault(key, []).append((file.stem, mine))
    check(not holes, "tiles have no holes and no overlaps", some(holes))
    check(not wrong, "no triangle faces down", some(wrong))
    # Every point on a border exists in both tiles at the same height. Where a house or a curb ends there, a point has several heights.
    alone, steps, seen = 0, [], 0
    for sides in rims.values():
        places = defaultdict(list)
        for name, mine in sides:
            for place, heights in mine.items():
                places[place].append((name, heights))
        for place, both in places.items():
            if len(both) == 2:
                seen += 1
                steps.append(min(abs(a - b) for a in both[0][1] for b in both[1][1]))
            else:
                alone += 1
    check(max(steps) < 0.03, "tiles meet at the same height", f"{max(steps) * 100:.1f} cm off at most, {seen} points, {alone} only on one side")
    print("     ", len(files), "tiles,", count, "triangles")


def main():
    city = json.loads((ROOT / "Content/City/city.json").read_text())
    plan = base.load()
    areas = graph.make_areas(plan)
    paths, lines = lanes(city, plan, areas)
    signals(city, lines)
    nodes = walking(city, plan, areas)
    places(city, plan, areas, nodes)
    ground()
    print("FAILED" if failures else "PASSED", failures, "failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
