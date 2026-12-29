"""Textures for the ground and the walls, and the meshes for rain and sky.

    A=~/UnrealProjects/neon-assets
    $A/tools/venv/bin/python Tools/city/weather_meshes.py            # both, about 40 s
    $A/tools/venv/bin/python Tools/city/weather_meshes.py meshes     # only the meshes

Results go to $A/build/weather. After that, Tools/unreal/surfaces.py and Tools/unreal/weather.py import them.

A surface needs just one picture: red and green are the normal (right and down), blue is the brightness, alpha is the
height. The material adds the color. So a pixel of wet asphalt costs a few texture reads instead of a dozen.
"""
import sys
import zipfile
from io import BytesIO
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter, map_coordinates

from mesh import Mesh

HOME = Path.home() / "UnrealProjects/neon-assets"
SOURCE = HOME / "textures"
OUT = HOME / "build/weather"


# ---- Reading and writing pictures ----

def read(name, what, size=None):
    """One picture of an ambientCG set as numbers from 0 to 1. Pictures without color lose their third axis."""
    with zipfile.ZipFile(SOURCE / f"{name}.zip") as archive:
        file = next(n for n in archive.namelist() if n.rsplit(".", 1)[0].endswith("_" + what))
        picture = Image.open(BytesIO(archive.read(file)))
        picture.load()
    deep = picture.mode.startswith("I")
    if size and picture.size != size:
        picture = picture.resize(size, Image.LANCZOS)
    a = np.asarray(picture, "f4") / (65535 if deep else 255)
    return a[..., :3] if a.ndim == 3 else a


def slope(name, size=None):
    """The normal as slopes to the right and down. The files have green pointing up."""
    n = read(name, "NormalGL", size) * 2 - 1
    z = np.maximum(n[..., 2], 0.2)
    return np.stack((n[..., 0] / z, -n[..., 1] / z), -1)


def slope_of(height, strength):
    """Slopes of a tiling height picture"""
    x = (np.roll(height, 1, 1) - np.roll(height, -1, 1)) * strength
    y = (np.roll(height, 1, 0) - np.roll(height, -1, 0)) * strength
    return np.stack((x, y), -1)


def stretch(a, low=1, high=99):
    """Spreads the values over 0 to 1, so that no steps of the picture are wasted."""
    a0, a1 = np.percentile(a, (low, high))
    return np.clip((a - a0) / (a1 - a0), 0, 1)


def even(a):
    """Every value from 0 to 1 becomes equally common. A threshold of 0.3 then covers exactly 30% of the ground."""
    order = np.empty(a.size, "f4")
    order[np.argsort(a, None)] = np.linspace(0, 1, a.size)
    return order.reshape(a.shape)


def gray(color):
    return color @ np.array((0.3, 0.6, 0.1), "f4")


def pack(name, slopes, blue, alpha):
    normal = np.dstack((slopes, np.ones(slopes.shape[:2], "f4")))
    normal /= np.linalg.norm(normal, axis=2, keepdims=True)
    save(name, np.dstack((normal[..., :2] * 0.5 + 0.5, blue, alpha)))


def save(name, a):
    (OUT / "textures").mkdir(parents=True, exist_ok=True)
    picture = np.clip(np.rint(a * 255), 0, 255).astype("u1")
    Image.fromarray(picture).save(OUT / "textures" / f"{name}.png", compress_level=1)
    print(name, picture.shape)


# ---- Noise ----

def smooth_noise(size, cells, rng):
    """One layer of tiling noise with `cells` bumps across the picture"""
    grid = rng.random((cells, cells))
    at = np.arange(size) * cells / size
    u, v = np.meshgrid(at, at, indexing="ij")
    return map_coordinates(grid, (u, v), order=3, mode="grid-wrap", prefilter=True)


def layers(size, cells, count, rng, fall=0.5):
    total, weight = np.zeros((size, size)), 1.0
    for _ in range(count):
        total += smooth_noise(size, cells, rng) * weight
        weight *= fall
        cells *= 2
    return total


