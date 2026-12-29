"""Draws the pictures of the interface: the icons and the neon logo. Everything is made here, nothing is copied.

    A=~/UnrealProjects/neon-assets
    $A/tools/venv/bin/python Tools/interface/make_pictures.py          writes $A/build/interface/T_Icons.png and T_Logo.png
    then run Tools/interface/import_pictures.py inside Unreal          makes /Game/Interface/T_Icons and T_Logo

The order of ICONS is the order of ENeonIcon in NeonStyle.h.
"""
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from scipy.ndimage import distance_transform_edt, gaussian_filter
from shapely import affinity
from shapely.geometry import LineString, MultiLineString, Point, Polygon, box
from shapely.ops import unary_union

OUT = Path.home() / "UnrealProjects/neon-assets/build/interface"
CELL = 128
BIG = 8  # draws this much larger, then shrinks
REACH = 50  # pixels from the middle of a cell to 1.0

# ---- Icons. Shapes are in units from -1 to 1, y down. ----


def line(points, width, round_=False):
    return LineString(points).buffer(width / 2, cap_style=1 if round_ else 2, join_style=1 if round_ else 2)


def ring(radius, width, x=0, y=0):
    return Point(x, y).buffer(radius, 64).difference(Point(x, y).buffer(radius - width, 64))


def arc(radius, width, start, end, x=0, y=0):
    steps = [math.radians(start + (end - start) * i / 48) for i in range(49)]
    return line([(x + radius * math.cos(a), y + radius * math.sin(a)) for a in steps], width)


def soft(shape, radius):
    """Rounds the corners a little."""
    return shape.buffer(-radius).buffer(2 * radius).buffer(-radius)


def goal():
    diamond = Polygon([(0, -1), (1, 0), (0, 1), (-1, 0)])
    return diamond.difference(affinity.scale(diamond, 0.68, 0.68)).union(affinity.scale(diamond, 0.4, 0.4))


def mission():
    """A parcel with tape, seen from a corner."""
    body = Polygon([(0, -0.98), (0.86, -0.5), (0.86, 0.5), (0, 0.98), (-0.86, 0.5), (-0.86, -0.5)])
    cuts = unary_union([line([(-0.86, -0.5), (0, -0.02)], 0.13), line([(0.86, -0.5), (0, -0.02)], 0.13), line([(0, -0.02), (0, 1)], 0.13)])
    label = Polygon([(0.24, 0.42), (0.62, 0.21), (0.62, 0.42), (0.24, 0.63)])
    return body.difference(cuts).difference(label)


def enemy():
    fang = Polygon([(-0.95, -0.72), (0.95, -0.72), (0, 0.95)])
    return soft(fang.difference(Polygon([(-0.13, -0.42), (0.13, -0.42), (0.07, 0.12), (-0.07, 0.12)])).difference(Point(0, 0.33).buffer(0.11)), 0.02)


def person():
    head = Point(0, -0.5).buffer(0.36, 32)
    chest = Point(0, 0.86).buffer(0.8, 48).intersection(box(-1, 0.0, 1, 0.86))
    return head.union(soft(chest, 0.05))


def vehicle():
    cabin = Polygon([(-0.56, -0.18), (-0.38, -0.72), (0.38, -0.72), (0.56, -0.18)])
    glass = Polygon([(-0.38, -0.2), (-0.26, -0.54), (0.26, -0.54), (0.38, -0.2)])
    body = soft(Polygon([(-0.92, 0.02), (-0.74, -0.2), (0.74, -0.2), (0.92, 0.02), (0.92, 0.52), (-0.92, 0.52)]), 0.05)
    lights = unary_union([Polygon([(s * 0.76, 0.06), (s * 0.42, 0.14), (s * 0.42, 0.28), (s * 0.76, 0.24)]) for s in (-1, 1)])
    wheels = unary_union([box(-0.84, 0.5, -0.5, 0.78), box(0.5, 0.5, 0.84, 0.78)])
    return unary_union([cabin, body, wheels]).difference(glass).difference(lights)


def player():
    return Polygon([(0, -1), (0.74, 0.86), (0, 0.46), (-0.74, 0.86)])


