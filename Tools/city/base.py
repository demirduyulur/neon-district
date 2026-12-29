"""The shared ground plan. Every generator uses it, so that roads, buildings, shops and props fit together.

Axes are Unreal's, in meters: x north, y east, z up from the road in the middle of the crossing.
Shapes are shapely polygons with x first. Run it once to build the cache: base.py <plateau folder> <cache folder>
"""
import mmap
import pickle
import re
import sys
from pathlib import Path

import numpy as np
from scipy.interpolate import LinearNDInterpolator
from scipy.ndimage import distance_transform_edt, gaussian_filter
from shapely import make_valid, prepare
from shapely.geometry import MultiPolygon, Polygon, box
from shapely.ops import unary_union

import plateau

SEA = 15.17  # the crossing's height above sea level
HALF = 640  # the plan reaches this far in each direction
CELL = 1.0  # of the height grid
CURB = 0.15  # sidewalks are this much higher than the road
CACHE = Path.home() / "UnrealProjects/neon-assets/cache"


def to_unreal(p):
    """From plateau.py's (east, north, above sea level)"""
    return p[1], p[0], p[2] - SEA


def polygon(rings):
    """A valid shapely shape from rings of plateau.py points."""
    outer, *holes = [[(p[1], p[0]) for p in r] for r in rings]
    if len(outer) < 3:
        return Polygon()
    return make_valid(Polygon(outer, [h for h in holes if len(h) > 2]))


def only_areas(shape):
    """Drops the lines and points that cutting shapes leaves behind."""
    if shape.geom_type == "Polygon":
        return MultiPolygon([shape]) if shape.area > 0 else MultiPolygon()
    if hasattr(shape, "geoms"):
        return MultiPolygon([p for g in shape.geoms for p in only_areas(g).geoms])
    return MultiPolygon()


