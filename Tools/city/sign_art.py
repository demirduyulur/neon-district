"""Draws everything that is printed or shown on the signs: tenant cells, tall signs, panels, rooftop boards, round signs, lanterns, window letters,
the ads of the giant screens, the ticker lines and the evidence picture. All names come from names.py, all drawings are original.

    ~/UnrealProjects/neon-assets/tools/venv/bin/python Tools/city/sign_art.py          everything, about a minute
    ... sign_art.py signs | screens | broadcast | ticker                               only that part

Output in ~/UnrealProjects/neon-assets/build/signs: T_Sign<letter>.png with art.json (where each picture is and how bright it is),
T_ScreenWide.png, T_ScreenTall.png, T_Broadcast.png, T_Ticker.png. After that: signs.py for the meshes, Tools/unreal/signs.py for the import.
"""
import json
import math
import random
import sys
from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

import names

BUILD = Path.home() / "UnrealProjects/neon-assets/build/signs"
PAGE = 2048
GAP = 4  # pixels around each picture, so that small mip levels don't mix neighbors


# ---- Colors ----

def color(value):
    """'#RRGGBB' or (r, g, b) as three numbers from 0 to 255"""
    return tuple(int(value[i:i + 2], 16) for i in (1, 3, 5)) if isinstance(value, str) else tuple(int(v) for v in value)


def mix(a, b, t):
    a, b = color(a), color(b)
    return tuple(int(x + (y - x) * t) for x, y in zip(a, b))


def light(value):
    """How bright a color is, 0 to 1"""
    r, g, b = color(value)
    return (0.3 * r + 0.59 * g + 0.11 * b) / 255


def gradient(size, *stops, angle=90):
    """A picture that runs through the colors. angle 90 is from top to bottom, 0 from left to right."""
    w, h = size
    y, x = np.mgrid[0:h, 0:w]
    c, s = math.cos(math.radians(angle)), math.sin(math.radians(angle))
    t = (x / max(w - 1, 1) - 0.5) * c + (y / max(h - 1, 1) - 0.5) * s
    t = np.clip(t / (abs(c) + abs(s)) + 0.5, 0, 1)
    marks = np.linspace(0, 1, len(stops))
    table = np.array([color(v) for v in stops], "f4")
    return Image.fromarray(np.stack([np.interp(t, marks, table[:, k]) for k in range(3)], -1).astype("u1"))


def radial(size, inner, outer, center=(0.5, 0.5), radius=0.7, power=1.0):
    w, h = size
    y, x = np.mgrid[0:h, 0:w]
    d = np.hypot((x / w - center[0]) * w / max(w, h), (y / h - center[1]) * h / max(w, h)) / radius
    t = np.clip(d, 0, 1)[..., None] ** power
    return Image.fromarray((np.array(color(inner)) * (1 - t) + np.array(color(outer)) * t).astype("u1"))


# ---- Letters ----

TURNED = set("ー〜～－-―…‥（）()「」『』〈〉＝=~:：→")  # these lie down when a line runs from top to bottom
SMALL = set("ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮ")
WEIGHTS = {"noto": 900, "orbitron": 900, "teko": 700}


@lru_cache(None)
def face(name, px):
    f = ImageFont.truetype(names.font(name), px)
    if name in WEIGHTS:
        f.set_variation_by_axes([WEIGHTS[name]])
    elif name == "tiltneon":
        f.set_variation_by_axes([0, 0])
    return f


def crop(mask):
    box = mask.getbbox()
    return mask.crop(box) if box else mask.crop((0, 0, 1, 1))