def wanted(empty=False):
    """A patrol car's light: a dome on a base, with three rays."""
    dome = Point(0, 0.36).buffer(0.56, 48).intersection(box(-1, -1, 1, 0.36))
    base = Polygon([(-0.78, 0.48), (0.78, 0.48), (0.9, 0.84), (-0.9, 0.84)])
    rays = unary_union([line([(math.sin(a) * 0.74, 0.36 - math.cos(a) * 0.74), (math.sin(a) * 1.08, 0.36 - math.cos(a) * 1.08)], 0.17) for a in (-0.95, 0, 0.95)])
    if empty:
        inner = dome.buffer(-0.11).union(base.buffer(-0.1))
        return dome.union(base).difference(inner)
    shine = arc(0.36, 0.1, 200, 262, 0, 0.36)
    return unary_union([dome.difference(shine), base, rays])


def waypoint():
    pin = Point(0, -0.3).buffer(0.66, 48).union(Polygon([(-0.62, -0.08), (0.62, -0.08), (0, 1)]))
    return pin.difference(Point(0, -0.3).buffer(0.28, 32))


def chevron():
    return Polygon([(-0.42, -0.9), (0.5, 0), (-0.42, 0.9), (-0.12, 0)])


def mouse(button=None):
    body = soft(box(-0.62, -0.95, 0.62, 0.95), 0.0).intersection(Point(0, -0.33).buffer(0.62, 48).union(box(-1, -0.33, 1, 0.33)).union(Point(0, 0.33).buffer(0.62, 48)))
    shell = body.difference(body.buffer(-0.12))
    shell = unary_union([shell, line([(-0.6, -0.12), (0.6, -0.12)], 0.1), line([(0, -0.95), (0, -0.12)], 0.1)]).intersection(body)
    if button == "left":
        shell = shell.union(body.intersection(box(-1, -1, 0, -0.12)))
    if button == "right":
        shell = shell.union(body.intersection(box(0, -1, 1, -0.12)))
    if button == "wheel":
        shell = shell.union(soft(box(-0.14, -0.72, 0.14, -0.26), 0.06))
    return shell


def stick():
    return ring(0.95, 0.13).union(Point(0, 0).buffer(0.56, 48))


def dpad(direction=None):
    arm = 0.33
    cross = soft(box(-arm, -0.95, arm, 0.95).union(box(-0.95, -arm, 0.95, arm)), 0.03)
    inner = cross.buffer(-0.12)
    shape = cross.difference(inner)
    parts = {"up": box(-arm, -0.95, arm, -arm), "down": box(-arm, arm, arm, 0.95), "left": box(-0.95, -arm, -arm, arm), "right": box(arm, -arm, 0.95, arm)}
    return shape.union(parts[direction]) if direction else shape


def check():
    return line([(-0.72, 0.06), (-0.2, 0.58), (0.78, -0.56)], 0.27)


def lock():
    body = soft(box(-0.68, -0.08, 0.68, 0.86), 0.05)
    bow = arc(0.42, 0.2, 180, 360, 0, -0.32).union(box(-0.52, -0.33, -0.32, 0)).union(box(0.32, -0.33, 0.52, 0))
    return body.union(bow).difference(Point(0, 0.3).buffer(0.13)).difference(box(-0.06, 0.3, 0.06, 0.6))


def health():
    return affinity.skew(box(-0.27, -0.85, 0.27, 0.85).union(box(-0.85, -0.27, 0.85, 0.27)), xs=-8)


def wrench():
    head = Point(0.42, -0.42).buffer(0.46, 48).difference(affinity.rotate(box(0.24, -1.1, 0.6, -0.42), 45, origin=(0.42, -0.42)))
    return head.union(line([(0.2, -0.2), (-0.72, 0.72)], 0.34, True))


def clock():
    return unary_union([ring(0.92, 0.17), line([(0, -0.5), (0, 0.04), (0.36, 0.26)], 0.17)])


def eye():
    lens = Point(0, 0.62).buffer(1.12, 64).intersection(Point(0, -0.62).buffer(1.12, 64))
    return lens.difference(lens.buffer(-0.15)).union(Point(0, 0).buffer(0.28, 32))


def umbrella():
    top = Point(0, 0.02).buffer(0.94, 64).intersection(box(-1, -1, 1, 0.02))
    top = top.difference(unary_union([Point(x, 0.08).buffer(0.32, 32) for x in (-0.63, 0, 0.63)]))
    handle = line([(0, -0.3), (0, 0.72)], 0.14).union(arc(0.2, 0.14, 0, 180, 0.2, 0.72))
    return unary_union([top, handle, line([(0, -1), (0, -0.8)], 0.12)])


def voice():
    return unary_union([Point(-0.5, 0).buffer(0.24, 32), arc(0.52, 0.17, -48, 48, -0.5, 0), arc(0.88, 0.17, -48, 48, -0.5, 0), arc(1.24, 0.17, -48, 48, -0.5, 0)])