def read_terrain(path):
    south, north = plateau.LATITUDE - (HALF + 40) / plateau.NORTH, plateau.LATITUDE + (HALF + 40) / plateau.NORTH
    west, east = plateau.LONGITUDE - (HALF + 40) / plateau.EAST, plateau.LONGITUDE + (HALF + 40) / plateau.EAST
    points = set()
    with open(path, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as data:
        for m in re.finditer(rb"<gml:posList>([^<]+)</gml:posList>", data):
            v = m.group(1).split()
            if south < float(v[0]) < north and west < float(v[1]) < east:
                points.update((v[i], v[i + 1], v[i + 2]) for i in range(0, 9, 3))
    p = np.array([[float(x) for x in q] for q in points])
    return np.column_stack(((p[:, 0] - plateau.LATITUDE) * plateau.NORTH, (p[:, 1] - plateau.LONGITUDE) * plateau.EAST, p[:, 2] - SEA))


class Ground:
    """Heights of the road surface everywhere, smooth enough to drive on."""

    def __init__(self, grid):
        self.grid = grid

    def height(self, x, y):
        """Works for single numbers and arrays. Without the curb."""
        u = np.clip((np.asarray(x, "f8") + HALF) / CELL, 0, self.grid.shape[0] - 1.001)
        v = np.clip((np.asarray(y, "f8") + HALF) / CELL, 0, self.grid.shape[1] - 1.001)
        i, j = u.astype(int), v.astype(int)
        a, b = u - i, v - j
        g = self.grid
        h = g[i, j] * (1 - a) * (1 - b) + g[i + 1, j] * a * (1 - b) + g[i, j + 1] * (1 - a) * b + g[i + 1, j + 1] * a * b
        return float(h) if np.ndim(h) == 0 else h


def make_ground(terrain, roads):
    axis = np.arange(-HALF, HALF + CELL / 2, CELL)
    x, y = np.meshgrid(axis, axis, indexing="ij")
    grid = LinearNDInterpolator(terrain[:, :2], terrain[:, 2])(x, y)
    # The street survey is more exact than the terrain, so its points win near roads.
    points = np.array([to_unreal(p) for r in roads if r["lod"] == 3 for rings in r["polygons"] for p in rings[0]])
    points = points[(abs(points[:, 0]) < HALF) & (abs(points[:, 1]) < HALF)]
    rough = Ground(np.nan_to_num(grid, nan=0.0))
    off = points[:, 2] - rough.height(points[:, 0], points[:, 1])
    good = abs(off) < 1.5  # drops bridges and stairs
    print("terrain points", len(terrain), "empty cells", int(np.isnan(grid).sum()), "street points", len(points), "used", int(good.sum()),
          "street minus terrain: median %.2f, 5%% %.2f, 95%% %.2f m" % tuple(np.percentile(off, (50, 5, 95))))
    i = np.rint((points[good, 0] + HALF) / CELL).astype(int)
    j = np.rint((points[good, 1] + HALF) / CELL).astype(int)
    total, count = np.zeros_like(grid), np.zeros_like(grid)
    np.add.at(total, (i, j), off[good])
    np.add.at(count, (i, j), 1)
    weight = gaussian_filter(count, 6) + 1e-9
    correction = gaussian_filter(total, 6) / weight * np.clip(weight / 0.002, 0, 1)
    grid = np.where(np.isnan(grid), 0, grid) + correction
    missing = np.isnan(LinearNDInterpolator(terrain[:, :2], terrain[:, 2])(x, y))
    if missing.any():
        near = distance_transform_edt(missing, return_distances=False, return_indices=True)
        grid = grid[tuple(near)]
    return Ground(gaussian_filter(grid, 2.5))


def make_areas(roads):
    """Road, sidewalk and island areas. Detailed surveys win over simple ones."""
    edge = box(-HALF, -HALF, HALF, HALF)
    kinds = {"1000": "road", "1020": "road", "2000": "sidewalk", "3000": "island"}
    shapes = {(lod, kind): [] for lod in (1, 2, 3) for kind in ("road", "sidewalk", "island")}
    detailed = {r["road"] for r in roads if r["lod"] == 3}
    for r in roads:
        kind = "road" if r["function"] == "outline" else kinds.get(r["function"])
        if kind is None or (r["lod"] == 2 and r["road"] in detailed):
            continue
        for rings in r["polygons"]:
            shape = polygon(rings)
            if shape.intersects(edge):
                shapes[r["lod"], kind].append(shape)
    area = {k: only_areas(unary_union(v).buffer(0.01)) for k, v in shapes.items()}
    done = MultiPolygon()
    result = {"road": [], "sidewalk": [], "island": []}
    for lod in (3, 2, 1):
        for kind in ("island", "sidewalk", "road"):
            fresh = only_areas(area[lod, kind].difference(done))
            # Outlines only fill real gaps, not the slivers next to surveyed surfaces.
            if lod == 1:
                fresh = only_areas(fresh.buffer(-0.4).buffer(0.4))
            result[kind].append(fresh)
            done = only_areas(unary_union([done, fresh]))
    final = {}
    for kind, parts in result.items():
        shape = only_areas(unary_union(parts).buffer(0.05, join_style="mitre").buffer(-0.05, join_style="mitre"))
        final[kind] = only_areas(shape.intersection(edge).simplify(0.04))
    final["sidewalk"] = only_areas(final["sidewalk"].difference(unary_union([final["island"]])))
    final["road"] = only_areas(final["road"].difference(unary_union([final["island"], final["sidewalk"]])))
    return final


def make_buildings(buildings, ground, areas):
    """Adds the outline, the ground level at the entrance and the height to each building near the middle."""
    result = []
    for b in buildings:
        if not b["footprint"] and not b["wall"]:
            continue
        if b["footprint"]:
            shape = polygon(b["footprint"])
        else:
            shape = only_areas(unary_union([polygon(r) for r in b["roof"]] or [Polygon()]))
        if shape.is_empty or max(abs(v) for v in shape.bounds) > HALF - 5:
            continue
        shape = only_areas(shape.buffer(0))
        if shape.is_empty or shape.area < 4:
            continue
        x, y = np.array(shape.geoms[0].exterior.coords)[:, :2].T
        around = ground.height(x, y)
        top = max([p[2] for rings in b["roof"] for p in rings[0]] or [b["high"]]) - SEA
        wall = [[[to_unreal(p) for p in ring] for ring in rings] for rings in b["wall"]]
        roof = [[[to_unreal(p) for p in ring] for ring in rings] for rings in b["roof"]]
        extra = [[[to_unreal(p) for p in ring] for ring in rings] for rings in b["extra"]]
        result.append({"id": b["id"], "usage": b["usage"], "floors": int(b["floors"]) if (b["floors"] or "").isdigit() and int(b["floors"]) < 99 else None,
                       "shape": shape, "low": float(around.min()), "level": float(np.median(around)), "top": float(top), "wall": wall, "roof": roof, "extra": extra})
    return result


_plan = None


def load(cache=CACHE):
    """ground, areas (road, sidewalk, island), buildings, objects, terrain"""
    global _plan
    if _plan is None:
        with (Path(cache) / "plan.pickle").open("rb") as f:
            _plan = pickle.load(f)
        _plan["ground"] = Ground(_plan["ground"])
        for shape in _plan["areas"].values():
            prepare(shape)
    return _plan


def main(folder, cache):
    cache = Path(cache)
    city = plateau.load(folder, cache / "city.pickle")
    saved = cache / "terrain.npy"
    if not saved.exists():
        np.save(saved, read_terrain(next(Path(folder).glob("*_dem_*.gml"))))
    terrain = np.load(saved)
    ground = make_ground(terrain, city["roads"])
    areas = make_areas(city["roads"])
    buildings = make_buildings(city["buildings"], ground, areas)
    objects = [{**o, "polygons": [[[to_unreal(p) for p in ring] for ring in rings] for rings in o["polygons"]]} for o in city["objects"]]
    with (cache / "plan.pickle").open("wb") as f:
        pickle.dump({"ground": ground.grid, "areas": areas, "buildings": buildings, "objects": objects}, f)
    print({k: (len(v.geoms), round(v.area)) for k, v in areas.items()}, "buildings", len(buildings), "heights %.1f to %.1f" % (ground.grid.min(), ground.grid.max()),
          "at the crossing %.2f" % ground.height(0, 0))


if __name__ == "__main__":
    main(*sys.argv[1:3])