def across(text, font, px=160, space=0.0):
    """One line of text as a mask, cut to its edges"""
    f = face(font, px)
    if not space:
        mask = Image.new("L", (int(f.getlength(text)) + px, px * 2))
        ImageDraw.Draw(mask).text((px // 2, px // 3), text, 255, f)
        return crop(mask)
    mask, x = Image.new("L", (int(f.getlength(text) + px * space * len(text)) + px, px * 2)), px // 2
    for letter in text:
        ImageDraw.Draw(mask).text((x, px // 3), letter, 255, f)
        x += f.getlength(letter) + px * space
    return crop(mask)


def down(text, font, px=160, space=0.02):
    """One line of text from top to bottom, the way Japanese signs are written"""
    f = face(font, px)
    y, mask = 0, Image.new("L", (px * 2, int(px * (1.1 + space) * len(text)) + px))
    for letter in text:
        if letter in " 　":
            y += px * 0.45
            continue
        one = Image.new("L", (px * 2, px * 2))
        d = ImageDraw.Draw(one)
        wide = f.getlength(letter)
        d.text((px - wide / 2, px), letter, 255, f, anchor="lm")
        if letter in TURNED:
            one = one.rotate(-90)
            if letter in "ー〜～":
                one = one.transpose(Image.FLIP_LEFT_RIGHT)
        shift = (int(px * 0.1), -int(px * 0.09)) if letter in SMALL else (int(px * 0.55), -int(px * 0.55)) if letter in "、。" else (0, 0)
        mask.paste(ImageChops.lighter(mask.crop((shift[0], int(y) - px // 2 + shift[1], shift[0] + px * 2, int(y) - px // 2 + shift[1] + px * 2)), one),
                   (shift[0], int(y) - px // 2 + shift[1]))
        y += px * (0.92 if ord(letter) < 128 else 1.0) + px * space
    return crop(mask)


def fit(mask, box, stretch=1.25):
    """Scales a mask into a box. Letters on signs are often squeezed or stretched a little, but never more than `stretch`."""
    w, h = max(1, box[0]), max(1, box[1])
    sx, sy = w / mask.width, h / mask.height
    sx, sy = min(sx, sy * stretch), min(sy, sx * stretch)
    return mask.resize((max(1, round(mask.width * sx)), max(1, round(mask.height * sy))), Image.LANCZOS)


def stack(lines, font, box, gap=0.12, vertical=False, stretch=1.25, even=True):
    """Several lines that fill a box together. Vertical lines run from right to left."""
    masks = [(down if vertical else across)(t, font) for t in lines]
    n = len(masks)
    w, h = box
    out = Image.new("L", (int(w), int(h)))
    if vertical:
        each = w / (n + gap * (n - 1))
        fitted = [fit(m, (each, h), stretch) for m in masks]
        for k, m in enumerate(fitted):
            out.paste(m, (int(w - (k + 0.5) * each - k * gap * each - m.width / 2), int((h - m.height) / 2) if n == 1 else 0))
        return crop(out)
    each = h / (n + gap * (n - 1))
    fitted = [fit(m, (w, each), stretch) for m in masks]
    if even and n > 1:
        # All lines get the height of the lowest one, so that they look like one name.
        low = min(m.height for m in fitted)
        if low > each * 0.55:
            fitted = [m if m.height <= low * 1.12 else m.resize((max(1, round(m.width * low * 1.1 / m.height)), round(low * 1.1)), Image.LANCZOS) for m in fitted]
    total = sum(m.height for m in fitted) + gap * each * (n - 1)
    y = (h - total) / 2
    for m in fitted:
        out.paste(m, (int((w - m.width) / 2), int(y)))
        y += m.height + gap * each
    return crop(out)


def put(image, mask, at, fill, anchor="mm", glow=0, glow_color=None, outline=0, outline_color=None, shadow=None):
    """Paints a mask in one color (or with a picture of the same size as the mask). at: pixels, anchor as in Pillow: l m r and t m b."""
    x = at[0] - {"l": 0, "m": mask.width / 2, "r": mask.width}[anchor[0]]
    y = at[1] - {"t": 0, "m": mask.height / 2, "b": mask.height}[anchor[1]]
    x, y = int(round(x)), int(round(y))
    if glow:
        pad = int(glow * 3)
        big = Image.new("L", (mask.width + 2 * pad, mask.height + 2 * pad))
        big.paste(mask, (pad, pad))
        halo = big.filter(ImageFilter.GaussianBlur(glow)).point(lambda v: min(255, int(v * 0.85)))
        image.paste(Image.new("RGB", halo.size, color(glow_color or fill)), (x - pad, y - pad), halo)
    if shadow:
        image.paste(Image.new("RGB", mask.size, color(shadow[1])), (x + int(shadow[0]), y + int(shadow[0])), mask)
    if outline:
        pad = int(outline) + 1
        big = Image.new("L", (mask.width + 2 * pad, mask.height + 2 * pad))
        big.paste(mask, (pad, pad))
        big = big.filter(ImageFilter.MaxFilter(int(outline) * 2 + 1)) if outline < 12 else big.filter(ImageFilter.GaussianBlur(outline / 2)).point(lambda v: 255 if v > 14 else 0)
        image.paste(Image.new("RGB", big.size, color(outline_color or (0, 0, 0))), (x - pad, y - pad), big)
    image.paste(fill if isinstance(fill, Image.Image) else Image.new("RGB", mask.size, color(fill)), (x, y), mask)
    return x, y, x + mask.width, y + mask.height


# ---- Icons, drawn on a field of 100 x 100 ----

def soft(*points, steps=10):
    """A closed shape with round corners through the points"""
    p = [np.array(q, "f8") for q in points]
    p = [p[-1]] + p + [p[0], p[1]]
    out = []
    for a, b, c, d in zip(p, p[1:], p[2:], p[3:]):
        for t in np.arange(steps) / steps:
            out.append(tuple(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t ** 3)))
    return out


def _icon(name):
    s = 6
    m = Image.new("L", (100 * s, 100 * s))
    d = ImageDraw.Draw(m)
    P = lambda *p: [(x * s, y * s) for x, y in p]
    C = lambda x, y, r, f=255, ry=None: d.ellipse([(x - r) * s, (y - (ry or r)) * s, (x + r) * s, (y + (ry or r)) * s], fill=f)
    poly = lambda *p, f=255: d.polygon(P(*p), fill=f)
    line = lambda *p, w=6, f=255: d.line(P(*p), fill=f, width=int(w * s), joint="curve")
    box = lambda x0, y0, x1, y1, r=0, f=255: d.rounded_rectangle([x0 * s, y0 * s, x1 * s, y1 * s], r * s, fill=f)
    arc = lambda x, y, r, a, b, w=6, f=255: d.arc([(x - r) * s, (y - r) * s, (x + r) * s, (y + r) * s], a, b, fill=f, width=int(w * s))
    if name == "fox":
        poly((8, 6), (34, 34), (66, 34), (92, 6), (92, 48), (74, 74), (50, 96), (26, 74), (8, 48))
        poly((16, 24), (28, 38), (18, 44), f=0), poly((84, 24), (72, 38), (82, 44), f=0)
        poly((22, 52), (40, 60), (30, 64), f=0), poly((78, 52), (60, 60), (70, 64), f=0)
        poly((44, 84), (56, 84), (50, 91), f=0)
    elif name == "cat":
        poly((14, 8), (40, 28), (14, 52)), poly((86, 8), (60, 28), (86, 52)), C(50, 56, 40, ry=36)
        C(34, 52, 6, 0, 8), C(66, 52, 6, 0, 8), poly((44, 66), (56, 66), (50, 73), f=0)
        for y in (62, 70):
            line((4, y - 4), (26, y), w=2, f=0), line((96, y - 4), (74, y), w=2, f=0)
    elif name == "paw":
        C(50, 66, 25, ry=22), C(20, 42, 10, ry=13), C(40, 24, 10, ry=14), C(62, 24, 10, ry=14), C(81, 42, 10, ry=13)
    elif name == "tanuki":
        C(22, 22, 13), C(78, 22, 13), C(50, 52, 42, ry=38)
        C(31, 50, 15, 0, 11), C(69, 50, 15, 0, 11), C(32, 50, 5), C(68, 50, 5), C(50, 66, 7, 0, 5), arc(50, 68, 13, 20, 160, 3, 0)
    elif name == "frog":
        C(26, 26, 17), C(74, 26, 17), C(50, 58, 44, ry=34), C(26, 26, 7, 0), C(74, 26, 7, 0), arc(50, 50, 26, 20, 160, 4, 0)
    elif name == "fish":
        C(42, 50, 36, ry=24), poly((70, 50), (96, 26), (88, 50), (96, 74)), C(24, 44, 5, 0), arc(20, 50, 22, -45, 45, 3, 0), poly((40, 28), (58, 12), (58, 32))
    elif name == "koi":
        C(50, 40, 20, ry=32), poly((50, 62), (28, 96), (50, 84), (72, 96)), poly((32, 36), (12, 54), (34, 50)), poly((68, 36), (88, 54), (66, 50)), C(43, 22, 3, 0), C(57, 22, 3, 0), C(50, 44, 9, 0, 12)
    elif name == "whale":
        C(44, 60, 40, ry=28), poly((74, 62), (96, 28), (84, 30), (78, 20), (68, 48)), box(4, 62, 60, 92, 0, 0), poly((6, 62), (80, 62), (56, 82), (22, 82)), C(24, 54, 4, 0)
        arc(34, 20, 10, 180, 360, 4), arc(54, 20, 10, 180, 360, 4), line((44, 34), (44, 20), w=4)
    elif name == "octopus":
        C(50, 36, 30, ry=30), C(39, 38, 5, 0), C(61, 38, 5, 0), C(50, 52, 5, 0)
        for x, w in ((24, 1), (38, 1), (62, 1), (76, 1)):
            arc(x, 66, 11, 0, 200, 8), line((x + 7, 48), (x + 8, 66), w=8)
    elif name == "dragon":
        poly((6, 60), (30, 34), (24, 10), (44, 28), (60, 6), (62, 30), (94, 44), (90, 58), (64, 58), (92, 72), (60, 74), (44, 94), (30, 74)), C(56, 40, 4, 0), C(84, 48, 3, 0)
    elif name == "bird":
        poly(*soft((88, 34), (80, 23), (70, 22), (62, 32), (52, 42), (30, 48), (14, 50), (2, 46), (4, 58), (16, 66), (30, 74), (48, 76), (66, 70), (76, 58), (80, 44)))
        poly((86, 30), (99, 37), (85, 40)), poly(*soft((58, 48), (52, 28), (36, 10), (14, 2), (18, 18), (28, 36), (38, 50))), C(77, 31, 2.8, 0)
        line((24, 14), (36, 34), w=1.6, f=0), line((34, 14), (44, 34), w=1.6, f=0), line((46, 74), (42, 90), w=3), line((56, 74), (54, 90), w=3)
    elif name == "bowl":
        d.pieslice([10 * s, 10 * s, 90 * s, 90 * s], 0, 180, fill=255), box(6, 46, 94, 54, 3), box(34, 86, 66, 94, 2)
        line((58, 44), (92, 8), w=3), line((68, 44), (98, 14), w=3)
        for x in (24, 38, 52):
            line((x, 40), (x - 4, 32), (x + 4, 24), (x, 14), w=4)
    elif name == "skewer":
        line((14, 92), (88, 8), w=4)
        for x, y in ((34, 69), (51, 50), (68, 31)):
            C(x, y, 14), arc(x, y, 9, 180, 290, 2, 0)
    elif name == "mug":
        box(16, 30, 66, 92, 6), arc(68, 58, 18, -90, 90, 8), C(24, 28, 11), C(41, 22, 13), C(58, 28, 11)
        for x in (28, 41, 54):
            box(x - 2, 46, x + 2, 82, 2, 0)
    elif name == "sake":
        poly((38, 30), (62, 30), (72, 50), (72, 92), (28, 92), (28, 50)), box(42, 10, 58, 32, 2), box(36, 6, 64, 14, 2), C(50, 68, 13, 0), C(50, 68, 8)
    elif name == "sushi":
        box(10, 50, 90, 86, 16), poly((4, 50), (16, 24), (82, 20), (97, 50)), line((4, 53), (96, 53), w=3, f=0)
        for x in (28, 46, 64):
            line((x, 26), (x + 8, 48), w=3, f=0)
    elif name == "curry":
        d.pieslice([6 * s, 14 * s, 94 * s, 88 * s], 0, 180, fill=255), C(50, 50, 44, ry=8), C(34, 40, 20, ry=14), poly((60, 44), (72, 10), (78, 26), (88, 16), (84, 46)), line((6, 55), (94, 55), w=2, f=0)
    elif name == "cup":
        box(16, 40, 70, 82, 12), arc(72, 56, 13, -90, 90, 7), box(6, 86, 80, 93, 3)
        for x in (30, 43, 56):
            line((x, 34), (x - 4, 26), (x + 4, 18), (x, 8), w=4)
    elif name == "crepe":
        poly((20, 34), (80, 34), (50, 96)), C(32, 28, 13), C(50, 20, 14), C(68, 28, 13), line((38, 44), (56, 84), w=2, f=0), line((66, 40), (50, 76), w=2, f=0)
    elif name == "moon":
        C(50, 50, 42), C(68, 38, 34, 0)
    elif name == "fullmoon":
        C(50, 50, 42), C(36, 38, 8, 0), C(62, 58, 11, 0), C(58, 28, 5, 0), C(34, 66, 5, 0)
    elif name == "star":
        poly(*[(50 + math.sin(k * math.pi / 5) * (46 if k % 2 == 0 else 19), 53 - math.cos(k * math.pi / 5) * (46 if k % 2 == 0 else 19)) for k in range(10)])
    elif name == "bolt":
        poly((62, 2), (18, 56), (44, 56), (34, 98), (82, 38), (54, 38))
    elif name == "umbrella":
        d.pieslice([6 * s, 8 * s, 94 * s, 96 * s], 180, 360, fill=255), C(21, 54, 15, 0, 7), C(50, 54, 15, 0, 7), C(79, 54, 15, 0, 7), line((50, 4), (50, 84), w=5), arc(41, 84, 9, 0, 180, 5)
    elif name == "drop":
        poly((50, 4), (24, 50), (76, 50)), C(50, 62, 29), arc(50, 62, 18, 60, 130, 5, 0)
    elif name == "lantern":
        box(34, 4, 66, 14, 2), C(50, 50, 38, ry=36), box(34, 86, 66, 96, 2)
        for y in (30, 43, 57, 70):
            line((10, y), (90, y), w=2, f=0)
    elif name == "note":
        C(26, 80, 15, ry=11), C(74, 72, 15, ry=11), box(35, 18, 41, 80), box(83, 10, 89, 72), poly((35, 18), (89, 8), (89, 26), (35, 36))
    elif name == "mic":
        C(66, 30, 22), poly((50, 40), (60, 54), (18, 96), (6, 84)), line((46, 38), (62, 54), w=4, f=0)
        for k in (-9, 0, 9):
            line((52 + k, 22 - k / 2), (74 + k, 44 - k / 2), w=1.6, f=0)
    elif name == "record":
        C(50, 50, 46), arc(50, 50, 36, 200, 260, 2, 0), arc(50, 50, 28, 20, 80, 2, 0), arc(50, 50, 36, 20, 80, 2, 0), C(50, 50, 16, 0), C(50, 50, 12), C(50, 50, 3, 0)
    elif name == "cassette":
        box(4, 20, 96, 82, 8), box(14, 30, 86, 60, 6, 0), C(33, 45, 11), C(67, 45, 11), C(33, 45, 4, 0), C(67, 45, 4, 0), poly((26, 82), (32, 68), (68, 68), (74, 82), f=0)
    elif name == "rocket":
        poly((50, 2), (70, 34), (70, 70), (30, 70), (30, 34)), poly((30, 46), (10, 78), (30, 72)), poly((70, 46), (90, 78), (70, 72)), poly((38, 74), (62, 74), (50, 98)), C(50, 38, 10, 0)
    elif name == "game":
        box(4, 28, 96, 74, 22), poly((8, 60), (30, 70), (16, 92)), poly((92, 60), (70, 70), (84, 92)), box(18, 46, 42, 53, 0, 0), box(26.5, 37, 33.5, 62, 0, 0), C(66, 56, 6, 0), C(80, 44, 6, 0)
    elif name == "ghost":
        C(50, 42, 36), box(14, 42, 86, 84), C(26, 84, 12), C(50, 84, 12), C(74, 84, 12), C(37, 42, 8, 0, 11), C(63, 42, 8, 0, 11)
    elif name == "coat":
        poly((38, 8), (62, 8), (76, 18), (97, 58), (82, 68), (73, 50), (78, 97), (22, 97), (27, 50), (18, 68), (3, 58), (24, 18)), line((50, 26), (50, 97), w=2.5, f=0)
        poly((38, 8), (62, 8), (50, 28), f=0), line((38, 8), (30, 24), (50, 32), (70, 24), (62, 8), w=2, f=0)
        for y in (46, 60, 74):
            C(57, y, 2.5, 0)
        line((28, 74), (40, 74), w=2.5, f=0), line((62, 80), (73, 80), w=2.5, f=0)
    elif name == "shoe":
        poly(*soft((7, 34), (12, 26), (20, 33), (30, 34), (38, 27), (48, 42), (62, 52), (80, 56), (94, 64), (97, 78), (60, 79), (7, 79), (5, 56)))
        box(3, 80, 98, 91, 5)
        for x in range(12, 96, 9):  # profile of the sole
            line((x, 87), (x, 92), w=2, f=0)
        line((2, 79.5), (99, 79.5), w=1.8, f=0)
        for x, y in ((42, 34), (48, 41), (56, 47)):
            line((x - 5, y + 9), (x + 3, y - 1), w=3, f=0)
        line((72, 55), (76, 67), (74, 79), w=1.8, f=0)
        C(27, 64, 7.5, 0), poly((20.5, 60.5), (27, 45), (33.5, 60.5), f=0)
    elif name == "sock":
        poly((34, 4), (68, 4), (68, 54), (48, 88), (24, 94), (12, 78), (34, 54)), line((34, 18), (68, 18), w=4, f=0)
    elif name == "cross":
        box(36, 8, 64, 92, 3), box(8, 36, 92, 64, 3)
    elif name == "tooth":
        C(32, 30, 22), C(68, 30, 22), box(12, 28, 88, 50, 10), poly((14, 44), (46, 60), (34, 96), (22, 86)), poly((86, 44), (54, 60), (66, 96), (78, 86)), box(24, 30, 76, 56, 8), arc(32, 32, 13, 180, 260, 4, 0)
    elif name == "book":
        poly((4, 20), (46, 28), (46, 88), (4, 78)), poly((96, 20), (54, 28), (54, 88), (96, 78))
        for y in (40, 52, 64):
            line((14, y - 4), (38, y), w=3, f=0), line((86, y - 4), (62, y), w=3, f=0)
    elif name == "eye":
        poly((2, 52), (24, 28), (50, 20), (76, 28), (98, 52), (76, 74), (50, 80), (24, 74)), C(50, 50, 20, 0), C(50, 50, 12), C(55, 45, 4, 0)
    elif name == "lips":
        poly(*soft((2, 47), (16, 36), (32, 23), (42, 21), (50, 27), (58, 21), (68, 23), (84, 36), (98, 47), (86, 62), (68, 76), (50, 80), (32, 76), (14, 62)))
        poly(*soft((8, 47), (30, 46), (42, 44), (50, 48), (58, 44), (70, 46), (92, 47), (70, 53), (58, 54), (50, 56), (42, 54), (30, 53)), f=0)
        poly(*soft((58, 66), (70, 60), (78, 60), (68, 68)), f=0)
    elif name == "scissors":
        line((28, 24), (76, 92), w=8), line((72, 24), (24, 92), w=8), C(50, 56, 5, 0)
        C(24, 14, 14), C(76, 14, 14), C(24, 14, 7, 0), C(76, 14, 7, 0)
    elif name == "flower":
        for k in range(6):
            C(50 + 26 * math.cos(k * math.pi / 3), 50 + 26 * math.sin(k * math.pi / 3), 18)
        C(50, 50, 15, 0), C(50, 50, 10)
    elif name == "glass":
        poly((6, 10), (94, 10), (54, 54), (54, 86), (46, 86), (46, 54)), box(26, 86, 74, 93, 3), poly((22, 18), (78, 18), (66, 30), (34, 30), f=0), C(60, 24, 6)
    elif name == "bed":
        box(4, 24, 12, 84, 2), box(4, 58, 96, 72, 3), box(88, 48, 96, 84, 2), C(28, 46, 11), box(42, 40, 90, 56, 8)
    elif name == "coin":
        C(50, 50, 45), C(50, 50, 36, 0), C(50, 50, 32), line((34, 26), (50, 48), (66, 26), w=6, f=0), line((50, 48), (50, 76), w=6, f=0), line((36, 54), (64, 54), w=4, f=0), line((36, 63), (64, 63), w=4, f=0)
    elif name == "phone":
        box(26, 4, 74, 96, 8), box(32, 14, 68, 80, 2, 0), C(50, 88, 3.5, 0), arc(50, 60, 14, 200, 340, 4), arc(50, 60, 24, 215, 325, 4), C(50, 62, 4)
    elif name == "clock":
        C(50, 50, 46), C(50, 50, 37, 0), line((50, 52), (50, 24), w=6), line((50, 50), (70, 62), w=6), C(50, 50, 6)
        for k in range(12):
            C(50 + 31 * math.sin(k * math.pi / 6), 50 - 31 * math.cos(k * math.pi / 6), 2.2)
    elif name == "clapper":
        box(6, 38, 94, 92, 4), poly((4, 26), (90, 6), (94, 20), (8, 40))
        for x in (14, 38, 62):
            poly((x, 24 - x * 0.2), (x + 11, 21.5 - x * 0.2), (x + 17, 31 - x * 0.2), (x + 6, 34 - x * 0.2), f=0)
    elif name == "dumbbell":
        box(26, 44, 74, 56), box(14, 22, 30, 78, 4), box(70, 22, 86, 78, 4), box(4, 34, 12, 66, 3), box(88, 34, 96, 66, 3)
    elif name == "wrench":
        line((28, 72), (68, 32), w=14), C(74, 26, 20), poly((74, 26), (100, 4), (104, 30), f=0), C(24, 76, 14), C(24, 76, 6, 0)
    elif name == "car":
        poly((10, 50), (24, 28), (68, 28), (84, 50)), box(4, 48, 96, 72, 8), C(26, 73, 11), C(74, 73, 11), C(26, 73, 5, 0), C(74, 73, 5, 0), poly((22, 48), (31, 34), (46, 34), (46, 48), f=0), poly((52, 48), (52, 34), (65, 34), (74, 48), f=0)
    elif name == "washer":
        box(12, 6, 88, 94, 8), C(50, 58, 28, 0), C(50, 58, 21), poly((30, 60), (40, 54), (50, 60), (60, 54), (71, 60), (71, 50), (29, 50), f=0), C(24, 18, 4, 0), box(58, 14, 80, 21, 2, 0)
    elif name == "torii":
        poly((2, 10), (98, 10), (94, 24), (6, 24)), box(12, 36, 88, 44), box(20, 22, 31, 96), box(69, 22, 80, 96), box(45, 22, 55, 38)
    elif name == "kaiju":
        poly(*soft((2, 100), (4, 76), (14, 58), (30, 50), (33, 34), (40, 24), (50, 21), (60, 24), (67, 34), (70, 50), (86, 58), (96, 76), (98, 100)))
        poly(*soft((37, 30), (28, 22), (22, 8), (20, 1), (31, 10), (43, 23))), poly(*soft((63, 30), (72, 22), (78, 8), (80, 1), (69, 10), (57, 23)))
        for x, y, n in ((9, 62, -9), (18, 54, -6), (26, 49, -4), (74, 49, 4), (82, 54, 6), (91, 62, 9)):
            poly((x - 5, y + 9), (x + n, y - 11), (x + 5, y + 5))
        poly((38, 35), (47, 41), (40, 42), f=0), poly((62, 35), (53, 41), (60, 42), f=0)
        poly((36, 49), (64, 49), (60, 60), (50, 64), (40, 60), f=0)
        for x in (39, 45, 51, 57):
            poly((x, 48), (x + 4, 48), (x + 2, 54)), poly((x + 1, 63), (x + 5, 63), (x + 3, 57))
    elif name == "arrow":
        poly((4, 38), (56, 38), (56, 14), (98, 50), (56, 86), (56, 62), (4, 62))
    elif name == "logo":  # Kurokawa Dynamics: a river that runs through a cut hexagon
        ring = [(50 + 47 * math.sin(k * math.pi / 3), 50 - 47 * math.cos(k * math.pi / 3)) for k in range(6)]
        poly(*ring), poly(*[(50 + (x - 50) * 0.74, 50 + (y - 50) * 0.74) for x, y in ring], f=0)
        line((32, 22), (32, 78), w=9), line((50, 14), (50, 86), w=9), line((68, 22), (68, 78), w=9), poly((0, 58), (100, 30), (100, 37), (0, 65), f=0)
    else:
        raise KeyError(name)
    return m


@lru_cache(None)
def icon(name, px=128):
    return _icon(name).resize((px, px), Image.LANCZOS)


KIND_ICONS = {"konbini": "umbrella", "ramen": "bowl", "izakaya": "mug", "arcade": "game", "karaoke": "mic", "fashion": "coat", "sneakers": "shoe", "drugstore": "cross", "electronics": "wrench",
              "records": "record", "cafe": "cup", "flowers": "flower", "hotel": "bed", "bar": "glass", "parking": "car", "laundry": "washer", "sushi": "sushi", "curry": "curry", "beauty": "scissors",
              "dentist": "tooth", "school": "book", "finance": "coin", "club": "eye", "gym": "dumbbell", "books": "book", "cosmetics": "lips", "telecom": "phone", "drink": "drop", "watch": "clock",
              "movie": "clapper", "game": "ghost", "corporation": "logo"}
OWN_ICONS = {"foxfuse": "fox", "kirigitsune": "fox", "solefox": "fox", "kitsunenakanai": "fox", "junihiki": "cat", "nekonohitai": "cat", "nekonotecha": "paw", "bubblefrog": "frog", "kerodrug": "frog",
             "denkikujira": "whale", "takosumi": "octopus", "nemuridako": "octopus", "kaitei2": "fish", "iwashigumo": "fish", "gyorai": "fish", "magurodensha": "fish", "dripmoon": "moon", "getsumen": "fullmoon",
             "loanmangetsu": "fullmoon", "gekkaskin": "moon", "tsukinoshio": "moon", "tsuki10g": "moon", "utagoerocket": "rocket", "sorobanrocket": "rocket", "amefurashi": "drop", "kaminarizero": "bolt",
             "cakekaminari": "bolt", "kushirakurai": "bolt", "voltalley": "bolt", "barberraiko": "bolt", "kuchibenidenki": "lips", "megatanuki": "tanuki", "tanukinegoto": "tanuki", "mechatanuki": "tanuki",
             "koganedanuki": "tanuki", "ryukushami": "dragon", "yonakidori": "bird", "denshobato": "bird", "kemuribancho": "skewer", "akachochin6": "lantern", "seventhlantern": "lantern", "lantern24": "lantern",
             "hotarustand": "star", "hoshikuzumama": "star", "hoshimono": "star", "nihaimenouso": "sake", "kutsushitabank": "sock", "mizutama": "crepe", "cogandkoi": "koi", "mirrorkoi": "koi", "nailkingyo": "koi",
             "cassette0": "cassette", "echocastle": "note", "singfog": "note", "bmennoame": "drop", "inarivolt": "torii", "kicksshrine": "torii", "gorumaga": "kaiju", "lastumbrella": "umbrella",
             "hokennokasa": "umbrella", "kasadoko": "umbrella", "kasatate": "umbrella", "yobashirigp": "car", "ohmsgarden": "bolt", "kurokawatrust": "logo", "matsugebus": "eye", "ametoyoga": "drop", "oninohirune": "sake"}


def icon_of(brand):
    return OWN_ICONS.get(brand.id, KIND_ICONS[brand.kind])


# ---- Faces of light boxes ----

def backlight(image, tubes=0, vertical=False, strength=0.22):
    """Light boxes are darker at the edges, and in old ones you see the tubes behind the plastic."""
    w, h = image.size
    y, x = np.mgrid[0:h, 0:w]
    edge = np.minimum(np.minimum(x + 1, w - x), np.minimum(y + 1, h - y)) / (0.22 * min(w, h))
    shade = 1 - strength * (1 - np.clip(edge, 0, 1)) ** 1.6
    if tubes:
        t = (x / w if vertical else y / h) * tubes
        shade = shade * (0.93 + 0.07 * np.cos((t % 1 - 0.5) * 2 * math.pi))
    return Image.fromarray(np.clip(np.asarray(image, "f4") * shade[..., None], 0, 255).astype("u1"))


def frame(image, fill, width, inset=0, radius=0):
    d = ImageDraw.Draw(image)
    d.rounded_rectangle([inset, inset, image.width - 1 - inset, image.height - 1 - inset], radius, outline=color(fill), width=int(width))


def grounds(brand):
    """Ground and letter color. Pale grounds are toned down, because a white light box would outshine the street."""
    ground, letters = color(brand.main), color(brand.accent)
    return ground, letters


def cell(brand, style, px):
    """One tenant on a stack of signs, square"""
    dice = random.Random(brand.id)
    s = px * 2
    ground, letters = grounds(brand)
    dark = light(ground) < 0.16
    lines = names.lines(brand.japanese)
    im = gradient((s, s), mix(ground, (255, 255, 255), 0.10 if not dark else 0.03), mix(ground, (0, 0, 0), 0.16)) if style != 4 else Image.new("RGB", (s, s), ground)
    d = ImageDraw.Draw(im)
    glow = s * 0.018 if dark else 0
    m = s * 0.08
    if style == 0:  # name large, Latin below
        put(im, stack(lines, brand.font, (s - 2 * m, s * 0.62)), (s / 2, s * 0.42), letters, glow=glow)
        put(im, fit(across(brand.latin, brand.latin_font), (s - 2 * m, s * 0.11), 1.1), (s / 2, s * 0.86), letters)
        d.rectangle([m, s * 0.765, s - m, s * 0.775], fill=letters)
    elif style == 1:  # icon above the name
        put(im, icon(icon_of(brand), int(s * 0.40)), (s / 2, s * 0.27), letters, glow=glow)
        put(im, stack(lines if len(lines) < 3 else ["".join(lines)], brand.font, (s - 2 * m, s * 0.38), 0.06), (s / 2, s * 0.72), letters, glow=glow)
    elif style == 2:  # band in the second color
        d.rectangle([0, s * 0.70, s, s], fill=letters)
        put(im, stack(lines, brand.font, (s - 2 * m, s * 0.54)), (s / 2, s * 0.36), letters, glow=glow)
        put(im, fit(across(brand.latin.upper(), brand.latin_font), (s - 2 * m, s * 0.15), 1.15), (s / 2, s * 0.85), ground)
    elif style == 3 and len(lines) < 4:  # written from top to bottom, icon in the corner
        put(im, stack(lines, brand.font, (s * 0.62, s - 2 * m), 0.1, True), (s * 0.60, s / 2), letters, glow=glow)
        put(im, icon(icon_of(brand), int(s * 0.22)), (s * 0.16, s * 0.18), letters)
        put(im, fit(down(brand.latin.upper()[:16], brand.latin_font), (s * 0.10, s * 0.58), 1.1), (s * 0.16, s * 0.63), letters)
    else:  # icon large behind the name
        put(im, icon(icon_of(brand), int(s * 0.96)), (s * 0.5, s * 0.5), mix(ground, letters, 0.24))
        put(im, stack(lines, brand.font, (s - 2 * m, s * 0.66)), (s / 2, s * 0.5), letters, glow=glow, outline=s * 0.018, outline_color=ground)
    if dice.random() < 0.45:
        frame(im, letters, s * 0.012, s * 0.03)
    return backlight(im.resize((px, px), Image.LANCZOS), dice.choice((0, 0, 3, 4)))


def tall(brand, w, h, word=None):
    """A high sign with the name from top to bottom. word: a generic word in small letters at the foot"""
    dice = random.Random(brand.id + "tall")
    W, H = w * 2, h * 2
    ground, letters = grounds(brand)
    dark = light(ground) < 0.16
    style = dice.randrange(4)
    im = gradient((W, H), mix(ground, (255, 255, 255), 0.06), ground, mix(ground, (0, 0, 0), 0.2))
    d = ImageDraw.Draw(im)
    glow = W * 0.03 if dark else 0
    name = brand.japanese.replace(" ", "　")
    top, foot = H * 0.04, H * 0.96
    if style in (0, 1):
        size = W * 0.72
        d.rectangle([0, 0, W, W * 0.98], fill=letters if style == 0 else ground)
        put(im, icon(icon_of(brand), int(size)), (W / 2, W * 0.49), ground if style == 0 else letters, glow=glow * style)
        top = W * 1.08
    if style in (1, 2):
        d.rectangle([0, H - W * 0.62, W, H], fill=letters)
        put(im, fit(across(word, "noto") if word and len(word) < 5 else stack([word[:len(word) // 2], word[len(word) // 2:]] if word else [brand.latin], "noto" if word else brand.latin_font, (W * 0.8, W * 0.4)), (W * 0.84, W * 0.42)), (W / 2, H - W * 0.31), ground)
        foot = H - W * 0.72
    put(im, stack([name], brand.font, (W * 0.78, foot - top), vertical=True, stretch=1.5), (W / 2, (top + foot) / 2), letters, glow=glow)
    if style == 3:
        frame(im, letters, W * 0.03, W * 0.05, W * 0.06)
    return backlight(im.resize((w, h), Image.LANCZOS), dice.choice((0, 2, 2)), vertical=True)


def panel(brand, w, h):
    """A wide sign that lies flat on the wall"""
    dice = random.Random(brand.id + "panel")
    W, H = w * 2, h * 2
    ground, letters = grounds(brand)
    dark = light(ground) < 0.16
    glow = H * 0.035 if dark else 0
    im = gradient((W, H), mix(ground, (255, 255, 255), 0.08), mix(ground, (0, 0, 0), 0.14))
    d = ImageDraw.Draw(im)
    style = dice.randrange(4)
    one = brand.japanese
    if style == 0:  # icon left, name, Latin below
        put(im, icon(icon_of(brand), int(H * 0.74)), (H * 0.52, H / 2), letters, glow=glow)
        put(im, fit(across(one, brand.font), (W - H * 1.25, H * 0.52)), (H * 1.0, H * 0.40), letters, "lm", glow=glow)
        put(im, fit(across(brand.latin.upper(), brand.latin_font), (W - H * 1.25, H * 0.17), 1.1), (H * 1.02, H * 0.82), letters, "lm")
    elif style == 1:  # Latin large, Japanese in a field at the right
        d.rectangle([W - H * 1.05, 0, W, H], fill=letters)
        put(im, stack(names.lines(one), brand.font, (H * 0.9, H * 0.82), 0.1), (W - H * 0.525, H / 2), ground)
        put(im, fit(across(brand.latin, brand.latin_font), (W - H * 1.35, H * 0.6), 1.3), ((W - H * 1.05) / 2, H / 2), letters, glow=glow)
    elif style == 2:  # name over the full width, slogan below
        put(im, fit(across(one, brand.font), (W * 0.92, H * 0.56), 1.4), (W / 2, H * 0.38), letters, glow=glow)
        put(im, fit(across(brand.slogan.strip("。"), "noto"), (W * 0.86, H * 0.16)), (W / 2, H * 0.83), letters)
    else:  # diagonal cut
        d.polygon([(0, 0), (H * 1.35, 0), (H * 0.95, H), (0, H)], fill=letters)
        put(im, icon(icon_of(brand), int(H * 0.7)), (H * 0.52, H / 2), ground)
        put(im, fit(across(one, brand.font), (W - H * 1.65, H * 0.66), 1.35), (W - H * 0.15, H / 2), letters, "rm", glow=glow)
    if dice.random() < 0.4:
        frame(im, letters, H * 0.02, H * 0.04)
    return backlight(im.resize((w, h), Image.LANCZOS), dice.choice((0, 2, 3)))


def disc(brand, px):
    """A round sign. The corners outside the circle never show."""
    s = px * 2
    ground, letters = grounds(brand)
    dice = random.Random(brand.id + "disc")
    im = Image.new("RGB", (s, s), ground)
    d = ImageDraw.Draw(im)
    d.ellipse([s * 0.04, s * 0.04, s * 0.96, s * 0.96], outline=letters, width=int(s * 0.03))
    if dice.random() < 0.5:
        put(im, icon(icon_of(brand), int(s * 0.52)), (s / 2, s * 0.40), letters)
        put(im, fit(across(brand.japanese.replace(" ", ""), brand.font), (s * 0.66, s * 0.17), 1.3), (s / 2, s * 0.75), letters)
    else:
        put(im, stack(names.lines(brand.japanese), brand.font, (s * 0.66, s * 0.60)), (s / 2, s / 2), letters)
    return backlight(im.resize((px, px), Image.LANCZOS))


def word_tall(word, ground, letters, font, w, h):
    """A generic word from top to bottom, for example 居酒屋"""
    W, H = w * 2, h * 2
    im = gradient((W, H), mix(ground, (255, 255, 255), 0.08), mix(ground, (0, 0, 0), 0.12))
    put(im, stack([word], font, (W * 0.80, H * 0.92), vertical=True, stretch=1.6), (W / 2, H / 2), letters, glow=W * 0.03 if light(ground) < 0.16 else 0)
    frame(im, letters, W * 0.025, W * 0.04)
    return backlight(im.resize((w, h), Image.LANCZOS), 2, vertical=True)


def letter(char, ground, letters, font, px):
    """One big character on a window"""
    s = px * 2
    im = Image.new("RGB", (s, s), color(ground))
    put(im, fit(across(char, font), (s * 0.8, s * 0.8), 1.1), (s / 2, s / 2), letters)
    return im.resize((px, px), Image.LANCZOS)


def lantern(text, ground, letters, w, h):
    """The skin of a paper lantern, all around: the text is there twice."""
    W, H = w * 2, h * 2
    im = gradient((W, H), mix(ground, (0, 0, 0), 0.35), ground, mix(ground, (255, 220, 160), 0.18), ground, mix(ground, (0, 0, 0), 0.35))
    for x in (0.25, 0.75):
        put(im, stack([text], "mincho" if len(text) < 3 else "potta", (W * 0.24, H * 0.66), vertical=True, stretch=1.3), (W * x, H / 2), letters)
    a = np.asarray(im, "f4")
    ribs = 0.82 + 0.18 * np.abs(np.sin(np.arange(H) / H * math.pi * 14)) ** 0.5  # bamboo rings press into the paper
    return Image.fromarray(np.clip(a * ribs[:, None, None], 0, 255).astype("u1")).resize((w, h), Image.LANCZOS)


def house_name(text, k, w, h):
    """The small plate with the name of the house on top of a stack"""
    ground, letters = (((228, 230, 226), (20, 24, 34)), ((16, 34, 80), (240, 240, 232)), ((24, 24, 26), (238, 214, 160)), ((120, 20, 24), (250, 240, 226)))[k % 4]
    im = Image.new("RGB", (w * 2, h * 2), ground)
    put(im, fit(across(text, "mincho" if k % 3 == 2 else "noto"), (w * 1.84, h * 1.36), 1.35), (w, h), letters)
    return backlight(im.resize((w, h), Image.LANCZOS))


# ---- Large pictures ----

def rain(image, count, fill, seed=1, slant=0.12, length=(30, 120), width=2):
    dice = random.Random(seed)
    layer = Image.new("L", image.size)
    d = ImageDraw.Draw(layer)
    for _ in range(count):
        x, y, n = dice.uniform(-50, image.width + 50), dice.uniform(-80, image.height), dice.uniform(*length)
        d.line([(x, y), (x - n * slant, y + n)], fill=dice.randrange(60, 200), width=width)
    image.paste(Image.new("RGB", image.size, color(fill)), (0, 0), layer)


def dots(image, fill, step, reach, center=(0.5, 0.5), grow=1.0):
    """Printed halftone dots that shrink away from a point"""
    d = ImageDraw.Draw(image)
    w, h = image.size
    for j in range(-1, int(h / step) + 2):
        for i in range(-1, int(w / step) + 2):
            x, y = (i + 0.5 * (j % 2)) * step, j * step
            r = step * 0.62 * grow * (1 - math.hypot(x - center[0] * w, y - center[1] * h) / (reach * max(w, h)))
            if r > 0.6:
                d.ellipse([x - r, y - r, x + r, y + r], fill=color(fill))


def rays(image, a, b, count=18, center=(0.5, 0.5), turn=0.0):
    d = ImageDraw.Draw(image)
    w, h = image.size
    cx, cy, r = center[0] * w, center[1] * h, 2 * max(w, h)
    d.rectangle([0, 0, w, h], fill=color(a))
    for k in range(count):
        t0, t1 = (2 * math.pi * (k + turn) / count), (2 * math.pi * (k + 0.5 + turn) / count)
        d.polygon([(cx, cy), (cx + r * math.cos(t0), cy + r * math.sin(t0)), (cx + r * math.cos(t1), cy + r * math.sin(t1))], fill=color(b))


def can(w, h, main, band, title, font):
    """A drink can with shading. Returns picture and mask."""
    body = gradient((w, h), mix(main, (0, 0, 0), 0.55), main, mix(main, (255, 255, 255), 0.55), main, mix(main, (0, 0, 0), 0.6), angle=0)
    d = ImageDraw.Draw(body)
    shade = np.asarray(gradient((w, h), (90, 90, 90), (255, 255, 255), (150, 150, 150), (70, 70, 70), angle=0), "f4") / 255
    label = Image.new("RGB", (w, h), color(band))
    put(label, stack([title], font, (w * 0.62, h * 0.66), vertical=True, stretch=1.4), (w / 2, h * 0.5), main)
    label = Image.fromarray((np.asarray(label, "f4") * shade).astype("u1"))
    body.paste(label.crop((0, int(h * 0.16), w, int(h * 0.86))), (0, int(h * 0.16)))
    mask = Image.new("L", (w, h))
    m = ImageDraw.Draw(mask)
    m.rounded_rectangle([0, h * 0.05, w - 1, h * 0.97], w * 0.13, fill=255)
    m.rounded_rectangle([w * 0.08, 0, w * 0.92, h * 0.2], w * 0.05, fill=255)
    d = ImageDraw.Draw(body)
    d.rectangle([0, 0, w, h * 0.045], fill=(205, 210, 216))
    d.ellipse([w * 0.12, h * 0.005, w * 0.88, h * 0.05], fill=(120, 124, 130))
    return body, mask


def skyline(w, h, seed, low=0.2, high=0.9, step=(18, 60), windows=None):
    """Houses as a mask. windows: a picture that gets small lit windows in this color"""
    dice = random.Random(seed)
    mask = Image.new("L", (w, h))
    d = ImageDraw.Draw(mask)
    lit = Image.new("L", (w, h))
    dl = ImageDraw.Draw(lit)
    x = -5
    while x < w:
        bw, bh = dice.randrange(*step), h * dice.uniform(low, high)
        d.rectangle([x, h - bh, x + bw, h], fill=255)
        for yy in range(int(h - bh + 6), h, 9):
            for xx in range(int(x + 4), int(x + bw - 4), 7):
                if dice.random() < 0.3:
                    dl.rectangle([xx, yy, xx + 2, yy + 3], fill=255)
        x += bw + dice.choice((0, 0, 3))
    return mask, lit


def ad_thunder(w, h):
    b = names.BY_ID["kaminarizero"]
    im = Image.new("RGB", (w, h))
    rays(im, "#FFE600", "#FFB800", 20, (0.33, 0.5), 0.2)
    dots(im, "#FF7A00", w * 0.022, 0.55, (1.02, 0.1))
    bolt = icon("bolt", int(h * 1.5))
    put(im, bolt, (w * 0.33, h * 0.5), "#0A0A0A")
    body, mask = can(int(h * 0.42), int(h * 0.82), color("#FFE600"), color("#101010"), "カミナリ", "reggae")
    turned, tm = body.rotate(12, Image.BICUBIC, True), mask.rotate(12, Image.BICUBIC, True)
    im.paste(turned, (int(w * 0.33 - turned.width / 2), int(h * 0.5 - turned.height / 2)), tm)
    put(im, stack(["充電、", "三秒。"], "reggae", (w * 0.42, h * 0.62), 0.08), (w * 0.755, h * 0.40), "#0A0A0A", outline=h * 0.012, outline_color="#FFFFFF")
    put(im, fit(across("KAMINARI ZERO", "bungee"), (w * 0.42, h * 0.12)), (w * 0.755, h * 0.83), "#E1001A")
    return im


def ad_moon(w, h):
    im = gradient((w, h), "#02041A", "#0B0F5C", "#3A2BC8")
    dice = random.Random(4)
    d = ImageDraw.Draw(im)
    for _ in range(160):
        x, y, r = dice.uniform(0, w), dice.uniform(0, h), dice.choice((1, 1, 1, 2))
        d.ellipse([x - r, y - r, x + r, y + r], fill=(200, 220, 255))
    r = h * 0.62
    moon = radial((int(2 * r), int(2 * r)), "#F2DC8C", "#4E6CC8", (0.35, 0.35), 0.75, 1.2)
    md = ImageDraw.Draw(moon)
    for _ in range(26):
        x, y, q = dice.uniform(0.1, 0.9) * 2 * r, dice.uniform(0.1, 0.9) * 2 * r, dice.uniform(0.02, 0.11) * r
        md.ellipse([x - q, y - q, x + q, y + q], fill=mix("#C9B06A", "#5F78C4", dice.random()))
        md.arc([x - q, y - q, x + q, y + q], 200, 340, fill=(255, 240, 190), width=2)
    moon = moon.filter(ImageFilter.GaussianBlur(1.2))
    mask = Image.new("L", moon.size)
    ImageDraw.Draw(mask).ellipse([0, 0, 2 * r, 2 * r], fill=255)
    put(im, mask, (w * 0.80, h * 0.62), moon, glow=h * 0.07, glow_color="#5E7BFF")
    for k in range(5):
        q = h * (0.72 + 0.13 * k)
        d.arc([w * 0.80 - q, h * 0.62 - q, w * 0.80 + q, h * 0.62 + q], 150, 235, fill=mix("#7DF9FF", "#1A1A80", k / 5), width=int(h * 0.02))
    put(im, stack(["月まで、", "圏内。"], "noto", (w * 0.50, h * 0.58), 0.1), (w * 0.05, h * 0.38), "#FFFFFF", "lm", glow=h * 0.02, glow_color="#6A7BFF")
    put(im, fit(across("TSUKI 10G", "orbitron"), (w * 0.36, h * 0.12)), (w * 0.05, h * 0.84), "#7DF9FF", "lm")
    return im


def ad_race(w, h):
    im = gradient((w, h), "#12003A", "#5A0BA8", "#FF3D9A", "#FFB35C")
    d = ImageDraw.Draw(im)
    horizon = h * 0.52
    r = h * 0.38
    for k in range(24):  # a low sun cut into stripes
        y0 = horizon - r + k * r / 24
        half = math.sqrt(max(r * r - (horizon - y0 - r / 48) ** 2, 0))
        if k < 9 or k % 3:
            d.rectangle([w * 0.5 - half, y0, w * 0.5 + half, y0 + r / 24 + 1], fill=mix("#FFF17A", "#FF4F7A", k / 24))
    for x0, seed in ((0, 3), (w * 0.70, 5)):
        mask, lit = skyline(int(w * 0.30), int(h * 0.42), seed)
        im.paste(Image.new("RGB", mask.size, (22, 4, 52)), (int(x0), int(horizon - mask.height)), mask)
        im.paste(Image.new("RGB", mask.size, (80, 240, 255)), (int(x0), int(horizon - mask.height)), ImageChops.multiply(lit, mask))
    d.rectangle([0, horizon, w, h], fill=(14, 2, 40))
    for k in range(-14, 15):
        d.line([(w / 2 + k * w * 0.012, horizon), (w / 2 + k * w * 0.16, h)], fill=(255, 47, 208), width=3)
    for k in range(9):
        y = horizon + (h - horizon) * (k / 8) ** 2.1
        d.line([(0, y), (w, y)], fill=(255, 47, 208), width=1 + k // 3)
    # The car from behind
    cx, by, c = w * 0.5, h * 0.95, h * 0.0058
    q = lambda *p: [(cx + x * c, by - y * c) for x, y in p]
    d.polygon(q((-58, 6), (-62, 34), (-44, 44), (-32, 66), (32, 66), (44, 44), (62, 34), (58, 6)), fill=(8, 6, 16))
    d.polygon(q((-36, 44), (-28, 61), (28, 61), (36, 44)), fill=(40, 90, 150))
    d.rectangle([*q((-56, 30))[0], *q((56, 25))[0]], fill=(255, 40, 60))
    d.rectangle([*q((-24, 20))[0], *q((24, 10))[0]], fill=(250, 240, 180))
    d.rectangle([*q((-70, 52))[0], *q((70, 48))[0]], fill=(8, 6, 16))
    put(im, fit(across("4649", "teko"), (44 * c, 8 * c)), (cx, by - 15 * c), "#101010")
    for x in (-46, 46):
        d.rounded_rectangle([cx + (x - 9) * c, by - 12 * c, cx + (x + 9) * c, by + 2 * c], 3 * c, fill=(2, 2, 6))
    put(im, fit(across("夜走りGP", "dela"), (w * 0.56, h * 0.23), 1.3), (w * 0.5, h * 0.145), "#FFFFFF", outline=h * 0.014, outline_color="#FF2FD0", shadow=(h * 0.02, "#2A0060"))
    put(im, fit(across("信号は、全部青。", "noto"), (w * 0.26, h * 0.07)), (w * 0.035, h * 0.92), "#FFF17A", "lm")
    put(im, fit(across("YOBASHIRI GP  1.31", "orbitron"), (w * 0.26, h * 0.07)), (w * 0.965, h * 0.92), "#5CF2FF", "rm")
    return im


def ad_beast(w, h):
    im = radial((w, h), "#FFB03A", "#2A0508", (0.36, 0.5), 0.62, 0.8)
    beast = icon("kaiju", int(h * 1.12))
    d = ImageDraw.Draw(im)
    dice = random.Random(31)
    for _ in range(7):  # lightning around it
        x, y = w * 0.36 + dice.choice((-1, 1)) * dice.uniform(0.25, 0.7) * h, 0
        points = [(x, y)]
        while points[-1][1] < h * 0.6:
            points.append((points[-1][0] + dice.uniform(-1, 1) * h * 0.06, points[-1][1] + h * 0.07))
        d.line(points, fill=(255, 220, 150), width=int(h * 0.006))
    put(im, beast, (w * 0.36, h * 0.50), "#120406", glow=h * 0.04, glow_color="#FF5A10")
    shine = Image.new("L", beast.size)
    hole = ImageDraw.Draw(shine)
    k = beast.width / 100
    for points in (((38, 35), (47, 41), (40, 42)), ((62, 35), (53, 41), (60, 42))):
        hole.polygon([(x * k, y * k) for x, y in points], fill=255)
    put(im, shine, (w * 0.36, h * 0.50), "#FFFBD0", glow=h * 0.02, glow_color="#FFE060")
    mask, lit = skyline(w, int(h * 0.34), 9, 0.15, 0.8)
    im.paste(Image.new("RGB", mask.size, (6, 2, 6)), (0, h - mask.height), mask)
    im.paste(Image.new("RGB", mask.size, (255, 190, 90)), (0, h - mask.height), ImageChops.multiply(lit, mask))
    fog = Image.fromarray((np.clip(np.sin(np.linspace(0, 9, w))[None, :] * 14 + np.linspace(-120, 200, int(h * 0.5))[:, None], 0, 150)).astype("u1"))
    im.paste(Image.new("RGB", fog.size, (255, 120, 60)), (0, h - fog.height), fog.point(lambda v: v // 2))
    put(im, stack(["霧獣", "ゴルマガ"], "reggae", (w * 0.36, h * 0.66), 0.06), (w * 0.78, h * 0.42), "#FFF3D6", glow=h * 0.03, glow_color="#FF2A00")
    put(im, fit(across("霧が、吠えた。", "mincho"), (w * 0.3, h * 0.08)), (w * 0.78, h * 0.84), "#FFD27A")
    put(im, fit(across("天霧シネマ系 深夜二時", "noto"), (w * 0.22, h * 0.05)), (w * 0.78, h * 0.93), "#FFFFFF")
    return im


def ad_lips(w, h):
    im = gradient((w, h), "#FF1F6B", "#B0004A", "#4A0030", angle=20)
    dots(im, "#FF6FA8", w * 0.02, 0.4, (0.0, 0.0))
    s = int(h * 1.18)
    mouth = icon("lips", s)
    put(im, mouth, (w * 0.32, h * 0.52), gradient((s, s), "#FF5A8C", "#FF0044", "#8A0028"), outline=h * 0.012, outline_color="#FFD0E0")
    d = ImageDraw.Draw(im)
    for x, y, q in ((0.22, 0.36, 0.05), (0.40, 0.34, 0.035), (0.36, 0.72, 0.045)):
        d.ellipse([w * x - h * q * 2, h * y - h * q * 0.6, w * x + h * q * 2, h * y + h * q * 0.6], fill=(255, 225, 235))
    for x, y, size, turn in ((0.035, 0.16, 0.30, 35), (0.10, 0.88, 0.26, 150), (0.545, 0.90, 0.24, 215), (0.53, 0.12, 0.26, -30)):
        put(im, icon("bolt", int(h * size)).rotate(turn, Image.BICUBIC, expand=True), (w * x, h * y), "#FFF27A", glow=h * 0.02, glow_color="#FFD000")
    put(im, stack(["唇に、", "通電。"], "maru", (w * 0.36, h * 0.56), 0.1), (w * 0.78, h * 0.38), "#FFFFFF")
    put(im, fit(across("Lipstick Electric", "tiltneon"), (w * 0.36, h * 0.13)), (w * 0.78, h * 0.78), "#FFE45C")
    put(im, fit(across("くちべに電気 新色 24色", "noto"), (w * 0.28, h * 0.06)), (w * 0.78, h * 0.91), "#FFD0E0")
    return im


def ad_shoe(w, h):
    im = gradient((w, h), "#00C2FF", "#0072D6", "#003C9E", angle=60)
    d = ImageDraw.Draw(im)
    dice = random.Random(12)
    for k in range(34):  # a crown of water
        a = math.pi * (1 + k / 33) + dice.uniform(-0.05, 0.05)
        n = h * dice.uniform(0.25, 0.62)
        x, y = w * 0.36 + math.cos(a) * n * (1.7 if math.cos(a) < 0 else 0.85), h * 0.86 + math.sin(a) * n
        d.polygon([(w * 0.36 + math.cos(a - 0.05) * h * 0.3, h * 0.86), (w * 0.36 + math.cos(a + 0.05) * h * 0.3, h * 0.86), (x, y)], fill=mix("#FFFFFF", "#7FE4FF", dice.random()))
        q = h * dice.uniform(0.008, 0.028)
        d.ellipse([x - q, y - q * 2.4, x + q, y], fill=(255, 255, 255))
    d.ellipse([w * 0.05, h * 0.80, w * 0.67, h * 0.99], fill=(0, 40, 120))
    d.ellipse([w * 0.09, h * 0.82, w * 0.63, h * 0.96], fill=(120, 220, 255))
    s = int(h * 0.92)
    shoe = icon("shoe", s).rotate(14, Image.BICUBIC)
    put(im, shoe, (w * 0.36, h * 0.43), gradient((s, s), "#FFF200", "#FF8A00", angle=30), outline=h * 0.012, outline_color="#0A1240")
    put(im, stack(["水たまりは、", "助走だ。"], "rocknroll", (w * 0.36, h * 0.46), 0.14), (w * 0.79, h * 0.34), "#FFFFFF", outline=h * 0.01, outline_color="#003C9E")
    put(im, fit(across("PUDDLE JUMP", "bungee"), (w * 0.36, h * 0.14)), (w * 0.79, h * 0.72), "#FFF200")
    put(im, fit(across("防水二号 発売中", "noto"), (w * 0.26, h * 0.07)), (w * 0.79, h * 0.88), "#FFFFFF")
    return im


def ad_pigeon(w, h):
    im = Image.new("RGB", (w, h))
    rays(im, "#FF7A00", "#FF9226", 26, (0.70, 0.45))
    s = int(h * 0.98)
    bird = icon("bird", s)
    put(im, bird, (w * 0.71, h * 0.47), "#FFFFFF", shadow=(h * 0.03, "#B34700"))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([w * 0.615, h * 0.66, w * 0.70, h * 0.92], h * 0.02, fill=(30, 34, 60))
    d.rectangle([w * 0.623, h * 0.685, w * 0.692, h * 0.88], fill=(120, 240, 255))
    d.line([(w * 0.6575, h * 0.66), (w * 0.69, h * 0.60)], fill=(30, 34, 60), width=int(h * 0.012))
    put(im, stack(["迷わず、", "届く。"], "maru", (w * 0.42, h * 0.60), 0.1), (w * 0.255, h * 0.36), "#FFFFFF", shadow=(h * 0.018, "#B34700"))
    d.rounded_rectangle([w * 0.05, h * 0.74, w * 0.46, h * 0.92], h * 0.09, fill=(30, 34, 60))
    put(im, fit(across("伝書鳩モバイル", "maru"), (w * 0.34, h * 0.10)), (w * 0.255, h * 0.83), "#FFFFFF")
    return im


def ad_sing(w, h):
    im = gradient((w, h), "#100018", "#2A0048", "#0A0010")
    d = ImageDraw.Draw(im)
    for k in range(64):  # a wave of sound in all colors
        x = w * (k + 0.5) / 64
        n = h * (0.10 + 0.34 * abs(math.sin(k * 0.41) * math.sin(k * 0.13 + 0.6)))
        c = tuple(int(255 * max(0, min(1, abs((k / 64 + o) % 1 * 6 - 3) - 1))) for o in (0, 2 / 3, 1 / 3))
        d.rounded_rectangle([x - w * 0.005, h * 0.5 - n, x + w * 0.005, h * 0.5 + n], w * 0.005, fill=mix(c, (255, 40, 140), 0.35))
    im = Image.blend(im, im.filter(ImageFilter.GaussianBlur(h * 0.02)), 0.4)
    put(im, fit(across("歌え。", "reggae"), (w * 0.52, h * 0.46), 1.3), (w * 0.30, h * 0.36), "#FFFFFF", outline=h * 0.02, outline_color="#FF2E6E")
    put(im, fit(across("誰も聞いていない。", "reggae"), (w * 0.62, h * 0.20), 1.2), (w * 0.62, h * 0.73), "#FFE93B", outline=h * 0.014, outline_color="#100018")
    s = int(h * 0.62)
    put(im, icon("mic", s), (w * 0.83, h * 0.34), gradient((s, s), "#FFFFFF", "#FF5AA0"), outline=h * 0.012, outline_color="#100018")
    put(im, fit(across("絶叫ルーム  ZEKKYO ROOM  天霧駅前", "noto"), (w * 0.5, h * 0.055)), (w * 0.05, h * 0.92), "#FF8FC0", "lm")
    return im


def ad_soda(w, h):
    im = Image.new("RGB", (w, h))
    rays(im, "#FF1F6B", "#FF5C94", 22, (0.5, 0.52), 0.1)
    dots(im, "#FFF200", w * 0.055, 0.36, (0.5, 0.52), 1.1)
    cw, ch = int(w * 0.46), int(h * 0.46)
    body, mask = can(cw, ch, color("#FFF200"), color("#FF1F6B"), "爆音", "dela")
    turned, tm = body.rotate(-10, Image.BICUBIC, True), mask.rotate(-10, Image.BICUBIC, True)
    dice = random.Random(3)
    d = ImageDraw.Draw(im)
    for _ in range(40):
        a, n, q = dice.uniform(-2.5, -0.6), dice.uniform(0.2, 0.55) * h, dice.uniform(0.01, 0.035) * w
        x, y = w * 0.55 + math.cos(a) * n * 0.7, h * 0.36 + math.sin(a) * n * 0.6
        d.ellipse([x - q, y - q, x + q, y + q], fill=(255, 255, 255))
    im.paste(turned, (int(w * 0.5 - turned.width / 2), int(h * 0.53 - turned.height / 2)), tm)
    put(im, fit(across("爆音ソーダ", "dela"), (w * 0.92, h * 0.16), 1.5), (w * 0.5, h * 0.12), "#FFF200", outline=w * 0.018, outline_color="#5A0030")
    put(im, stack(["開けた瞬間、", "フェス。"], "dela", (w * 0.86, h * 0.17), 0.12), (w * 0.5, h * 0.88), "#FFFFFF", outline=w * 0.016, outline_color="#5A0030")
    return im


def ad_coat(w, h):
    im = gradient((w, h), "#7FA7B8", "#4B7388", "#22404F")
    rain(im, 260, "#E8F6FF", 6)
    s = int(w * 1.02)
    d = ImageDraw.Draw(im)
    d.line([(w * 0.72, h * 0.20), (w * 0.80, h * 0.62)], fill=(240, 240, 240), width=int(w * 0.018))
    top = Image.new("L", (w, h))
    t = ImageDraw.Draw(top)
    t.pieslice([w * 0.06, h * 0.075, w * 1.10, h * 0.50], 188, 352, fill=255)
    put(im, top, (w * 0.5, h * 0.5), gradient((w, h), "#2A3440", "#0C1016"))
    for k in range(1, 6):
        d.line([(w * 0.58, h * 0.077), (w * (0.10 + 0.16 * k), h * (0.262 - 0.012 * abs(k - 3)))], fill=(70, 84, 98), width=3)
    put(im, icon("coat", s), (w * 0.5, h * 0.62), gradient((s, s), "#FFE23A", "#F0A800"), outline=w * 0.012, outline_color="#1A2A30")
    d.polygon(soft((w * 0.33, h * 0.42), (w * 0.35, h * 0.32), (w * 0.5, h * 0.265), (w * 0.65, h * 0.32), (w * 0.67, h * 0.42), (w * 0.5, h * 0.47)), fill=color("#FFD400"), outline=color("#1A2A30"))
    d.polygon(soft((w * 0.40, h * 0.40), (w * 0.41, h * 0.335), (w * 0.5, h * 0.30), (w * 0.59, h * 0.335), (w * 0.60, h * 0.40), (w * 0.5, h * 0.44)), fill=(18, 24, 32))
    for x in (0.462, 0.538):
        d.ellipse([w * x - 7, h * 0.37 - 7, w * x + 7, h * 0.37 + 7], fill=(255, 255, 255))
    rain(im, 90, "#FFFFFF", 7, width=3)
    d.rectangle([0, h * 0.80, w, h], fill=color("#FFD400"))
    put(im, stack(["濡れる街の、", "正装。"], "maru", (w * 0.86, h * 0.12), 0.12), (w * 0.5, h * 0.872), "#101010")
    put(im, fit(across("RAINCOAT CLUB", "bungee"), (w * 0.8, h * 0.035)), (w * 0.5, h * 0.965), "#101010")
    return im


def ad_watch(w, h):
    im = radial((w, h), "#2A2118", "#050404", (0.5, 0.42), 0.7)
    d = ImageDraw.Draw(im)
    cx, cy, r = w * 0.5, h * 0.42, w * 0.37
    d.polygon([(cx - r * 0.52, 0), (cx + r * 0.52, 0), (cx + r * 0.60, cy - r * 0.8), (cx - r * 0.60, cy - r * 0.8)], fill=(44, 26, 16))
    d.polygon([(cx - r * 0.60, cy + r * 0.8), (cx + r * 0.60, cy + r * 0.8), (cx + r * 0.52, h * 0.80), (cx - r * 0.52, h * 0.80)], fill=(44, 26, 16))
    ring = gradient((int(2.2 * r), int(2.2 * r)), "#FFF0C0", "#8A6A30", "#FFE6A0", "#6A4A18", angle=45)
    m = Image.new("L", ring.size)
    ImageDraw.Draw(m).ellipse([0, 0, *ring.size], fill=255)
    put(im, m, (cx, cy), ring)
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(12, 12, 16))
    for k in range(60):
        a, n = k * math.pi / 30, 0.90 if k % 5 else 0.80
        d.line([(cx + math.sin(a) * r * n, cy - math.cos(a) * r * n), (cx + math.sin(a) * r * 0.95, cy - math.cos(a) * r * 0.95)], fill=(233, 217, 168), width=2 if k % 5 else 6)
    for t, text in enumerate("子丑寅卯辰巳午未申酉戌亥"):
        a = t * math.pi / 6
        put(im, fit(across(text, "mincho"), (r * 0.15, r * 0.15)), (cx + math.sin(a) * r * 0.66, cy - math.cos(a) * r * 0.66), "#E9D9A8")
    for a, n, q in ((-0.86, 0.5, 12), (1.05, 0.74, 8)):
        d.line([(cx, cy), (cx + math.sin(a) * r * n, cy - math.cos(a) * r * n)], fill=(255, 240, 200), width=q)
    d.line([(cx - math.sin(3.6) * r * 0.2, cy + math.cos(3.6) * r * 0.2), (cx + math.sin(3.6) * r * 0.86, cy - math.cos(3.6) * r * 0.86)], fill=(255, 60, 40), width=4)
    d.ellipse([cx - 12, cy - 12, cx + 12, cy + 12], fill=(255, 240, 200))
    put(im, fit(across("刻限", "mincho"), (w * 0.44, h * 0.11)), (cx, h * 0.80), "#E9D9A8")
    put(im, fit(across("時は、待たせない。", "mincho"), (w * 0.62, h * 0.035)), (cx, h * 0.90), "#FFFFFF")
    put(im, fit(across("KOKUGEN", "orbitron", space=0.2), (w * 0.42, h * 0.02)), (cx, h * 0.95), "#E9D9A8")
    return im


def ad_umbrella(w, h):
    im = gradient((w, h), "#02060F", "#0C2340", "#2A4C6E", "#0A1626")
    mask, lit = skyline(w, int(h * 0.5), 21, 0.3, 0.95, (22, 70))
    im.paste(Image.new("RGB", mask.size, (5, 12, 26)), (0, int(h * 0.36)), mask)
    im.paste(Image.new("RGB", mask.size, (130, 180, 220)), (0, int(h * 0.36)), ImageChops.multiply(lit, mask).point(lambda v: v // 2))
    d = ImageDraw.Draw(im)
    d.polygon([(0, h), (w, h), (w * 0.62, h * 0.70), (w * 0.38, h * 0.70)], fill=(8, 14, 26))
    s = int(w * 0.80)
    put(im, icon("umbrella", s), (w * 0.5, h * 0.60), gradient((s, s), "#FF6A5A", "#C80F1E"), glow=w * 0.05, glow_color="#FF2A20")
    d.polygon([(w * 0.42, h * 0.62), (w * 0.58, h * 0.62), (w * 0.63, h * 0.85), (w * 0.37, h * 0.85)], fill=(4, 6, 12))
    d.ellipse([w * 0.445, h * 0.565, w * 0.555, h * 0.63], fill=(4, 6, 12))
    rain(im, 300, "#BFD8F0", 15, 0.05, (30, 90))
    put(im, down("最後の傘", "mincho").resize((int(w * 0.20), int(h * 0.42)), Image.LANCZOS), (w * 0.84, h * 0.05), "#FFFFFF", "mt")
    put(im, fit(across("THE LAST UMBRELLA", "teko"), (w * 0.7, h * 0.05)), (w * 0.5, h * 0.915), "#FF5A4F")
    put(im, fit(across("雨は、あと百年やまない。", "mincho"), (w * 0.7, h * 0.03)), (w * 0.5, h * 0.96), "#DCE9F5")
    return im


def ad_melon(w, h):
    im = radial((w, h), "#3DFFA0", "#00351E", (0.5, 0.5), 0.62)
    d = ImageDraw.Draw(im)
    x0, x1, y0, y1 = w * 0.27, w * 0.73, h * 0.36, h * 0.78
    d.polygon([(x0, y0), (x1, y0), (x1 - w * 0.06, y1), (x0 + w * 0.06, y1)], fill=(10, 190, 90))
    glass = Image.new("L", (w, h))
    ImageDraw.Draw(glass).polygon([(x0, y0), (x1, y0), (x1 - w * 0.06, y1), (x0 + w * 0.06, y1)], fill=255)
    im.paste(gradient((w, h), "#B8FFB0", "#12D873", "#005C33"), (0, 0), glass)
    dice = random.Random(6)
    for _ in range(70):
        x, y, q = dice.uniform(x0 + w * 0.07, x1 - w * 0.07), dice.uniform(y0 + h * 0.03, y1 - h * 0.02), dice.uniform(2, 9)
        d.ellipse([x - q, y - q, x + q, y + q], outline=(230, 255, 230), width=2)
    for k, (x, y) in enumerate(((0.38, 0.46), (0.56, 0.52), (0.44, 0.60))):
        d.rounded_rectangle([w * x, h * y, w * (x + 0.13), h * (y + 0.07)], 10, outline=(235, 255, 240), width=4)
    d.ellipse([w * 0.30, h * 0.27, w * 0.70, h * 0.43], fill=(255, 250, 232))
    d.ellipse([w * 0.33, h * 0.275, w * 0.55, h * 0.35], fill=(255, 255, 255))
    d.ellipse([w * 0.555, h * 0.225, w * 0.655, h * 0.28], fill=(230, 10, 50))
    d.arc([w * 0.60, h * 0.12, w * 0.86, h * 0.33], 180, 270, fill=(120, 20, 30), width=6)
    d.line([(w * 0.40, h * 0.70), (w * 0.30, h * 0.17)], fill=(255, 90, 150), width=14)
    d.line([(x0 + w * 0.05, y0 + h * 0.04), (x0 + w * 0.09, y1 - h * 0.06)], fill=(240, 255, 245), width=10)
    put(im, stack(["ミッドナイト", "メロン"], "rocknroll", (w * 0.88, h * 0.17), 0.1), (w * 0.5, h * 0.10), "#FFFFFF", outline=w * 0.014, outline_color="#00452A")
    put(im, fit(across("夜は、緑色。", "rocknroll"), (w * 0.72, h * 0.06)), (w * 0.5, h * 0.87), "#FFE6F4")
    put(im, fit(across("Midnight Melon", "tiltneon"), (w * 0.72, h * 0.045)), (w * 0.5, h * 0.94), "#FF9EC8")
    return im


def ad_robot(w, h):
    im = Image.new("RGB", (w, h))
    rays(im, "#0E6BA8", "#1789D1", 24, (0.5, 0.45))
    d = ImageDraw.Draw(im)
    q = lambda x, y: (w * x, h * (0.17 + y * 0.52))
    box = lambda x0, y0, x1, y1, f, r=0.02: d.rounded_rectangle([*q(x0, y0), *q(x1, y1)], w * r, fill=color(f), outline=(8, 14, 30), width=int(w * 0.012))
    box(0.10, 0.02, 0.30, 0.24, "#FFD21F", 0.06), box(0.70, 0.02, 0.90, 0.24, "#FFD21F", 0.06)  # ears
    box(0.10, 0.12, 0.90, 0.82, "#C9D4DE", 0.14)
    box(0.42, 0.06, 0.58, 0.30, "#E1261C", 0.01)
    d.polygon([q(0.14, 0.34), q(0.46, 0.44), q(0.44, 0.62), q(0.18, 0.60)], fill=(26, 34, 52)), d.polygon([q(0.86, 0.34), q(0.54, 0.44), q(0.56, 0.62), q(0.82, 0.60)], fill=(26, 34, 52))
    d.polygon([q(0.23, 0.43), q(0.41, 0.49), q(0.40, 0.55), q(0.25, 0.54)], fill=(120, 255, 220)), d.polygon([q(0.77, 0.43), q(0.59, 0.49), q(0.60, 0.55), q(0.75, 0.54)], fill=(120, 255, 220))
    box(0.43, 0.56, 0.57, 0.64, "#101828", 0.03)
    box(0.28, 0.68, 0.72, 0.79, "#FFD21F", 0.02)
    for k in range(6):
        d.line([q(0.33 + k * 0.068, 0.68), q(0.33 + k * 0.068, 0.79)], fill=(8, 14, 30), width=int(w * 0.012))
    box(0.02, 0.38, 0.10, 0.60, "#E1261C", 0.01), box(0.90, 0.38, 0.98, 0.60, "#E1261C", 0.01)
    put(im, fit(across("メカタヌキ", "reggae"), (w * 0.94, h * 0.13), 1.5), (w * 0.5, h * 0.085), "#FFD21F", outline=w * 0.018, outline_color="#0A1230")
    put(im, fit(across("大戦", "reggae"), (w * 0.86, h * 0.19), 1.5), (w * 0.5, h * 0.745), "#FFFFFF", outline=w * 0.022, outline_color="#E1261C")
    d.rectangle([0, h * 0.87, w, h], fill=(10, 18, 48))
    put(im, fit(across("変形、合体、昼寝。", "dela"), (w * 0.8, h * 0.042)), (w * 0.5, h * 0.905), "#FFD21F")
    put(im, fit(across("MECHA TANUKI WARS", "bungee"), (w * 0.8, h * 0.032)), (w * 0.5, h * 0.96), "#FFFFFF")
    return im


def ad_perfume(w, h):
    im = gradient((w, h), "#1E0430", "#7A1296", "#FF5CC8", "#2A0540")
    d = ImageDraw.Draw(im)
    for x, y, size, turn in ((0.14, 0.30, 0.24, 25), (0.86, 0.34, 0.28, -160), (0.12, 0.62, 0.20, 160), (0.87, 0.66, 0.18, -20)):
        put(im, icon("bolt", int(w * size)).rotate(turn, Image.BICUBIC, expand=True), (w * x, h * y), "#FFF0FF", glow=w * 0.02, glow_color="#FF5CE1")
    bottle = Image.new("L", (int(w * 0.52), int(h * 0.46)))
    b = ImageDraw.Draw(bottle)
    bw, bh = bottle.size
    b.polygon([(bw * 0.5, bh * 0.16), (bw * 0.98, bh * 0.44), (bw * 0.80, bh * 0.98), (bw * 0.20, bh * 0.98), (bw * 0.02, bh * 0.44)], fill=255)
    b.rectangle([bw * 0.40, bh * 0.02, bw * 0.60, bh * 0.22], fill=255)
    put(im, bottle, (w * 0.5, h * 0.46), gradient(bottle.size, "#FFE3FA", "#C04BE0", "#5A0F7A", angle=60), glow=w * 0.06, glow_color="#FF9BF0")
    x, y = w * 0.24, h * 0.23
    d.polygon([(x + bw * 0.5, y + bh * 0.20), (x + bw * 0.28, y + bh * 0.46), (x + bw * 0.36, y + bh * 0.92), (x + bw * 0.5, y + bh * 0.62)], fill=(255, 235, 252))
    d.polygon([(x + bw * 0.5, y + bh * 0.20), (x + bw * 0.72, y + bh * 0.46), (x + bw * 0.5, y + bh * 0.62)], fill=(150, 40, 180))
    d.rectangle([x + bw * 0.38, y - bh * 0.0, x + bw * 0.62, y + bh * 0.12], fill=(255, 220, 140))
    put(im, fit(across("PLUM STATIC", "monoton"), (w * 0.9, h * 0.075)), (w * 0.5, h * 0.10), "#FFFFFF")
    put(im, fit(across("ふれたら、ぱちっ。", "rocknroll"), (w * 0.84, h * 0.075)), (w * 0.5, h * 0.80), "#FFFFFF", glow=w * 0.02, glow_color="#FF5CE1")
    put(im, fit(across("プラムスタティック 新しい香り", "noto"), (w * 0.7, h * 0.03)), (w * 0.5, h * 0.90), "#FFD0F6")
    return im


def ad_gate(w, h):
    im = gradient((w, h), "#05000A", "#1A0010", "#3A000A")
    d = ImageDraw.Draw(im)
    for k in range(18):  # laser fans
        a = -math.pi / 2 + (k - 8.5) * 0.13
        d.line([(w * 0.5, h * 0.60), (w * 0.5 + math.cos(a) * h, h * 0.60 + math.sin(a) * h)], fill=mix("#FF2B2B", "#FF9A2B", (k % 3) / 2), width=3)
    im = Image.blend(im, im.filter(ImageFilter.GaussianBlur(w * 0.012)), 0.5)
    for k in range(5, -1, -1):  # gates one behind the other
        s = int(w * (0.24 + 0.80 * (1 - k / 5.5) ** 1.5))
        put(im, icon("torii", s), (w * 0.5, h * 0.60 + (5 - k) * h * 0.012), mix("#FF2B2B", "#3A0008", k / 6), glow=w * 0.012, glow_color="#FF2B2B")
    f = int(w * 0.17)
    put(im, icon("fox", f), (w * 0.5, h * 0.60), "#FFFFFF", glow=w * 0.03, glow_color="#FFB070")
    put(im, stack(["稲荷", "ボルト"], "reggae", (w * 0.84, h * 0.24), 0.08), (w * 0.5, h * 0.15), "#FFFFFF", outline=w * 0.012, outline_color="#C00010", glow=w * 0.03, glow_color="#FF2B2B")
    put(im, fit(across("鳥居をくぐれば、重低音。", "noto"), (w * 0.86, h * 0.045)), (w * 0.5, h * 0.89), "#FFD0B0")
    put(im, fit(across("INARI VOLT  B2F  OPEN 23:00", "orbitron"), (w * 0.8, h * 0.028)), (w * 0.5, h * 0.945), "#FF5A4A")
    return im


WIDE_ADS = (ad_thunder, ad_moon, ad_race, ad_beast, ad_lips, ad_shoe, ad_pigeon, ad_sing)
TALL_ADS = (ad_soda, ad_coat, ad_watch, ad_umbrella, ad_melon, ad_robot, ad_perfume, ad_gate)


def make_screens():
    wide = Image.new("RGB", (PAGE, PAGE))
    for k, ad in enumerate(WIDE_ADS):
        wide.paste(ad(1600, 800).resize((PAGE // 2, PAGE // 4), Image.LANCZOS), (k % 2 * PAGE // 2, k // 2 * PAGE // 4))
    wide.save(BUILD / "T_ScreenWide.png")
    high = Image.new("RGB", (PAGE, PAGE))
    for k, ad in enumerate(TALL_ADS):
        high.paste(ad(800, 1600).resize((PAGE // 4, PAGE // 2), Image.LANCZOS), (k % 4 * PAGE // 4, k // 4 * PAGE // 2))
    high.save(BUILD / "T_ScreenTall.png")
    print("screens:", len(WIDE_ADS), "wide and", len(TALL_ADS), "tall ads")


def make_broadcast():
    """The evidence against Kurokawa Dynamics. It has to work on wide and on high screens, so everything important is in the middle."""
    w = h = 2048
    im = radial((w, h), "#26303A", "#05070A", (0.5, 0.45), 0.72)
    dice = random.Random(77)
    d = ImageDraw.Draw(im)
    for y in range(0, h, 8):
        d.line([(0, y), (w, y)], fill=(12, 16, 20), width=2)

    def paper(pw, ph, title, turn, at, body):
        sheet = Image.new("RGB", (pw, ph), (228, 224, 212))
        s = ImageDraw.Draw(sheet)
        put(sheet, icon("logo", int(pw * 0.12)), (pw * 0.12, pw * 0.11), "#15181E")
        put(sheet, fit(across("黒川ダイナミクス", "noto"), (pw * 0.40, pw * 0.05)), (pw * 0.21, pw * 0.085), "#15181E", "lm")
        put(sheet, fit(across("KUROKAWA DYNAMICS  INTERNAL", "rajdhani"), (pw * 0.40, pw * 0.03)), (pw * 0.21, pw * 0.135), "#15181E", "lm")
        put(sheet, fit(across("極秘", "mincho"), (pw * 0.14, pw * 0.08)), (pw * 0.94, pw * 0.11), "#B01018", "rm")
        s.rectangle([pw * 0.06, pw * 0.19, pw * 0.94, pw * 0.196], fill=(20, 24, 30))
        put(sheet, fit(across(title, "noto"), (pw * 0.84, pw * 0.065)), (pw * 0.06, pw * 0.255), "#15181E", "lm")
        body(sheet, s, pw, ph)
        mask = Image.new("L", (pw, ph), 255).rotate(turn, Image.BICUBIC, True)
        turned = sheet.rotate(turn, Image.BICUBIC, True)
        shade = Image.new("L", (mask.width + 80, mask.height + 80))
        shade.paste(mask, (40, 40))
        im.paste(Image.new("RGB", shade.size, (0, 0, 0)), (int(at[0] - shade.width / 2 + 14), int(at[1] - shade.height / 2 + 20)), shade.filter(ImageFilter.GaussianBlur(18)).point(lambda v: v * 3 // 4))
        im.paste(turned, (int(at[0] - turned.width / 2), int(at[1] - turned.height / 2)), mask)

    def text_lines(s, pw, y0, y1, step=0.045, black=0.25):
        y = y0
        while y < y1:
            x = pw * 0.06
            while x < pw * 0.90:
                n = pw * dice.uniform(0.05, 0.20)
                hidden = dice.random() < black
                s.rectangle([x, y, min(x + n, pw * 0.94), y + pw * (0.030 if hidden else 0.014)], fill=(10, 10, 12) if hidden else (120, 120, 116))
                x += n + pw * 0.02
            y += pw * step

    def switch_off(sheet, s, pw, ph):
        text_lines(s, pw, pw * 0.33, pw * 0.55)
        # The blackouts were planned: load curve with marked cuts
        s.rectangle([pw * 0.06, pw * 0.60, pw * 0.94, pw * 1.02], outline=(30, 34, 40), width=4)
        points = [(pw * (0.08 + 0.84 * k / 40), pw * (0.80 - 0.12 * math.sin(k * 0.35) - 0.04 * dice.random() + (0.16 if k in (13, 14, 15, 28, 29, 30) else 0))) for k in range(41)]
        s.line(points, fill=(190, 20, 28), width=8, joint="curve")
        for k in (14, 29):
            x = pw * (0.08 + 0.84 * k / 40)
            s.ellipse([x - pw * 0.06, pw * 0.86, x + pw * 0.06, pw * 0.98], outline=(190, 20, 28), width=7)
        put(sheet, fit(across("計画停電 = 計画通り", "noto"), (pw * 0.5, pw * 0.045)), (pw * 0.06, pw * 1.08), "#B01018", "lm")
        text_lines(s, pw, pw * 1.14, ph - pw * 0.06)

    def city_map(sheet, s, pw, ph):
        s.rectangle([pw * 0.06, pw * 0.32, pw * 0.94, pw * 1.10], fill=(204, 206, 200))
        for k in range(9):
            x = pw * (0.10 + 0.1 * k)
            s.line([(x, pw * 0.32), (x + pw * dice.uniform(-0.1, 0.1), pw * 1.10)], fill=(255, 255, 255), width=dice.choice((8, 12, 22)))
            y = pw * (0.38 + 0.08 * k)
            s.line([(pw * 0.06, y), (pw * 0.94, y + pw * dice.uniform(-0.06, 0.06))], fill=(255, 255, 255), width=dice.choice((8, 12, 22)))
        for x, y in ((0.30, 0.52), (0.62, 0.46), (0.48, 0.74), (0.76, 0.80), (0.24, 0.92)):
            s.ellipse([pw * (x - 0.05), pw * (y - 0.05), pw * (x + 0.05), pw * (y + 0.05)], outline=(190, 20, 28), width=9)
            s.line([(pw * (x - 0.03), pw * y), (pw * (x + 0.03), pw * y)], fill=(190, 20, 28), width=7), s.line([(pw * x, pw * (y - 0.03)), (pw * x, pw * (y + 0.03))], fill=(190, 20, 28), width=7)
        text_lines(s, pw, pw * 1.16, ph - pw * 0.06)

    def payments(sheet, s, pw, ph):
        for k in range(12):
            y = pw * (0.34 + 0.068 * k)
            s.line([(pw * 0.06, y + pw * 0.05), (pw * 0.94, y + pw * 0.05)], fill=(150, 150, 146), width=2)
            s.rectangle([pw * 0.07, y + pw * 0.012, pw * (0.07 + dice.uniform(0.18, 0.34)), y + pw * 0.036], fill=(10, 10, 12) if k % 3 == 0 else (120, 120, 116))
            put(sheet, fit(across(f"¥{dice.randrange(10, 990)},{dice.randrange(0, 1000):03},000", "rajdhani"), (pw * 0.30, pw * 0.040)), (pw * 0.93, y + pw * 0.024), "#B01018" if k in (4, 9) else "#202428", "rm")
        text_lines(s, pw, pw * 1.20, ph - pw * 0.06)

    paper(700, 1000, "支払い記録 十二月", 9, (430, 1330), payments)
    paper(700, 1000, "対象区域 天霧", -11, (1630, 1340), city_map)
    paper(800, 1140, "カゲロウ計画 停電試験", -2, (1020, 1330), switch_off)
    head = fit(across("AMAGIRI KNOWS", "bungee"), (1720, 260), 1.2)
    put(im, head, (w / 2, 330), "#FFFFFF", glow=26, glow_color="#FF1420")
    put(im, fit(across("天霧は、知っている。", "dela"), (1300, 150)), (w / 2, 580), "#FF2A30", glow=14, glow_color="#80000A")
    # The stamp, printed badly on purpose
    stamp = Image.new("L", (980, 380))
    s = ImageDraw.Draw(stamp)
    s.rounded_rectangle([12, 12, 967, 367], 30, outline=255, width=26)
    put_mask = fit(across("証拠", "dela"), (820, 280), 1.5)
    stamp.paste(put_mask, ((980 - put_mask.width) // 2, (380 - put_mask.height) // 2))
    worn = Image.fromarray((np.random.default_rng(5).random((95, 245)) * 255).astype("u1")).resize((980, 380), Image.BICUBIC).filter(ImageFilter.GaussianBlur(2)).point(lambda v: 255 if v > 74 else 60)
    stamp = ImageChops.multiply(stamp, worn).rotate(14, Image.BICUBIC, True)
    im.paste(Image.new("RGB", stamp.size, (214, 10, 22)), (int(w * 0.52 - stamp.width / 2), int(1320 - stamp.height / 2)), stamp)
    d.rectangle([0, 1890, w, 2048], fill=(200, 8, 20))
    put(im, fit(across("黒川ダイナミクスは、街の灯りを消していた。", "noto"), (1500, 80)), (w / 2, 1968), "#FFFFFF")
    mark = icon("logo", 150)
    put(im, mark, (190, 1968), "#FFFFFF")
    d.line([(120, 2030), (260, 1906)], fill=(20, 0, 0), width=16)
    im.resize((1024, 1024), Image.LANCZOS).save(BUILD / "T_Broadcast.png")
    print("broadcast")


TICKER_ROWS, TICKER_LEDS = 16, 16  # lines, and lamps per line


def make_ticker():
    """Each row is one message, 2048 lamps long and 16 high. One pixel is one lamp."""
    sheet = Image.new("L", (PAGE, TICKER_ROWS * TICKER_LEDS))
    d = ImageDraw.Draw(sheet)
    d.fontmode = "1"
    f = ImageFont.truetype(names.font("dot"), 16)
    lines = list(names.TICKERS)
    slogans = [f"{b.japanese}　{b.slogan}" for b in names.BRANDS]
    random.Random(2).shuffle(slogans)
    while len(lines) < TICKER_ROWS:
        lines.append("　★　".join(slogans.pop() for _ in range(4)))
    for row, line in enumerate(lines[:TICKER_ROWS]):
        text = line
        while f.getlength(text + "　　◆　　" + line) < PAGE:
            text += "　　◆　　" + line
        d.text(((PAGE - f.getlength(text)) / 2, row * TICKER_LEDS), text, 255, f)
    sheet.convert("RGB").save(BUILD / "T_Ticker.png")
    print("ticker:", TICKER_ROWS, "lines")


# ---- Pages with many small pictures ----

class Pages:
    """Packs pictures into square pages, row by row, the high ones first."""

    def __init__(self):
        self.items = []

    def add(self, name, image):
        self.items.append((name, image))

    def save(self):
        places, pages, page, x, y, row = {}, [], None, 0, 0, 0
        for name, image in sorted(self.items, key=lambda i: (-i[1].height, -i[1].width, i[0])):
            w, h = image.width + GAP * 2, image.height + GAP * 2
            if page is not None and x + w > PAGE:
                x, y, row = 0, y + row, 0
            if page is None or y + h > PAGE:
                page = Image.new("RGB", (PAGE, PAGE), (8, 8, 10))
                pages.append(page)
                x = y = row = 0
            # The edge runs on into the gap
            page.paste(image.resize((w, h), Image.NEAREST), (x, y))
            page.paste(image, (x + GAP, y + GAP))
            linear = (np.asarray(image.resize((32, 32)), "f4") / 255) ** 2.2
            places[name] = {"page": len(pages) - 1, "uv": [(x + GAP) / PAGE, (y + GAP) / PAGE, (x + GAP + image.width) / PAGE, (y + GAP + image.height) / PAGE],
                            "size": [image.width, image.height], "color": [round(float(v), 4) for v in linear.reshape(-1, 3).mean(0)],
                            "peak": round(float(np.percentile(linear.max(-1), 90)), 4)}
            x, row = x + w, max(row, h)
        for old in BUILD.glob("T_Sign?.png"):
            old.unlink()
        for k, page in enumerate(pages):
            page.save(BUILD / f"T_Sign{chr(65 + k)}.png")
        (BUILD / "art.json").write_text(json.dumps(places, ensure_ascii=False, indent=0))
        print("signs:", len(places), "pictures on", len(pages), "pages, last one filled to", y + row)


WINDOW_WORDS = {"居酒屋": ("#B01810", "#FFF0D0", "mincho"), "歯科": ("#F2F6FA", "#0A6FB8", "noto"), "英会話": ("#F2F6FA", "#D8001B", "noto"), "占い": ("#3A1060", "#FFD84A", "mincho"), "麻雀": ("#0C5A34", "#FFFFFF", "dela"),
                "質": ("#FFFFFF", "#C80A14", "dela"), "整体": ("#E9F6EC", "#167A4A", "maru"), "塾": ("#FFE94D", "#D8001B", "dela"), "カラオケ": ("#E8207F", "#FFFFFF", "dela"), "買取": ("#FFE100", "#D6001C", "dela"),
                "美容室": ("#F6ECF4", "#5B2F80", "mincho"), "まんが": ("#F05A1A", "#FFFFFF", "potta"), "囲碁": ("#EFE3C6", "#1A1A1A", "mincho"), "ヨガ": ("#CFE8E4", "#1D5A66", "maru"), "空室": ("#10203A", "#FFF1A6", "noto"),
                "探偵": ("#101010", "#FFD21F", "dela"), "ローン": ("#0E8A4A", "#FFFFFF", "dela"), "鍼灸": ("#FFFFFF", "#12806A", "noto")}
TALL_WORDS = (("居酒屋", "#B3160F", "#FFFFFF", "mincho"), ("ラーメン", "#FFD000", "#B3100A", "potta"), ("カラオケ", "#E0127A", "#FFFFFF", "dela"), ("やきとり", "#16100C", "#FF6A2B", "potta"), ("ホテル", "#0C1E3E", "#F3D9A0", "mincho"),
              ("薬", "#FFFFFF", "#D6001C", "dela"), ("質", "#C80A14", "#FFFFFF", "dela"), ("駐車場", "#0B57C4", "#FFFFFF", "noto"), ("歯科", "#EAF4FA", "#0A7EC2", "noto"), ("麻雀", "#0C5A34", "#FFF6C8", "dela"),
              ("サウナ", "#0A3C8C", "#FFFFFF", "maru"), ("喫茶", "#2A1A10", "#F0C58A", "mincho"), ("寿司", "#0E1E33", "#FFFFFF", "mincho"), ("スナック", "#4A0F6A", "#FFB8F0", "yusei"), ("ゲーム", "#2417A8", "#5CF2FF", "dot"),
              ("古着", "#101010", "#FFE94D", "rampart"), ("生ビール", "#FFC21A", "#40120A", "potta"), ("二十四時間", "#D8001B", "#FFFFFF", "noto"), ("飲み放題", "#0F6B3C", "#FFF34D", "dela"), ("まんが喫茶", "#FF7A00", "#FFFFFF", "rocknroll"))
LANTERNS = (("居酒屋", "#D81E14", "#FFF6E0"), ("ラーメン", "#E0261A", "#FFE9B0"), ("やきとり", "#F2E2C2", "#1A0E08"), ("おでん", "#F2E2C2", "#B01810"), ("祭", "#E02A1C", "#FFFFFF"), ("酒", "#F6EAD0", "#101010"), ("寿司", "#1C3F8C", "#FFFFFF"), ("天霧", "#F0D8B0", "#B01810"))
HOUSES = ("第三霧見ビル", "天霧会館", "北口レジャービル", "ランタンビル", "雨宿りプラザ", "月ノ台ビル", "ミスト天霧", "天霧駅前ビル", "第二会館", "ネオンハイツ", "霧通りビル", "カワセミビル")
BOARDS = ("kasadoko", "hyakuya", "currykazan", "denkikujira", "amagiribank", "kyoryudenki", "matcharobot", "yobiko", "nekonotecha", "hotelamagiri", "drugcomet", "singfog")


def board(brand, w, h, k):
    """A printed billboard for the roofs: one idea, readable from far away"""
    W, H = w * 2, h * 2
    ground, letters = grounds(brand)
    im = Image.new("RGB", (W, H), ground)
    d = ImageDraw.Draw(im)
    if k % 4 == 0:
        rays(im, ground, mix(ground, (255, 255, 255), 0.14), 30, (0.18, 0.5))
    elif k % 4 == 1:
        d.polygon([(W * 0.58, 0), (W, 0), (W, H), (W * 0.42, H)], fill=mix(ground, (0, 0, 0), 0.3))
    elif k % 4 == 2:
        dots(im, mix(ground, letters, 0.3), H * 0.07, 0.5, (0.0, 1.0))
    else:
        im = gradient((W, H), mix(ground, (0, 0, 0), 0.35), ground, mix(ground, (255, 255, 255), 0.15), angle=0)
        d = ImageDraw.Draw(im)
    size = int(H * 0.86)
    left = k % 2 == 0
    put(im, icon(icon_of(brand), size), (W * (0.19 if left else 0.81), H * 0.5), letters)
    x = W * (0.66 if left else 0.34)
    put(im, stack(names.lines(brand.japanese), brand.font, (W * 0.60, H * 0.60), 0.08), (x, H * 0.38), letters)
    put(im, fit(across(brand.slogan, "noto"), (W * 0.58, H * 0.12)), (x, H * 0.80), letters)
    put(im, fit(across(brand.latin.upper(), brand.latin_font), (W * 0.4, H * 0.06)), (x, H * 0.92), letters)
    return im.resize((w, h), Image.LANCZOS)


def place_signs():
    """Signs that exist only once"""
    w, h = 1520, 304
    im = gradient((w, h), "#F6F8F6", "#DDE4E2")
    d = ImageDraw.Draw(im)
    d.rectangle([0, h * 0.80, w, h], fill=color("#0E8A5F")), d.rectangle([w * 0.44, h * 0.80, w * 0.56, h], fill=color("#0A3C2C"))
    put(im, fit(across("天霧駅", "noto", space=0.12), (w * 0.46, h * 0.56)), (w * 0.33, h * 0.41), "#101820")
    put(im, fit(across("Amagiri Station", "rajdhani"), (w * 0.30, h * 0.26)), (w * 0.76, h * 0.42), "#101820")
    put(im, icon("moon", int(h * 0.5)), (w * 0.055, h * 0.41), "#0E8A5F")
    yield "once/station", im.resize((760, 152), Image.LANCZOS)
    w, h = 1520, 304
    im = Image.new("RGB", (w, h), (6, 7, 10))
    put(im, icon("logo", int(h * 0.86)), (h * 0.56, h * 0.5), "#FF3A2C")
    put(im, fit(across("黒川ダイナミクス", "noto"), (w * 0.72, h * 0.46), 1.3), (h * 1.08, h * 0.37), "#FFFFFF", "lm")
    put(im, fit(across("KUROKAWA DYNAMICS", "orbitron", space=0.06), (w * 0.72, h * 0.18), 1.3), (h * 1.08, h * 0.80), "#FF3A2C", "lm")
    yield "once/kurokawa", im.resize((760, 152), Image.LANCZOS)
    s = 600
    im = Image.new("RGB", (s, s), (6, 7, 10))
    put(im, icon("logo", int(s * 0.90)), (s / 2, s / 2), "#FF3A2C", glow=s * 0.02)
    yield "once/logo", im.resize((300, 300), Image.LANCZOS)
    w, h = 2020, 404
    im = gradient((w, h), "#1B0F5C", "#0A0730")
    put(im, fit(across("霧通り商店街", "noto", space=0.05), (w * 0.72, h * 0.62), 1.2), (w * 0.59, h * 0.41), "#FFC928")
    put(im, icon("fox", int(h * 0.80)), (w * 0.12, h * 0.49), "#FF7A2B")
    put(im, fit(across("KIRI-DORI   AMAGIRI   SINCE 1957", "rajdhani"), (w * 0.66, h * 0.13)), (w * 0.59, h * 0.85), "#5CE6FF")
    frame(im, "#FF4FB0", 9, 12, 24)
    yield "once/street", im.resize((1010, 202), Image.LANCZOS)


def make_signs():
    pages = Pages()
    dice = random.Random(11)
    for n, b in enumerate(names.BRANDS):
        pages.add(f"cell/{b.id}", cell(b, (0, 1, 2, 3, 4)[n % 5] if b.kind not in ("finance", "dentist") else 0, 196))
    streets = [b for b in names.BRANDS if b.kind not in ("drink", "watch", "movie", "game", "parking")]
    for b in dice.sample(streets, 66):
        words = [t for t in names.WORDS[b.kind] if len(t) < 9 and t.isalnum()]
        pages.add(f"tall/{b.id}", tall(b, 148, 584, dice.choice(words) if words else None))
    for word, ground, letters, font in TALL_WORDS:
        pages.add(f"word/{word}", word_tall(word, ground, letters, font, 120, 120 * max(2, min(5, len(word) + 1)) if len(word) > 1 else 160))
    for b in dice.sample(names.BRANDS, 88):
        pages.add(f"panel/{b.id}", panel(b, 504, 160))
    for b in dice.sample(names.BRANDS, 40):
        pages.add(f"disc/{b.id}", disc(b, 152))
    for word, (ground, letters, font) in WINDOW_WORDS.items():
        for char in word:
            if f"window/{word}/{char}" not in dict(pages.items):
                pages.add(f"window/{word}/{char}", letter(char, ground, letters, font, 88))
    for k, (text, ground, letters) in enumerate(LANTERNS):
        pages.add(f"lantern/{k}", lantern(text, ground, letters, 300, 150))
    for k, text in enumerate(HOUSES):
        pages.add(f"house/{k}", house_name(text, k, 196, 52))
    for key, image in place_signs():
        pages.add(key, image)
    for k, key in enumerate(BOARDS):
        pages.add(f"board/{key}", board(names.BY_ID[key], 1010, 404, k))
    pages.save()


def main():
    BUILD.mkdir(parents=True, exist_ok=True)
    wanted = sys.argv[1:] or ["signs", "screens", "broadcast", "ticker"]
    for part in wanted:
        {"signs": make_signs, "screens": make_screens, "broadcast": make_broadcast, "ticker": make_ticker}[part]()


if __name__ == "__main__":
    main()