def yen():
    return unary_union([line([(-0.62, -0.85), (0, -0.02), (0.62, -0.85)], 0.24), line([(0, -0.05), (0, 0.88)], 0.24), line([(-0.55, 0.08), (0.55, 0.08)], 0.17), line([(-0.55, 0.42), (0.55, 0.42)], 0.17)])


def menu_button():
    return unary_union([ring(0.95, 0.13)] + [line([(-0.42, y), (0.42, y)], 0.13) for y in (-0.3, 0, 0.3)])


def view_button():
    back = box(-0.46, -0.4, 0.16, 0.12)
    front = box(-0.18, -0.14, 0.46, 0.4)
    outline = back.difference(back.buffer(-0.12)).difference(front.buffer(0.06)).union(front.difference(front.buffer(-0.12)))
    return ring(0.95, 0.13).union(outline)


def lightning():
    return Polygon([(0.24, -1), (-0.66, 0.16), (-0.06, 0.16), (-0.3, 1), (0.66, -0.26), (0.08, -0.26)])


def tail_lights():
    return unary_union([Polygon([(s * 0.16, -0.3), (s * 0.95, -0.42), (s * 0.86, 0.1), (s * 0.16, 0.16)]) for s in (-1, 1)] + [line([(-0.66, 0.5), (0.66, 0.5)], 0.14)])


def drop():
    return Point(0, 0.3).buffer(0.58, 48).union(Polygon([(0, -0.98), (0.51, 0.02), (-0.51, 0.02)]))


def warning():
    sign = soft(Polygon([(0, -0.9), (1, 0.82), (-1, 0.82)]), 0.04)
    return sign.difference(Polygon([(-0.13, -0.3), (0.13, -0.3), (0.08, 0.3), (-0.08, 0.3)])).difference(Point(0, 0.54).buffer(0.12))


def parking():
    return ring(0.95, 0.14).union(unary_union([line([(-0.22, 0.56), (-0.22, -0.5)], 0.2), arc(0.27, 0.2, -90, 90, 0.06, -0.14), line([(-0.3, -0.41), (0.06, -0.41)], 0.2), line([(-0.3, 0.13), (0.06, 0.13)], 0.2)]))


ICONS = [
    ("white", None), ("glow", None), ("goal", goal()), ("mission", mission()), ("enemy", enemy()), ("person", person()), ("vehicle", vehicle()), ("player", player()),
    ("wanted", wanted()), ("wanted_empty", wanted(True)), ("waypoint", waypoint()), ("chevron", chevron()), ("mouse", mouse()), ("mouse_left", mouse("left")), ("mouse_right", mouse("right")), ("mouse_wheel", mouse("wheel")),
    ("stick", stick()), ("dpad", dpad()), ("dpad_up", dpad("up")), ("dpad_down", dpad("down")), ("dpad_left", dpad("left")), ("dpad_right", dpad("right")), ("ring", ring(0.95, 0.13)), ("disc", Point(0, 0).buffer(0.95, 64)),
    ("check", check()), ("lock", lock()), ("health", health()), ("wrench", wrench()), ("clock", clock()), ("eye", eye()), ("umbrella", umbrella()), ("voice", voice()),
    ("yen", yen()), ("menu", menu_button()), ("view", view_button()), ("lightning", lightning()), ("tail_lights", tail_lights()), ("drop", drop()), ("warning", warning()), ("parking", parking()),
]


def fill(draw, shape, to_pixel, value):
    # Large parts first, because a small one can lie in the hole of a large one.
    for part in sorted(getattr(shape, "geoms", [shape]), key=lambda p: -Polygon(p.exterior).area if p.geom_type == "Polygon" and not p.is_empty else 0):
        if part.geom_type == "Polygon" and not part.is_empty:
            draw.polygon([to_pixel(p) for p in part.exterior.coords], fill=value)
            for hole in part.interiors:
                draw.polygon([to_pixel(p) for p in hole.coords], fill=0)


