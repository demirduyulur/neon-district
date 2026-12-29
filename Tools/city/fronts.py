"""Where buildings meet a street: the fronts, cut into units of shop width. Shops, signs and buildings all use this list.

A front is a straight piece of a building's outline with a sidewalk or road next to it. Its units run from left to right as
seen from the street. Up to SHOP_HEIGHT above the ground they belong to the shops, above that to signs and windows.
"""
import math
import random

import numpy as np
from shapely import STRtree, prepare
from shapely.geometry import LineString, Point
from shapely.ops import unary_union

import base

SHOP_HEIGHT = 4.4  # meters from the sidewalk to the top of the shop's sign band


def _straight(ring):
    """Corner points of a counterclockwise outline (x north, y east, seen from above it runs clockwise) without the points on straight lines."""
    p = [np.array(c[:2]) for c in ring.coords[:-1]]
    changed = True
    while changed and len(p) > 3:
        changed = False
        for i in range(len(p)):
            a, b, c = p[i - 1], p[i], p[(i + 1) % len(p)]
            u, v = b - a, c - b
            lu, lv = np.hypot(*u), np.hypot(*v)
            if lu < 0.05 or lv < 0.05 or abs(u[0] * v[1] - u[1] * v[0]) / (lu * lv) < math.sin(math.radians(4)) and u @ v > 0:
                del p[i]
                changed = True
                break
    return p


def make_fronts(plan=None):
    """List of fronts:
    building  index in plan["buildings"]
    a, b      ends at ground level (x, y), a is on the left as seen from the street
    out       (x, y) direction from the wall to the street, length 1
    yaw       degrees for things that face the street
    length    meters
    z         height of the ground at the middle, with the curb if there's a sidewalk
    za, zb    the same at the ends
    top       height of the building's top
    rank      0 (back alley) to 1 (the crossing itself): how busy the place is
    near      distance from the middle of the crossing
    units     [{"id", "s0", "s1", "seed"}]: pieces of shop width, s in meters from a
    """
    plan = plan or base.load()
    ground, areas, buildings = plan["ground"], plan["areas"], plan["buildings"]
    street = {k: areas[k].buffer(0) for k in ("road", "sidewalk")}
    for s in street.values():
        prepare(s)
    tree = STRtree([b["shape"] for b in buildings])
    result = []
    for index, b in enumerate(buildings):
        if b["top"] - b["level"] < 4:
            continue
        for part in b["shape"].geoms:
            ring = part.exterior
            if not ring.is_ccw:  # shapely's sense, with x to the right and y up
                ring = type(ring)(list(ring.coords)[::-1])
            corners = _straight(ring)
            for i, first in enumerate(corners):
                second = corners[(i + 1) % len(corners)]
                d = second - first
                length = float(np.hypot(*d))
                if length < 2.4:
                    continue
                d = d / length
                out = np.array((d[1], -d[0]))  # to the right of a counterclockwise outline is outside
                middle = (first + second) / 2
                # What is in front of the wall, at a third, the middle and two thirds?
                score, blocked = [], 0
                for t in (0.2, 0.5, 0.8):
                    at = first + d * length * t
                    found = None
                    for far in (0.5, 1.2, 2.0, 3.0, 4.5):
                        q = Point(*(at + out * far))
                        if any(j != index and buildings[j]["shape"].contains(q) for j in tree.query(q)):
                            blocked += 1
                            break
                        kind = "sidewalk" if street["sidewalk"].contains(q) else "road" if street["road"].contains(q) else None
                        if kind:
                            found = (far, kind)
                            break
                    if found:
                        score.append(found)
                if len(score) < 2:
                    continue
                kind = max(("sidewalk", "road"), key=[k for _, k in score].count)
                curb = base.CURB if kind == "sidewalk" else 0.02
                # Seen from the street, the outline runs from right to left in Unreal's axes, so a and b swap.
                # x north, y east: standing in the street and looking at the wall (direction -out), right is (out_y, -out_x) turned... checked in main().
                look = -out
                right = np.array((-look[1], look[0]))
                a, e = (first, second) if (second - first) @ right > 0 else (second, first)
                near = float(np.hypot(*middle))
                wide = 0
                for far in range(2, 40, 2):
                    q = Point(*(middle + out * far))
                    if any(j != index and buildings[j]["shape"].contains(q) for j in tree.query(q)):
                        break
                    wide = far
                rank = float(np.clip(1.15 - near / 420, 0.1, 1) * np.clip(wide / 22, 0.3, 1))
                n = max(1, round(length / (6.5 if length > 12 else 5.0)))
                dice = random.Random(f"{index}/{i}")
                cuts = [0.0] + sorted(length * (k + dice.uniform(-0.12, 0.12)) / n for k in range(1, n)) + [length]
                result.append({"building": index, "a": tuple(map(float, a)), "b": tuple(map(float, e)), "out": tuple(map(float, out)), "yaw": math.degrees(math.atan2(out[1], out[0])),
                               "length": length, "kind": kind, "z": ground.height(*middle) + curb, "za": ground.height(*a) + curb, "zb": ground.height(*e) + curb,
                               "top": b["top"], "rank": rank, "near": near, "wide": wide,
                               "units": [{"id": f"{index}_{i}_{k}", "s0": s0, "s1": s1, "seed": dice.randrange(1 << 30)} for k, (s0, s1) in enumerate(zip(cuts, cuts[1:]))]})
    result.sort(key=lambda f: f["near"])
    return result


def main():
    import time
    t = time.time()
    fronts = make_fronts()
    units = sum(len(f["units"]) for f in fronts)
    print("fronts", len(fronts), "units", units, "within 200 m", sum(f["near"] < 200 for f in fronts), sum(len(f["units"]) for f in fronts if f["near"] < 200), "%.1f s" % (time.time() - t))
    plan = base.load()
    # Checks: the out direction leaves the building, and standing in the street a is on the left.
    wrong = 0
    for f in fronts:
        m = (np.array(f["a"]) + f["b"]) / 2
        shape = plan["buildings"][f["building"]]["shape"]
        wrong += shape.contains(Point(*(m + np.array(f["out"]) * 0.3))) or not shape.buffer(0.05).contains(Point(*(m - np.array(f["out"]) * 0.05)))
        # Looking north (x+) with east (y+) to the right: right = (-look_y, look_x)
        look = -np.array(f["out"])
        assert (np.array(f["b"]) - f["a"]) @ np.array((-look[1], look[0])) > 0
    print("wrong sides", wrong)
    return fronts


if __name__ == "__main__":
    main()