def make_noise():
    """Four kinds of noise in one read: wide clouds, finer clouds, long thin cracks, speckles."""
    rng = np.random.default_rng(11)
    size = 512
    wide = even(layers(size, 4, 6, rng, 0.40))
    fine = even(layers(size, 13, 5, rng, 0.6))
    # Cracks: the lines where noise crosses its middle, bent by more noise
    bend = [layers(size, 6, 4, rng) * 60 for _ in range(2)]
    u, v = np.meshgrid(np.arange(size), np.arange(size), indexing="ij")
    base = map_coordinates(layers(size, 5, 2, rng, 0.3), (u + bend[0], v + bend[1]), order=1, mode="grid-wrap")
    base -= np.median(base)
    steep = np.hypot(*np.gradient(np.pad(base, 1, mode="wrap")))[1:-1, 1:-1]
    distance = np.abs(base) / np.maximum(steep, 1e-4)
    cracks = np.exp(-(distance / 1.6) ** 2)
    speckles = even(layers(size, 64, 3, rng, 0.8))
    save("T_Noise", np.dstack((wide, fine, cracks, speckles)))


# ---- Ground ----

def make_asphalt():
    color, height = gray(read("Asphalt025C", "Color")), read("Asphalt025C", "Displacement")
    shade = read("Asphalt025C", "AmbientOcclusion")
    # The slow changes would repeat visibly. The material brings its own from the noise picture.
    color = color - gaussian_filter(color, 90, mode="wrap") + color.mean()
    height = height - gaussian_filter(height, 60, mode="wrap")
    pack("T_Asphalt", slope("Asphalt025C"), stretch(color * shade, 0.2, 99.9), stretch(height, 0.5, 99.8))

    color, height = gray(read("Asphalt024C", "Color")), read("Asphalt024C", "Displacement")
    cracks = stretch(gaussian_filter(color, 3, mode="wrap") - gaussian_filter(color, 60, mode="wrap"), 0.5, 60)
    color = color - gaussian_filter(color, 120, mode="wrap") + color.mean()
    pack("T_AsphaltOld", slope("Asphalt024C"), stretch(color * read("Asphalt024C", "AmbientOcclusion"), 0.2, 99.9), cracks * (0.6 + 0.4 * stretch(height)))


PAVERS = 2.4  # meters that the picture covers


def make_pavers():
    """Concrete pavers of 40 x 20 cm, every row shifted by half. Each one sits a little crooked, which shows as soon as it's wet."""
    rng = np.random.default_rng(5)
    size = 2048
    columns, rows = 6, 12
    v, u = np.meshgrid((np.arange(size) + 0.5) / size, (np.arange(size) + 0.5) / size, indexing="ij")
    row = np.floor(v * rows).astype(int)
    x = u * columns + (row % 2) * 0.5
    column = np.floor(x).astype(int) % columns
    # Meters from the middle of the paver
    dx, dy = (x - np.floor(x) - 0.5) * PAVERS / columns, (v * rows - row - 0.5) * PAVERS / rows
    wobble = (layers(size, 24, 4, rng) - 0.9) * 0.0016
    edge = np.minimum(PAVERS / columns / 2 - np.abs(dx), PAVERS / rows / 2 - np.abs(dy)) - 0.0028 + wobble
    # Chipped corners
    chips = np.clip((layers(size, 40, 3, rng) - 1.12) * 0.09, 0, 0.012)
    edge = edge - chips * np.exp(-np.clip(edge, 0, 1) / 0.012)
    top = np.clip(edge / 0.006, 0, 1)
    top = top * top * (3 - 2 * top)
    tilt = rng.normal(0, 0.011, (rows, columns, 2))[row, column]
    lift = rng.normal(0, 0.0007, (rows, columns))[row, column]
    # Heights in millimeters: 4 mm deep joints, grain from the concrete picture
    grain = read("Concrete047A", "Displacement")
    grain = stretch(grain - gaussian_filter(grain, 30, mode="wrap"))
    height = top * 4 + (dx * tilt[..., 0] + dy * tilt[..., 1] + lift) * 1000 * top
    millimeters = PAVERS * 1000 / size
    slopes = slope_of(gaussian_filter(height, 1.0, mode="wrap"), 0.5 / millimeters) + slope("Concrete047A") * (0.35 + 0.65 * (1 - top))[..., None]
    brightness = rng.normal(0, 0.075, (rows, columns))[row, column]
    face = gray(read("Concrete047A", "Color")) * read("Concrete047A", "AmbientOcclusion")
    face = stretch(face - gaussian_filter(face, 80, mode="wrap"))
    color = (0.52 + brightness + (face - 0.5) * 0.42) * (0.38 + 0.62 * top)
    pack("T_Pavers", slopes, np.clip(color, 0, 1), np.clip(top * 0.7 + (height - 4) * 0.06 * top + grain * 0.3 * top, 0, 1))