def draw_icons():
    sheet = np.zeros((CELL * 8, CELL * 8), np.float32)
    for index, (name, shape) in enumerate(ICONS):
        if name == "white":
            cell = np.ones((CELL, CELL), np.float32)
        elif name == "glow":
            y, x = np.mgrid[0:CELL, 0:CELL] + 0.5
            r = np.hypot(x / CELL * 2 - 1, y / CELL * 2 - 1)
            cell = np.clip(np.exp(-(r * 2.1) ** 2) - math.exp(-2.1 ** 2), 0, 1) / (1 - math.exp(-2.1 ** 2)) * (r < 1)
        else:
            size = CELL * BIG
            image = Image.new("L", (size, size), 0)
            fill(ImageDraw.Draw(image), shape, lambda p: ((p[0] * REACH + CELL / 2) * BIG, (p[1] * REACH + CELL / 2) * BIG), 255)
            cell = np.asarray(image.resize((CELL, CELL), Image.BOX), np.float32) / 255
        row, column = divmod(index, 8)
        sheet[row * CELL:(row + 1) * CELL, column * CELL:(column + 1) * CELL] = cell
    pixels = np.full((*sheet.shape, 4), 255, np.uint8)
    pixels[..., 3] = np.round(np.clip(sheet, 0, 1) * 255)
    Image.fromarray(pixels, "RGBA").save(OUT / "T_Icons.png")
    # A sheet to look at
    Image.fromarray(np.round(np.clip(sheet, 0, 1) * 225 + 20).astype(np.uint8)).save(OUT / "icons_preview.png")


# ---- The logo: lettering of our own, bent from neon tubes ----

H = 1.9  # height of a letter whose usual width is 1
C = 0.32  # cut corners
LETTERS = {
    "A": (1.0, [[(0, H), (0, C), (C, 0), (1 - C, 0), (1, C), (1, H)], [(0, 1.16), (1, 1.16)]]),
    "M": (1.36, [[(0, H), (0, 0), (0.68, 0.98), (1.36, 0), (1.36, H)]]),
    "G": (1.0, [[(1, C + 0.12), (1, C), (1 - C, 0), (C, 0), (0, C), (0, H - C), (C, H), (1 - C, H), (1, H - C), (1, 0.98), (0.5, 0.98)]]),
    "I": (0.0, [[(0, 0), (0, H)]]),
    "R": (1.0, [[(0, H), (0, 0), (1 - C, 0), (1, C), (1, 1.06 - C), (1 - C, 1.06), (0, 1.06)], [(0.5, 1.06), (1, H)]]),
    "N": (1.0, [[(0, H), (0, 0), (1, H), (1, 0)]]),
    "H": (1.0, [[(0, 0), (0, H)], [(1, 0), (1, H)], [(0, 0.95), (1, 0.95)]]),
    "T": (1.0, [[(0, 0), (1, 0)], [(0.5, 0), (0.5, H)]]),
    "C": (1.0, [[(1, C + 0.16), (1, C), (1 - C, 0), (C, 0), (0, C), (0, H - C), (C, H), (1 - C, H), (1, H - C), (1, H - C - 0.16)]]),
    "O": (1.0, [[(C, 0), (0, C), (0, H - C), (C, H), (1 - C, H), (1, H - C), (1, C), (1 - C, 0), (C, 0)]]),
    "U": (1.0, [[(0, 0), (0, H - C), (C, H), (1 - C, H), (1, H - C), (1, 0)]]),
    "E": (0.92, [[(0.92, 0), (0, 0), (0, H), (0.92, H)], [(0, 0.95), (0.76, 0.95)]]),
    " ": (0.5, []),
}
SLANT = math.tan(math.radians(12))  # like the rain

PINK, PINK_CORE = (1.0, 0.045, 0.2), (1.0, 0.36, 0.5)
CYAN, CYAN_CORE = (0.02, 0.62, 1.0), (0.8, 0.98, 1.0)


def write(text, height, gap):
    """Letters as lines from the baseline of the first letter, with y up to 0. Returns the lines of each letter and the width."""
    scale = height / H
    x, letters = 0.0, []
    for letter in text:
        width, strokes = LETTERS[letter]
        letters.append(MultiLineString([[((x + px + (H - py) * SLANT) * scale, (py - H) * scale) for px, py in stroke] for stroke in strokes]) if strokes else None)
        x += width + gap
    return letters, (x - gap + H * SLANT) * scale


def longer(stroke, height, more=60):
    """Lets lines that end at the top or at the baseline run on, so that a level cut gives them level ends."""
    points = list(stroke.coords)
    for end, before in ((0, 1), (-1, -2)):
        (x, y), (x0, y0) = points[end], points[before]
        if min(abs(y), abs(y + height)) < 0.5 and abs(y - y0) > 1:
            size = math.hypot(x - x0, y - y0)
            points[end] = (x + (x - x0) / size * more, y + (y - y0) / size * more)
    return LineString(points)


