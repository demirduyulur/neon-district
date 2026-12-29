"""Reads Japan's official 3D city model (PLATEAU, CityGML 2.0) into plain Python lists.

Positions become meters east, north and up from the middle of the crossing.
"""
import math
import pickle
import xml.etree.ElementTree as ET
from pathlib import Path

# The middle of the crossing. Heights stay as they are, above sea level.
LATITUDE, LONGITUDE = 35.65950, 139.70055

# Meters per degree there, on the GRS80 ellipsoid that the official data uses
_A, _F = 6378137.0, 1 / 298.257222101
_E2 = _F * (2 - _F)
_W = math.sqrt(1 - _E2 * math.sin(math.radians(LATITUDE)) ** 2)
NORTH = math.radians(1) * _A * (1 - _E2) / _W**3
EAST = math.radians(1) * _A / _W * math.cos(math.radians(LATITUDE))


def _tag(element):
    return element.tag.rsplit("}", 1)[1]


def _ring(element):
    v = [float(x) for x in element.text.split()]
    points = [((v[i + 1] - LONGITUDE) * EAST, (v[i] - LATITUDE) * NORTH, v[i + 2]) for i in range(0, len(v), 3)]
    return points[:-1] if len(points) > 1 and points[0] == points[-1] else points


def _polygons(element):
    """Every polygon below an element, as [outer ring, hole, hole, ...]."""
    found = []
    for polygon in element.iter():
        if _tag(polygon) == "Polygon":
            rings = [_ring(p) for p in polygon.iter() if _tag(p) == "posList" and p.text]
            if rings and len(rings[0]) > 2:
                found.append(rings)
    return found


def _objects(path):
    for _, element in ET.iterparse(path, events=("end",)):
        if _tag(element) == "cityObjectMember":
            yield element[0]
            element.clear()


def _text(element, name):
    return next((e.text for e in element.iter() if _tag(e) == name and e.text), None)


def _id(element):
    return next((v for k, v in element.attrib.items() if k.endswith("}id")), "")


def read_buildings(path):
    """Detailed buildings have walls, roofs and extras. Simple ones only have a footprint and two heights."""
    result = []
    for b in _objects(path):
        item = {"id": _id(b), "usage": _text(b, "usage"), "floors": _text(b, "storeysAboveGround"), "wall": [], "roof": [], "extra": [], "footprint": [], "low": 0.0, "high": 0.0}
        for e in b.iter():
            tag = _tag(e)
            if tag == "WallSurface":
                item["wall"] += _polygons(e)
            elif tag == "RoofSurface":
                item["roof"] += _polygons(e)
            elif tag == "BuildingInstallation":
                item["extra"] += _polygons(e)
            elif tag == "lod1Solid":
                solid = _polygons(e)
                heights = [p[2] for rings in solid for p in rings[0]]
                if heights:
                    item["low"], item["high"] = min(heights), max(heights)
                    flat = [r for r in solid if max(p[2] for p in r[0]) - min(p[2] for p in r[0]) < 0.01 and abs(r[0][0][2] - item["low"]) < 0.01]
                    item["footprint"] = flat[0] if flat else []
        result.append(item)
    return result


def read_roads(path):
    """Road surfaces by kind. 1000 and 1020 are lanes and crossings, 2000 sidewalks, 3000 islands."""
    result = []
    for r in _objects(path):
        for e in r.iter():
            if _tag(e) in ("TrafficArea", "AuxiliaryTrafficArea"):
                for part in e:
                    if _tag(part) in ("lod2MultiSurface", "lod3MultiSurface"):
                        result.append({"road": _id(r), "function": _text(e, "function"), "lod": int(_tag(part)[3]), "polygons": _polygons(part)})
            elif _tag(e) == "lod1MultiSurface":
                result.append({"road": _id(r), "function": "outline", "lod": 1, "polygons": _polygons(e)})
    return result


def read_objects(path):
    """Bridges, trees and street furniture: the most detailed polygons of each object."""
    result = []
    for o in _objects(path):
        levels = {}
        for e in o.iter():
            tag = _tag(e)
            if tag.startswith("lod") and tag[3:4].isdigit() and len(e):
                levels.setdefault(tag[3], []).extend(_polygons(e))
        levels = {k: v for k, v in levels.items() if v}
        if levels:
            result.append({"kind": _tag(o), "id": _id(o), "function": _text(o, "function"), "lod": int(max(levels)), "polygons": levels[max(levels)]})
    return result


def load(folder, cache):
    """Everything in the folder, from the cache if the files haven't changed."""
    files = sorted(Path(folder).glob("*_6697_op.gml"))
    stamp = [(f.name, f.stat().st_size) for f in files] + [LATITUDE, LONGITUDE, Path(__file__).stat().st_mtime]
    cache = Path(cache)
    if cache.exists():
        with cache.open("rb") as f:
            old, city = pickle.load(f)
        if old == stamp:
            return city
    city = {"buildings": [], "roads": [], "objects": []}
    readers = {"bldg": ("buildings", read_buildings), "tran": ("roads", read_roads), "brid": ("objects", read_objects), "frn": ("objects", read_objects), "veg": ("objects", read_objects)}
    for f in files:
        kind = f.name.split("_")[1]
        if kind in readers:
            key, reader = readers[kind]
            city[key] += reader(f)
    cache.parent.mkdir(parents=True, exist_ok=True)
    with cache.open("wb") as f:
        pickle.dump((stamp, city), f)
    return city