def make_concrete():
    """Cast concrete for walls (4 x 2 m) and rough concrete for curbs and yards (2.4 m)"""
    size = (2048, 1024)
    color = gray(read("Concrete034", "Color"))
    color = stretch(color - 0.6 * gaussian_filter(color, 120, mode="wrap"), 0.3, 99.7)
    pits = slope("Concrete020", (1024, 1024))
    height = read("Concrete034", "Displacement")
    pack("T_Concrete", slope("Concrete034", size) * 1.3 + np.tile(pits, (1, 2, 1)) * 0.35, color, stretch(height * 0.7 + 0.3 * np.tile(read("Concrete020", "Displacement", (1024, 1024)), (1, 2))))

    color = gray(read("Concrete047A", "Color", (1024, 1024))) * read("Concrete047A", "AmbientOcclusion", (1024, 1024))
    height = read("Concrete047A", "Displacement", (1024, 1024))
    pack("T_ConcreteGround", slope("Concrete047A", (1024, 1024)), stretch(color - 0.7 * gaussian_filter(color, 60, mode="wrap")), stretch(height - 0.6 * gaussian_filter(height, 40, mode="wrap")))


# ---- Walls and metal ----

def make_walls():
    size = (1024, 1024)
    color = read("Bricks051", "Color", size)
    # Mortar is gray, bricks are red. Only the brightness stays in the picture, so that a building can have bricks of any color.
    brick = np.clip((color[..., 0] - color[..., 2] - 0.06) / 0.16, 0, 1)
    light = gray(color)
    level = np.where(brick > 0.5, light / light[brick > 0.5].mean(), light / light[brick <= 0.5].mean())
    pack("T_Brick", slope("Bricks051", size), np.clip(level * 0.5, 0, 1), np.clip(brick * (0.75 + 0.25 * stretch(read("Bricks051", "Displacement", size))), 0, 1))

    light = gray(read("CorrugatedSteel001", "Color", size)) * (0.4 + 0.6 * read("CorrugatedSteel001", "AmbientOcclusion", size))
    pack("T_Steel", slope("CorrugatedSteel001", size), stretch(light, 0.3, 99.7), stretch(read("CorrugatedSteel001", "Roughness", size)))

    bare = read("PaintedMetal001", "Metalness", size)
    light = gray(read("PaintedMetal001", "Color", size))
    light = np.where(bare < 0.5, light - gaussian_filter(light, 40, mode="wrap") + 0.5, 0.5)
    pack("T_PaintedMetal", slope("PaintedMetal001", size), np.clip(light, 0, 1), bare)


def make_leaks():
    """Dirt that rain washed down a wall. Red: wide dark stains, green: thin water runs, blue: spots of rust. It repeats sideways."""
    rng = np.random.default_rng(8)
    stains = read("Leaking001", "Opacity", (1024, 512))
    if stains.ndim == 3:
        stains = stains[..., 0]
    size = 1024
    lines = np.zeros((512, size))
    for _ in range(150):
        x, width, start, length = rng.integers(size), rng.uniform(1.2, 5), rng.uniform(-150, 380), rng.uniform(90, 480)
        y = np.arange(512)
        bend = np.interp(y, np.linspace(0, 512, 14), np.cumsum(rng.normal(0, 1.6, 14)))
        strength = rng.uniform(0.3, 1) * np.clip((y - start) / 12, 0, 1) * np.clip((start + length - y) / (length * 0.6), 0, 1)
        across = (np.arange(size)[None, :] - x - bend[:, None] + size / 2) % size - size / 2
        lines = np.maximum(lines, np.exp(-(across / width) ** 2) * strength[:, None])
    rust = np.clip(layers(512, 9, 5, rng) - 1.05, 0, 1)
    rust = stretch(np.maximum.reduce([np.roll(rust, k, 0) * (1 - k / 60) for k in range(0, 60, 2)]), 40, 99.7)
    save("T_Leaks", np.dstack((np.clip(stains * 1.15, 0, 1), lines, np.concatenate((rust, rust[:, ::-1]), 1))))