def tubes(shape, size, offset, over=2):
    """How much of each pixel a shape covers, in double size for smooth edges."""
    image = Image.new("L", (size[0] * over, size[1] * over), 0)
    fill(ImageDraw.Draw(image), shape, lambda p: ((p[0] + offset[0]) * over, (p[1] + offset[1]) * over), 255)
    return np.asarray(image, np.float32) / 255


def light(shape, size, offset, color, core, radius, strength=1.0):
    """The light of glowing tubes: a hot middle, colored glass and the glow in the wet air."""
    big = tubes(shape, size, offset)
    middle = np.clip(distance_transform_edt(big > 0.5) / (radius * 2), 0, 1)
    small = lambda a: a.reshape(size[1], 2, size[0], 2).mean((1, 3))
    glass, heart = small(big), small(np.clip((middle - 0.25) / 0.5, 0, 1) ** 1.3 * big)
    out = np.zeros((size[1], size[0], 3), np.float32)
    for sigma, amount in ((2.5, 0.42), (8, 0.34), (24, 0.26), (64, 0.17)):
        out += (gaussian_filter(glass, sigma) * amount)[..., None] * np.array(color, np.float32)
    out += glass[..., None] * np.array(color, np.float32) * 0.8
    out = out * (1 - heart[..., None]) + heart[..., None] * np.array(core, np.float32)
    return out * strength, glass


def draw_logo():
    size = (2048, 1024)
    total = np.zeros((size[1], size[0], 3), np.float32)
    shade = np.zeros((size[1], size[0]), np.float32)
    marks = []

    # AMAGIRI: two tubes, one around the other
    letters, width = write("AMAGIRI", 330, 0.68)
    left, base = (size[0] - width) / 2, 485
    inner = unary_union([l.buffer(6.5, join_style=1, cap_style=1) for l in letters])
    band = box(-200, -330 - 35, size[0], 35)  # cuts the ends of the letters level
    outlines = [unary_union([longer(stroke, 330).buffer(40, join_style=2, cap_style=2, mitre_limit=2) for stroke in letter.geoms]).intersection(band) for letter in letters]
    outer = unary_union([o.boundary.buffer(5.2, join_style=1) for o in outlines])
    for shape, color, core, radius in ((outer, PINK, PINK_CORE, 5.2), (inner, PINK, (1.0, 0.93, 0.95), 6.5)):
        glow, glass = light(shape, size, (left, base), color, core, radius)
        total += glow
        shade = np.maximum(shade, glass)
    for letter in letters:
        x0, _, x1, _ = letter.bounds
        marks.append(round((x0 + x1) / 2 + left))

    # NIGHT COURIER: one thin tube
    words, width2 = write("NIGHT COURIER", 104, 0.86)
    left2, base2 = (size[0] - width2) / 2, 870
    glow, glass = light(unary_union([w.buffer(4.2, join_style=1, cap_style=1) for w in words if w]), size, (left2, base2), CYAN, CYAN_CORE, 4.2)
    total += glow
    shade = np.maximum(shade, glass)

    # Fades to nothing before the two rows and the borders, so that cut edges never show.
    y, x = np.mgrid[0:size[1], 0:size[0]]
    border = np.clip(np.minimum.reduce([x, size[0] - 1 - x, y, size[1] - 1 - y, np.abs(y - 664)]) / 60, 0, 1)
    total *= (border * border * (3 - 2 * border))[..., None]

    srgb = np.where(total <= 0.0031308, total * 12.92, 1.055 * np.clip(total, 1e-6, 1) ** (1 / 2.4) - 0.055)
    pixels = np.zeros((size[1], size[0], 4), np.uint8)
    pixels[..., :3] = np.round(np.clip(srgb, 0, 1) * 255)
    # Light adds to what is behind it. Only the glass itself covers it.
    pixels[..., 3] = np.round(np.clip(shade + gaussian_filter(shade, 10) * 0.7, 0, 1) * 255)
    Image.fromarray(pixels, "RGBA").save(OUT / "T_Logo.png")
    Image.fromarray(pixels[..., :3]).save(OUT / "logo_preview.png")
    print("logo: letter centers", marks, "AMAGIRI from", round(left), "to", round(left + width), "NIGHT COURIER from", round(left2), "to", round(left2 + width2))


if __name__ == "__main__":
    OUT.mkdir(parents=True, exist_ok=True)
    draw_icons()
    print("icons:", len(ICONS))
    draw_logo()