# ---- Water ----

def scatter(size, tries, radius, rng, gap=1.0):
    """Circles that don't touch, on a tile that repeats. radius: function that makes a radius in pixels."""
    found = np.zeros((0, 3))
    for _ in range(tries):
        c = np.array((rng.uniform(0, size), rng.uniform(0, size), radius()))
        d = np.abs(found[:, :2] - c[:2])
        d = np.minimum(d, size - d)
        if not len(found) or np.all(np.hypot(d[:, 0], d[:, 1]) > (found[:, 2] + c[2]) * gap):
            found = np.vstack((found, c))
    return found


def circles(size, found):
    """For every pixel: direction away from the nearest circle's middle, distance as a share of its radius, number of the circle"""
    away, share, which = np.zeros((size, size, 2)), np.ones((size, size)), np.zeros((size, size), int)
    for i, (cx, cy, r) in enumerate(found):
        reach = int(r) + 2
        ys, xs = np.arange(int(cy) - reach, int(cy) + reach + 1), np.arange(int(cx) - reach, int(cx) + reach + 1)
        dx, dy = np.meshgrid(xs + 0.5 - cx, ys + 0.5 - cy)
        d = np.hypot(dx, dy)
        inside = d < r
        at = np.ix_(ys % size, xs % size)
        share[at] = np.where(inside, d / r, share[at])
        which[at] = np.where(inside, i, which[at])
        for k, part in enumerate((dx, dy)):
            away[..., k][at] = np.where(inside, part / np.maximum(d, 0.5), away[..., k][at])
    return away, share, which


def make_ripples():
    """Where raindrops hit a puddle. Red and green: direction away from the drop, blue: distance to it, alpha: when it falls."""
    rng = np.random.default_rng(21)
    size = 512
    found = scatter(size, 5000, lambda: rng.uniform(20, 46), rng)
    away, share, which = circles(size, found)
    when = rng.permutation(len(found)) / len(found)
    save("T_Ripples", np.dstack((away * 0.5 + 0.5, share, np.where(share < 1, when[which], 0))))
    print("  rings", len(found))


def make_drops():
    """Water beads on paint, metal and glass, 25 cm wide. Red and green: slope, blue: water, alpha: a random number per bead."""
    rng = np.random.default_rng(33)
    size = 512
    found = scatter(size, 26000, lambda: 2.6 + 11 * rng.random() ** 5, rng, 1.04)
    away, share, which = circles(size, found)
    # A drop is steep at its edge and flat on top.
    steep = np.where(share < 1, share ** 1.5 * 1.1, 0)
    water = np.clip((1 - share) * 6, 0, 1)
    number = rng.random(len(found))[which]
    pack("T_Drops", away * steep[..., None], water, np.where(share < 1, number, 0))
    print("  beads", len(found))


def textures():
    make_noise()
    make_asphalt()
    make_pavers()
    make_concrete()
    make_walls()
    make_leaks()
    make_ripples()
    make_drops()


# ---- Rain and sky ----

RAIN_BOX = (18.0, 18.0, 10.0)  # meters around the camera that the streaks fill. weather.py needs the same numbers.
STREAKS = 5200
SHEET_BOX = (56.0, 56.0, 16.0)
SHEETS = 900
ROOF_CELLS, ROOF_CELL = 40, 0.5  # the picture of roofs that NeonWeather.cpp makes


def make_rain():
    """Thin upright cards. The material moves them: they fall, wrap around the camera and turn towards it.

    Every corner of a card sits at the same point. uv says which corner it is, ids and tint are random numbers per card."""
    rng = np.random.default_rng(3)
    mesh = Mesh()
    n = STREAKS
    middle = (rng.random((n, 3)) - 0.5) * RAIN_BOX
    corners = np.array(((0, 1), (1, 1), (1, 0), (0, 0)), "f8")
    points = np.repeat(middle, 4, 0)
    # The cards need a size, or Unreal throws them away as empty.
    points[:, 1] += np.tile((corners[:, 0] - 0.5) * 0.004, n)
    points[:, 2] -= np.tile((corners[:, 1] - 0.5) * 0.3, n)
    first = np.arange(n)[:, None] * 4
    triangles = np.concatenate((first + (0, 1, 2), first + (0, 2, 3)))
    mesh.add("M_Rain", points, (-1, 0, 0), np.tile(corners, (n, 1)), triangles, np.repeat(rng.random((n, 2)), 4, 0), np.repeat(rng.random((n, 4)), 4, 0))
    # Far away, one card shows a whole sheet of rain.
    points = np.repeat((rng.random((SHEETS, 3)) - 0.5) * SHEET_BOX, 4, 0)
    points[:, 1] += np.tile((corners[:, 0] - 0.5) * 0.004, SHEETS)
    points[:, 2] -= np.tile((corners[:, 1] - 0.5) * 0.3, SHEETS)
    mesh.add("M_RainFar", points, (-1, 0, 0), np.tile(corners, (SHEETS, 1)), np.concatenate((first[:SHEETS] + (0, 1, 2), first[:SHEETS] + (0, 2, 3))),
             np.repeat(rng.random((SHEETS, 2)), 4, 0), np.repeat(rng.random((SHEETS, 4)), 4, 0))
    return mesh


def make_splash():
    """Three small crowns of water for every cell of half a meter around the camera. All corners of a card sit in the middle of
    its cell, and the material picks place, height and time."""
    rng = np.random.default_rng(4)
    at = (np.arange(ROOF_CELLS) + 0.5 - ROOF_CELLS / 2) * ROOF_CELL
    x, y = np.meshgrid(at, at, indexing="ij")
    middle = np.repeat(np.stack((x.ravel(), y.ravel(), np.zeros(x.size)), -1), 3, 0)
    n = len(middle)
    corners = np.array(((0, 1), (1, 1), (1, 0), (0, 0)), "f8")
    points = np.repeat(middle, 4, 0)
    points[:, 1] += np.tile((corners[:, 0] - 0.5) * 0.05, n)
    points[:, 2] += np.tile((1 - corners[:, 1]) * 0.05, n)
    first = np.arange(n)[:, None] * 4
    mesh = Mesh()
    mesh.add("M_Splash", points, (-1, 0, 0), np.tile(corners, (n, 1)), np.concatenate((first + (0, 1, 2), first + (0, 2, 3))),
             np.repeat(rng.random((n, 2)), 4, 0), np.repeat(rng.random((n, 4)), 4, 0))
    return mesh


def make_sky():
    """Half a ball around the city, seen from inside, reaching a little below the ground"""
    mesh = Mesh()
    around, up = 48, 14
    turn, rise = np.linspace(0, 2 * np.pi, around + 1), np.radians(np.linspace(-4, 90, up + 1))
    t, r = np.meshgrid(turn, rise)
    points = np.stack((np.cos(t) * np.cos(r), np.sin(t) * np.cos(r), np.sin(r)), -1).reshape(-1, 3)
    uv = np.stack((t / (2 * np.pi), r / (np.pi / 2)), -1).reshape(-1, 2)
    triangles = []
    for j in range(up):
        for i in range(around):
            a, b = j * (around + 1) + i, (j + 1) * (around + 1) + i
            triangles += [(a, a + 1, b + 1), (a, b + 1, b)]
    mesh.add("M_Sky", points * 1000, -points, uv, triangles)
    mesh._face_outward("M_Sky", len(points), triangles)
    return mesh


def meshes():
    OUT.mkdir(parents=True, exist_ok=True)
    for name, mesh in (("SM_Rain", make_rain()), ("SM_Splash", make_splash()), ("SM_Sky", make_sky())):
        mesh.save(OUT / f"{name}.glb")
        print(name, mesh.triangle_count(), "triangles")


if __name__ == "__main__":
    if "meshes" not in sys.argv[1:]:
        textures()
    meshes()
