"""Draws the pictures of the shops: goods, prints (posters, menus, screens, cloth curtains, shutters) and the shop names.

Everything is invented. Fonts are from neon-assets/fonts (all OFL). The same seed always gives the same pictures.
Rebuild (about a minute), then run shops.py and Tools/unreal/shops.py:
    neon-assets/tools/venv/bin/python Tools/city/shop_art.py
Writes to neon-assets/build/shops:
    goods.png   products, 2K, drawn as they stand on a shelf
    prints.png  posters, menus, screens, noren, shutters, machines, 2K
    names.png   shop names as distance fields, 2K, half of them in red and half in green: 0.5 is the edge of a letter, so they stay sharp.
                At the bottom of the green half: lines of running text for LED signs
    cells.json  where everything is, in pixels: {"goods": {kind: [[left, top, right, bottom], ...]}, "prints": {...},
                "names": {key: [...]} with 2048 added to left and right in the green half, "tickers": [[top, bottom], ...]}
"""
import colorsys
import json
import math
import random
from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont
from scipy.ndimage import distance_transform_edt

import names

ASSETS = Path.home() / "UnrealProjects/neon-assets"
OUT = ASSETS / "build/shops"
SIZE = 2048
FINE = 3  # pictures are drawn this much larger and then shrunk

FONTS = {
    "black": ("notosansjp_NotoSansJP[wght].ttf", 900), "bold": ("notosansjp_NotoSansJP[wght].ttf", 700), "plain": ("notosansjp_NotoSansJP[wght].ttf", 500),
    "poster": ("delagothicone_DelaGothicOne-Regular.ttf", 0), "pixel": ("dotgothic16_DotGothic16-Regular.ttf", 0), "brush": ("pottaone_PottaOne-Regular.ttf", 0),
    "wild": ("reggaeone_ReggaeOne-Regular.ttf", 0), "rock": ("rocknrollone_RocknRollOne-Regular.ttf", 0), "solid": ("rampartone_RampartOne-Regular.ttf", 0),
    "serif": ("shipporimincho_ShipporiMincho-ExtraBold.ttf", 0), "marker": ("yuseimagic_YuseiMagic-Regular.ttf", 0), "round": ("zenmarugothic_ZenMaruGothic-Black.ttf", 0),
    "wide": ("bungee_Bungee-Regular.ttf", 0), "lines": ("monoton_Monoton-Regular.ttf", 0), "space": ("orbitron_Orbitron[wght].ttf", 800),
    "tight": ("teko_Teko[wght].ttf", 600), "narrow": ("rajdhani_Rajdhani-Bold.ttf", 0), "neon": ("tiltneon_TiltNeon[XROT,YROT].ttf", 0),
}
SIGN_KINDS = ("konbini", "ramen", "izakaya", "arcade", "karaoke", "fashion", "sneakers", "drugstore", "electronics", "records", "cafe", "flowers", "hotel",
              "bar", "parking", "laundry", "sushi", "curry", "beauty", "books", "cosmetics", "telecom", "finance", "club", "watch")
LATIN = {"wide", "lines", "space", "tight", "narrow", "neon"}

DRINKS = ["霧ノ水", "ソラチャ", "ヨル麦茶", "ユズポップ", "ハレソーダ", "もや茶", "雷獣", "夜更珈琲", "桃ノ露", "ラムネ星", "しろぶどう", "天霧茶", "翠ノ茶", "月みかん", "しゅわ梅", "雨あがり"]
SNACKS = ["カリボシ", "ポテ丸", "えびパリ丸", "のりサクッ", "チーズ雷", "わさび星", "コーン大王", "唐辛子隊", "まめゴロ", "しおバタ", "うす焼き", "ばくだん", "激辛丸", "もちチ", "イカ天丸", "黒ごま君"]
NOODLES = ["霧麺", "大盛", "味噌", "豚骨", "塩", "辛口", "海鮮", "カレー", "きつね", "担々", "にんにく", "ゆず塩"]
REMEDIES = ["カゼノン", "イタミナ", "メグスリ", "ハダミズ", "ビタC", "ネムリス", "コシラク", "セキトメ", "うるり", "シロハダ", "ヒヤリ", "ノドスキ", "鼻スー", "胃ラック", "フットサラ", "毛髪力"]
MAGAZINES = ["NIGHT TIDE", "ヨルマチ", "霧と街", "MODE AM", "週刊アマギリ", "GEARS", "麺道", "SOUND+", "くるま夜話", "猫と暮らす", "PIXELS", "旅路", "FUWARI", "夜食帖", "DRIFTER", "占い月報"]
SPIRITS = ["天霧", "夜桜", "雨音", "月光", "山笑", "雷鳴", "白鷺", "老松", "海鳴", "狐火", "初霧", "紅蓮"]


def rgb(h, s, v):
    return tuple(int(255 * c) for c in colorsys.hsv_to_rgb(h % 1, s, v))


def mix(a, b, t):
    return tuple(int(x * (1 - t) + y * t) for x, y in zip(a, b))


@lru_cache(None)
def font(name, size):
    file, weight = FONTS[name]
    made = ImageFont.truetype(str(ASSETS / "fonts" / file), size)
    if weight:
        made.set_variation_by_axes([weight])
    return made


def write(d, box, words, name, fill, edge=None, thick=0, upright=False, side="m"):
    """Text as large as it fits into the box. upright: characters below each other. side: l, m or r."""
    left, top, right, bottom = box
    w, h = right - left, bottom - top
    if w < 4 or h < 4:
        return
    if name in LATIN and not words.isascii():
        name = "black"
    if upright:
        n = len(words)
        size = int(min(w, h / n) * 0.98)
        f = font(name, max(size, 6))
        step = h / n
        for i, c in enumerate(words):
            # The long vowel mark and brackets lie on their side in upright text
            if c in "ー〜-()「」":
                piece = Image.new("L", (size * 2, size * 2))
                ImageDraw.Draw(piece).text((size, size), c, font=f, fill=255, anchor="mm")
                piece = piece.transpose(Image.Transpose.ROTATE_270)
                d.bitmap((int((left + right) / 2 - size), int(top + step * (i + 0.5) - size)), piece, fill=fill)
            else:
                d.text(((left + right) / 2, top + step * (i + 0.5)), c, font=f, fill=fill, anchor="mm", stroke_width=thick, stroke_fill=edge)
        return
    size = max(int(h), 6)
    a = font(name, size).getbbox(words, stroke_width=thick)
    size = max(6, int(size * min(w / max(a[2] - a[0], 1), h / max(a[3] - a[1], 1), 1.6)))
    f = font(name, size)
    a = f.getbbox(words, stroke_width=thick)
    x = {"l": left - a[0], "m": (left + right - a[0] - a[2]) / 2, "r": right - a[2]}[side]
    d.text((x, (top + bottom - a[1] - a[3]) / 2), words, font=f, fill=fill, stroke_width=thick, stroke_fill=edge)


def small_print(d, box, r, color, rows, name="plain"):
    """Rows of tiny words, as on the back of every package."""
    left, top, right, bottom = box
    h = (bottom - top) / rows
    words = "内容量賞味期限保存方法要冷蔵天霧食品製造販売税込原材料名小麦粉砂糖食塩香料"
    for i in range(rows):
        n = r.randint(6, 14)
        start = r.randrange(len(words) - n)
        write(d, (left, top + i * h + h * 0.12, left + (right - left) * r.uniform(0.6, 1), top + (i + 1) * h - h * 0.12), words[start:start + n], name, color, side="l")


def canvas(w, h, color=(0, 0, 0)):
    made = Image.new("RGB", (w * FINE, h * FINE), color)
    return made, ImageDraw.Draw(made)


def shade(picture, colors, across=False):
    """Fills the picture with a smooth run of colors."""
    w, h = picture.size
    n = w if across else h
    t = np.linspace(0, len(colors) - 1, n)
    i = np.clip(t.astype(int), 0, len(colors) - 2)
    c = np.asarray(colors, "f4")
    line = c[i] * (1 - (t - i))[:, None] + c[i + 1] * (t - i)[:, None]
    line = np.broadcast_to(line[None, :, :] if across else line[:, None, :], (h, w, 3))
    picture.paste(Image.fromarray(line.astype("u1").copy()))


def round_off(picture, strength=0.55):
    """Darkens the left and right edges and adds a highlight, as on a can or a bottle."""
    w, h = picture.size
    x = np.linspace(-1, 1, w)
    light = 1 - strength * abs(x) ** 2.5
    glare = 0.45 * np.exp(-((x + 0.45) / 0.09) ** 2) + 0.2 * np.exp(-((x - 0.62) / 0.05) ** 2)
    a = np.asarray(picture, "f4")
    a = a * light[None, :, None] + 255 * glare[None, :, None]
    return Image.fromarray(np.clip(a, 0, 255).astype("u1"))


def burst(d, center, r1, r2, points, color, turn=0.0):
    d.polygon([(center[0] + math.cos(turn + math.pi * i / points) * (r1 if i % 2 else r2), center[1] + math.sin(turn + math.pi * i / points) * (r1 if i % 2 else r2)) for i in range(points * 2)], fill=color)


class Sheet:
    """Packs pictures into rows of one texture and remembers where they are."""

    def __init__(self):
        self.image = Image.new("RGB", (SIZE, SIZE), (20, 20, 22))
        self.x = self.y = self.row = 0
        self.cells = {}

    def put(self, kind, picture, shrink=True):
        if shrink:
            picture = picture.resize((picture.width // FINE, picture.height // FINE), Image.Resampling.LANCZOS)
        w, h = picture.size
        if self.x + w > SIZE:
            self.new_row()
        if self.y + h > SIZE:
            raise RuntimeError(f"No room for {kind}: row at {self.y} needs {h}")
        self.image.paste(picture, (self.x, self.y))
        self.cells.setdefault(kind, []).append([self.x, self.y, self.x + w, self.y + h])
        self.x += w
        self.row = max(self.row, h)

    def new_row(self):
        self.x, self.y, self.row = 0, self.y + self.row, 0


# ---- Food, used on menus, posters and packages ----

def dish(kind, r, size):
    """A picture of a dish from above at an angle, with a clear background. size in final pixels."""
    n = size * FINE
    im = Image.new("RGBA", (n, n))
    d = ImageDraw.Draw(im)

    def oval(x, y, w, h, color, line=None, width=0):
        d.ellipse(((x - w) * n, (y - h) * n, (x + w) * n, (y + h) * n), fill=color, outline=line, width=int(width * n))

    if kind in ("ramen", "curry", "donburi", "soup"):
        rim = r.choice([(190, 30, 25), (30, 30, 34), (235, 230, 220), (30, 60, 130), (150, 80, 30)])
        oval(0.5, 0.66, 0.36, 0.26, mix(rim, (0, 0, 0), 0.45))
        d.rectangle((0.14 * n, 0.5 * n, 0.86 * n, 0.62 * n), fill=mix(rim, (0, 0, 0), 0.25))
        oval(0.5, 0.5, 0.42, 0.27, rim)
        oval(0.5, 0.49, 0.38, 0.235, mix(rim, (255, 255, 255), 0.35))
        if kind == "ramen":
            soup = r.choice([(215, 150, 70), (235, 205, 160), (190, 70, 25), (170, 95, 40)])
            oval(0.5, 0.49, 0.355, 0.215, soup)
            for _ in range(46):
                x, y, w = r.uniform(0.25, 0.75), r.uniform(0.36, 0.6), r.uniform(0.05, 0.16)
                if ((x - 0.5) / 0.3) ** 2 + ((y - 0.49) / 0.17) ** 2 < 1:
                    s = r.uniform(0, 360)
                    d.arc(((x - w) * n, (y - w * 0.6) * n, (x + w) * n, (y + w * 0.6) * n), s, s + r.uniform(50, 120), fill=mix((250, 220, 140), (225, 180, 90), r.random()), width=max(2, int(n * 0.012)))
            for x in (0.36, 0.47):
                oval(x, 0.42, 0.095, 0.06, (150, 85, 60))
                oval(x, 0.415, 0.08, 0.05, (205, 140, 110))
                oval(x + 0.01, 0.415, 0.045, 0.022, (240, 205, 185))
            oval(0.63, 0.54, 0.085, 0.06, (250, 248, 240))
            oval(0.63, 0.535, 0.045, 0.034, (245, 150, 25))
            d.polygon([(0.66 * n, 0.2 * n), (0.82 * n, 0.26 * n), (0.78 * n, 0.47 * n), (0.62 * n, 0.43 * n)], fill=(18, 34, 24))
        elif kind == "curry":
            oval(0.42, 0.47, 0.23, 0.17, (250, 246, 236))
            d.pieslice((0.18 * n, 0.27 * n, 0.86 * n, 0.71 * n), -60, 110, fill=(140, 75, 20))
            for _ in range(9):
                oval(r.uniform(0.55, 0.78), r.uniform(0.4, 0.6), 0.032, 0.024, r.choice([(230, 120, 30), (200, 160, 80), (95, 45, 15)]))
        elif kind == "donburi":
            oval(0.5, 0.48, 0.34, 0.2, (245, 240, 228))
            for _ in range(26):
                x, y = r.gauss(0.5, 0.12), r.gauss(0.46, 0.07)
                oval(x, y, 0.075, 0.035, mix((120, 65, 35), (185, 115, 70), r.random()))
            oval(0.5, 0.42, 0.06, 0.045, (250, 175, 30))
        else:
            oval(0.5, 0.49, 0.34, 0.2, (225, 90, 40))
            for _ in range(14):
                oval(r.uniform(0.28, 0.72), r.uniform(0.38, 0.6), 0.04, 0.028, r.choice([(250, 250, 240), (240, 190, 160), (90, 150, 60)]))
        for _ in range(26):
            oval(r.gauss(0.5, 0.08), r.gauss(0.5, 0.045), 0.012, 0.009, r.choice([(70, 160, 60), (130, 200, 90), (40, 120, 50)]))
    elif kind in ("sushi", "gyoza", "skewer", "tempura"):
        d.rounded_rectangle((0.06 * n, 0.36 * n, 0.94 * n, 0.76 * n), int(0.05 * n), fill=(28, 26, 28))
        d.rounded_rectangle((0.09 * n, 0.38 * n, 0.91 * n, 0.71 * n), int(0.04 * n), fill=(52, 46, 44) if kind != "gyoza" else (236, 232, 224))
        for i in range(5):
            x = 0.2 + i * 0.15
            if kind == "sushi":
                oval(x, 0.58, 0.062, 0.085, (250, 248, 242))
                oval(x, 0.53, 0.068, 0.085, r.choice([(235, 95, 60), (200, 40, 50), (250, 160, 130), (250, 235, 220), (245, 200, 60)]))
                oval(x - 0.02, 0.5, 0.012, 0.05, (255, 225, 210))
            elif kind == "gyoza":
                oval(x, 0.55, 0.07, 0.12, (235, 205, 150))
                oval(x + 0.012, 0.53, 0.05, 0.095, (205, 135, 60))
                d.arc(((x - 0.07) * n, 0.43 * n, (x + 0.05) * n, 0.67 * n), 120, 240, fill=(250, 232, 195), width=int(0.015 * n))
            elif kind == "skewer":
                d.line((x * n, 0.4 * n, x * n, 0.86 * n), fill=(215, 180, 120), width=int(0.014 * n))
                for k in range(3):
                    oval(x, 0.45 + k * 0.1, 0.055, 0.045, mix((110, 50, 20), (190, 105, 45), r.random()))
                    oval(x - 0.015, 0.435 + k * 0.1, 0.02, 0.012, (240, 170, 100))
            else:
                oval(x, 0.54, 0.055, 0.14, mix((240, 190, 90), (225, 160, 60), r.random()))
                oval(x, 0.45, 0.028, 0.05, (255, 225, 150))
        oval(0.85, 0.62, 0.04, 0.04, (110, 170, 70))
    elif kind in ("beer", "drink", "coffee"):
        body = {"beer": (245, 175, 35), "drink": r.choice([(255, 90, 130), (90, 210, 190), (160, 110, 240), (255, 170, 60)]), "coffee": (95, 50, 28)}[kind]
        if kind == "coffee":
            oval(0.5, 0.74, 0.38, 0.12, (225, 225, 230))
            d.rounded_rectangle((0.26 * n, 0.4 * n, 0.74 * n, 0.76 * n), int(0.14 * n), fill=(245, 245, 248))
            d.arc((0.66 * n, 0.46 * n, 0.9 * n, 0.68 * n), -90, 100, fill=(245, 245, 248), width=int(0.04 * n))
            oval(0.5, 0.42, 0.24, 0.085, (225, 225, 230))
            oval(0.5, 0.42, 0.21, 0.07, body)
            oval(0.5, 0.42, 0.1, 0.035, (225, 190, 150))
        else:
            d.polygon([(0.28 * n, 0.2 * n), (0.72 * n, 0.2 * n), (0.68 * n, 0.92 * n), (0.32 * n, 0.92 * n)], fill=body)
            d.polygon([(0.33 * n, 0.24 * n), (0.4 * n, 0.24 * n), (0.41 * n, 0.88 * n), (0.36 * n, 0.88 * n)], fill=mix(body, (255, 255, 255), 0.5))
            if kind == "beer":
                d.arc((0.62 * n, 0.32 * n, 0.92 * n, 0.72 * n), -90, 90, fill=(255, 225, 150), width=int(0.05 * n))
                for _ in range(20):
                    oval(r.uniform(0.3, 0.7), r.uniform(0.13, 0.27), 0.07, 0.05, (255, 252, 240))
            else:
                for _ in range(9):
                    x, y = r.uniform(0.34, 0.62), r.uniform(0.25, 0.7)
                    d.rectangle((x * n, y * n, (x + 0.07) * n, (y + 0.07) * n), fill=mix(body, (255, 255, 255), 0.35))
                d.line((0.55 * n, 0.04 * n, 0.5 * n, 0.8 * n), fill=(255, 255, 255), width=int(0.03 * n))
    elif kind == "burger":
        d.pieslice((0.14 * n, 0.16 * n, 0.86 * n, 0.8 * n), 180, 360, fill=(215, 140, 60))
        for _ in range(16):
            oval(r.uniform(0.28, 0.72), r.uniform(0.24, 0.42), 0.014, 0.009, (250, 230, 180))
        d.rounded_rectangle((0.12 * n, 0.47 * n, 0.88 * n, 0.53 * n), int(0.03 * n), fill=(90, 175, 60))
        d.rectangle((0.16 * n, 0.52 * n, 0.84 * n, 0.56 * n), fill=(250, 190, 40))
        d.rounded_rectangle((0.14 * n, 0.55 * n, 0.86 * n, 0.67 * n), int(0.04 * n), fill=(90, 45, 25))
        d.rounded_rectangle((0.15 * n, 0.67 * n, 0.85 * n, 0.82 * n), int(0.06 * n), fill=(220, 150, 70))
    elif kind == "crepe":
        d.polygon([(0.22 * n, 0.32 * n), (0.78 * n, 0.32 * n), (0.52 * n, 0.98 * n)], fill=(240, 200, 130))
        d.polygon([(0.5 * n, 0.32 * n), (0.78 * n, 0.32 * n), (0.52 * n, 0.98 * n)], fill=(222, 170, 95))
        for _ in range(26):
            oval(r.uniform(0.26, 0.74), r.uniform(0.14, 0.34), 0.085, 0.07, r.choice([(255, 250, 245), (255, 235, 238), (252, 244, 232)]))
        for _ in range(5):
            oval(r.uniform(0.3, 0.7), r.uniform(0.12, 0.3), 0.055, 0.055, r.choice([(225, 30, 50), (90, 45, 25), (245, 190, 40)]))
    else:  # cake
        oval(0.5, 0.78, 0.4, 0.12, (235, 235, 240))
        side = r.choice([(255, 225, 230), (110, 60, 35), (250, 240, 210), (190, 215, 130)])
        d.polygon([(0.2 * n, 0.4 * n), (0.72 * n, 0.32 * n), (0.72 * n, 0.68 * n), (0.2 * n, 0.76 * n)], fill=side)
        d.polygon([(0.2 * n, 0.55 * n), (0.72 * n, 0.47 * n), (0.72 * n, 0.52 * n), (0.2 * n, 0.6 * n)], fill=(255, 250, 240))
        d.polygon([(0.2 * n, 0.4 * n), (0.72 * n, 0.32 * n), (0.86 * n, 0.42 * n)], fill=mix(side, (255, 255, 255), 0.4))
        oval(0.6, 0.3, 0.07, 0.075, (225, 30, 50))
    return im


FOODS = ["ramen", "curry", "donburi", "sushi", "gyoza", "skewer", "tempura", "beer", "burger", "crepe", "cake", "coffee", "drink", "soup"]


# ---- Goods ----

def bottle(r, i):
    im, d = canvas(80, 224)
    w, h = im.size
    hue = r.random()
    liquid = r.choice([rgb(hue, 0.65, 0.75), (120, 85, 30), (70, 110, 45), (190, 205, 215), (60, 30, 18), rgb(hue, 0.8, 0.9)])
    shade(im, [mix(liquid, (255, 255, 255), 0.25), liquid, mix(liquid, (0, 0, 0), 0.25)])
    cap = r.choice([(240, 240, 240), rgb(hue + 0.5, 0.8, 0.8), (30, 30, 34), (210, 30, 30)])
    d.rectangle((0, 0, w, h * 0.075), fill=cap)
    for x in range(0, w, 12):
        d.line((x, 0, x, h * 0.075), fill=mix(cap, (0, 0, 0), 0.25), width=3)
    d.rectangle((0, h * 0.075, w, h * 0.095), fill=mix(cap, (0, 0, 0), 0.4))
    label = r.choice([rgb(hue, 0.85, 0.85), rgb(hue + 0.08, 0.9, 0.5), (245, 245, 240), rgb(hue + 0.55, 0.8, 0.7), (25, 25, 32)])
    ink = (250, 250, 245) if sum(label) < 400 else r.choice([(30, 30, 40), rgb(hue + 0.5, 0.9, 0.5), (190, 25, 35)])
    top, low = h * r.uniform(0.33, 0.42), h * r.uniform(0.8, 0.9)
    d.rectangle((0, top, w, low), fill=label)
    stripe = rgb(hue + r.choice([0.33, 0.5, 0.12]), 0.85, 0.95)
    d.rectangle((0, top, w, top + h * 0.018), fill=stripe)
    d.rectangle((0, low - h * 0.05, w, low), fill=stripe)
    d.ellipse((w * 0.12, top + h * 0.05, w * 0.88, top + h * 0.05 + w * 0.76), fill=mix(label, stripe, 0.35))
    write(d, (w * 0.2, top + h * 0.035, w * 0.8, low - h * 0.065), DRINKS[i % len(DRINKS)], r.choice(["black", "brush", "serif", "round", "rock"]), ink, upright=True)
    return round_off(im)


def can(r, i):
    im, d = canvas(72, 112)
    w, h = im.size
    hue = r.random()
    base = r.choice([rgb(hue, 0.9, 0.8), (205, 208, 214), (24, 24, 30), (240, 238, 230), rgb(hue, 0.75, 0.45), (200, 160, 60)])
    accent = rgb(hue + r.choice([0.45, 0.55, 0.16]), 0.95, 0.95)
    im.paste(base, (0, 0, w, h))
    style = i % 4
    if style == 0:
        d.polygon([(0, h * 0.7), (w, h * 0.3), (w, h * 0.55), (0, h * 0.95)], fill=accent)
    elif style == 1:
        d.ellipse((w * 0.08, h * 0.2, w * 0.92, h * 0.74), fill=accent)
    elif style == 2:
        burst(d, (w * 0.5, h * 0.48), w * 0.28, w * 0.52, 10, accent)
    else:
        for k in range(5):
            d.rectangle((0, h * (0.6 + k * 0.07), w, h * (0.63 + k * 0.07)), fill=accent)
    ink = (250, 250, 250) if sum(base) < 380 else (20, 22, 40)
    if i % 3 == 0:
        write(d, (w * 0.12, h * 0.32, w * 0.88, h * 0.6), r.choice(["MOYA", "RAIJU", "KUMO", "HARE", "9%", "YORU", "ZAZA"]), "wide", ink, edge=base, thick=6)
    else:
        write(d, (w * 0.28, h * 0.14, w * 0.72, h * 0.84), DRINKS[(i * 5 + 3) % len(DRINKS)], r.choice(["black", "brush", "poster"]), ink, edge=base, thick=5, upright=True)
    d.rectangle((0, 0, w, h * 0.05), fill=(190, 192, 198))
    d.rectangle((0, h * 0.95, w, h), fill=(160, 162, 168))
    return round_off(im)


def bag(r, i):
    im, d = canvas(120, 160)
    w, h = im.size
    hue = i / 17 + r.uniform(-0.03, 0.03)
    base = rgb(hue, r.uniform(0.75, 0.95), r.uniform(0.75, 0.95))
    shade(im, [mix(base, (255, 255, 255), 0.25), base, mix(base, (0, 0, 0), 0.3)])
    light = rgb(hue + 0.5, 0.25, 1)
    burst(d, (w * 0.5, h * 0.62), w * 0.33, w * 0.5, 14, rgb(hue + r.choice([0.12, 0.5]), 0.8, 1), r.random())
    for _ in range(9):
        x, y, s = r.uniform(0.2, 0.8) * w, r.uniform(0.55, 0.8) * h, r.uniform(0.08, 0.13) * w
        c = r.choice([(245, 200, 90), (230, 165, 60), (250, 220, 130)])
        d.ellipse((x - s, y - s * 0.7, x + s, y + s * 0.7), fill=c, outline=mix(c, (90, 40, 0), 0.5), width=4)
    write(d, (w * 0.06, h * 0.1, w * 0.94, h * 0.44), SNACKS[i % len(SNACKS)], ["poster", "wild", "rock", "brush", "black"][i % 5], (255, 255, 250), edge=mix(base, (0, 0, 0), 0.65), thick=12)
    write(d, (w * 0.1, h * 0.44, w * 0.9, h * 0.51), r.choice(["うす塩味", "コンソメ風味", "のり塩味", "ピリ辛", "濃厚チーズ味", "期間限定"]), "black", light, edge=mix(base, (0, 0, 0), 0.6), thick=4)
    small_print(d, (w * 0.1, h * 0.86, w * 0.6, h * 0.92), r, (255, 255, 255), 1)
    for y in (0, h * 0.95):
        d.rectangle((0, y, w, y + h * 0.05), fill=mix(base, (255, 255, 255), 0.45))
        for x in range(0, w, 14):
            d.line((x, y, x, y + h * 0.05), fill=mix(base, (0, 0, 0), 0.3), width=3)
    a = np.asarray(im, "f4")
    y, x = np.mgrid[0:h, 0:w]
    puff = 1 - 0.35 * (abs(x / w - 0.5) * 2) ** 3 + 0.16 * np.sin(x / w * 9 + y / h * 5) * np.exp(-((y / h - 0.3) / 0.3) ** 2)
    return Image.fromarray(np.clip(a * puff[:, :, None], 0, 255).astype("u1"))


def cup(r, i):
    im, d = canvas(112, 112)
    w, h = im.size
    hue = r.choice([0.0, 0.02, 0.08, 0.13, 0.35, 0.6, 0.95])
    base, band = r.choice([((248, 246, 240), rgb(hue, 0.9, 0.8)), (rgb(hue, 0.9, 0.7), (250, 215, 80)), ((25, 22, 24), rgb(hue, 0.9, 0.9))])
    im.paste(base, (0, 0, w, h))
    d.rectangle((0, h * 0.1, w, h * 0.17), fill=band)
    d.rectangle((0, h * 0.74, w, h * 0.92), fill=band)
    d.rectangle((0, 0, w, h * 0.07), fill=(235, 235, 232))
    food = dish("ramen", r, 64)
    im.paste(food, (int(w * 0.42), int(h * 0.3)), food)
    write(d, (w * 0.06, h * 0.2, w * 0.46, h * 0.72), NOODLES[i % len(NOODLES)], r.choice(["brush", "poster", "serif"]), band if sum(base) > 500 else (255, 250, 235), upright=True, edge=base, thick=5)
    write(d, (w * 0.1, h * 0.76, w * 0.9, h * 0.9), r.choice(["熱湯三分", "ノンフライ麺", "大盛1.5倍", "旨辛スープ"]), "black", base)
    return round_off(im, 0.45)


def box(r, i, w0, h0):
    im, d = canvas(w0, h0)
    w, h = im.size
    hue = r.random()
    base = r.choice([(248, 248, 248), rgb(hue, 0.85, 0.75), rgb(hue, 0.35, 0.97), (250, 235, 200), rgb(hue, 0.9, 0.4), (30, 32, 44)])
    accent = rgb(hue + r.choice([0, 0.5, 0.35]), 0.9, 0.85)
    im.paste(base, (0, 0, w, h))
    style = r.randrange(4)
    if style == 0:
        d.polygon([(0, h), (0, h * 0.55), (w, h * 0.75), (w, h)], fill=accent)
    elif style == 1:
        d.rectangle((0, 0, w * 0.24, h), fill=accent)
    elif style == 2:
        d.ellipse((w * 0.45, h * 0.35, w * 1.25, h * 1.35), fill=accent)
    else:
        d.rectangle((0, h * 0.68, w, h), fill=accent)
        d.rectangle((0, h * 0.62, w, h * 0.65), fill=accent)
    dark = sum(base) < 400
    ink = (255, 255, 255) if dark else r.choice([mix(accent, (0, 0, 0), 0.45), (30, 34, 70), (170, 20, 40)])
    words = REMEDIES[i % len(REMEDIES)]
    if h > w * 1.15:
        write(d, (w * 0.14, h * 0.08, w * 0.86, h * 0.34), words, r.choice(["round", "black", "rock"]), ink)
        write(d, (w * 0.14, h * 0.37, w * 0.86, h * 0.46), r.choice(["うるおい", "新配合", "薬用", "敏感肌に", "毎日ケア"]), "bold", ink)
    else:
        write(d, (w * 0.08, h * 0.1, w * 0.92, h * 0.48), words, r.choice(["round", "black", "rock"]), ink)
        write(d, (w * 0.08, h * 0.52, w * 0.6, h * 0.64), r.choice(["第2類医薬品", "速く効く", "12錠", "眠くなりにくい", "食後に"]), "bold", ink, side="l")
    small_print(d, (w * 0.08, h * 0.78, w * 0.55, h * 0.94), r, (255, 255, 255) if style in (0, 3) else ink, 2)
    d.rectangle((0, 0, w - 1, h - 1), outline=mix(base, (0, 0, 0), 0.35), width=4)
    return im


def bento(r, i):
    im, d = canvas(144, 96, (22, 20, 20))
    w, h = im.size
    d.rounded_rectangle((w * 0.02, h * 0.04, w * 0.98, h * 0.96), 14, fill=(32, 26, 26), outline=(120, 30, 30), width=6)
    d.rounded_rectangle((w * 0.05, h * 0.1, w * 0.48, h * 0.9), 10, fill=(246, 244, 236))
    for _ in range(80):
        x, y = r.uniform(0.07, 0.46) * w, r.uniform(0.13, 0.87) * h
        d.ellipse((x, y, x + 7, y + 4), fill=(225, 222, 212))
    d.ellipse((w * 0.23, h * 0.42, w * 0.31, h * 0.55), fill=(200, 30, 40))
    for x0, y0, x1, y1 in ((0.51, 0.1, 0.72, 0.5), (0.74, 0.1, 0.95, 0.5), (0.51, 0.54, 0.95, 0.9)):
        d.rectangle((x0 * w, y0 * h, x1 * w, y1 * h), fill=(60, 40, 30))
        c = r.choice([(235, 120, 70), (150, 80, 35), (245, 205, 80), (100, 160, 60), (200, 60, 40), (225, 165, 90)])
        for _ in range(7):
            x, y = r.uniform(x0 + 0.03, x1 - 0.06) * w, r.uniform(y0 + 0.05, y1 - 0.13) * h
            d.rounded_rectangle((x, y, x + w * 0.1, y + h * 0.13), 8, fill=mix(c, (255, 240, 200), r.uniform(0, 0.4)), outline=mix(c, (0, 0, 0), 0.4), width=2)
    d.rectangle((0, h * 0.62, w * 0.44, h * 0.9), fill=rgb(r.random(), 0.8, 0.85))
    write(d, (w * 0.02, h * 0.64, w * 0.42, h * 0.88), r.choice(["幕の内", "のり弁", "唐揚げ", "鮭弁当", "¥498", "¥560"]), "black", (255, 255, 255))
    return im


def riceball(r, i):
    im, d = canvas(96, 96, (226, 228, 230))
    w, h = im.size
    d.polygon([(w * 0.5, h * 0.06), (w * 0.95, h * 0.92), (w * 0.05, h * 0.92)], fill=(250, 250, 246) if i % 2 else (34, 40, 34))
    c = rgb(r.random(), 0.85, 0.85)
    d.polygon([(w * 0.39, h * 0.3), (w * 0.61, h * 0.3), (w * 0.74, h * 0.92), (w * 0.26, h * 0.92)], fill=c)
    write(d, (w * 0.35, h * 0.36, w * 0.65, h * 0.9), r.choice(["鮭", "梅", "昆布", "明太", "ツナ", "焼肉"]), "black", (255, 255, 255), upright=True)
    return im


def person(d, x, y, s, r, colors):
    """Head and shoulders for covers and posters. x, y is the middle of the face, s its height."""
    hair, skin, shirt = colors
    d.ellipse((x - s * 0.62, y - s * 0.78, x + s * 0.62, y + s * 0.62), fill=hair)
    long_hair = r.random() < 0.6
    if long_hair:
        d.rounded_rectangle((x - s * 0.62, y - s * 0.1, x + s * 0.62, y + s * 1.25), int(s * 0.3), fill=hair)
    d.polygon([(x - s * 1.35, y + s * 2.4), (x - s * 1.05, y + s * 1.05), (x - s * 0.25, y + s * 0.78), (x + s * 0.25, y + s * 0.78), (x + s * 1.05, y + s * 1.05), (x + s * 1.35, y + s * 2.4)], fill=shirt)
    d.rectangle((x - s * 0.19, y + s * 0.3, x + s * 0.19, y + s * 0.92), fill=mix(skin, (0, 0, 0), 0.18))
    d.ellipse((x - s * 0.42, y - s * 0.5, x + s * 0.42, y + s * 0.6), fill=skin)
    d.pieslice((x - s * 0.52, y - s * 0.72, x + s * 0.52, y + s * 0.3), 180, 360, fill=hair)
    for side in (-1, 1):
        ex = x + side * s * 0.19
        d.ellipse((ex - s * 0.075, y - s * 0.02, ex + s * 0.075, y + s * 0.1), fill=(20, 16, 22))
        d.ellipse((ex - s * 0.045, y, ex - s * 0.005, y + s * 0.04), fill=(255, 255, 255))
        d.arc((ex - s * 0.12, y - s * 0.15, ex + s * 0.12, y + s * 0.03), 200, 340, fill=mix(hair, (0, 0, 0), 0.3), width=max(2, int(s * 0.03)))
    d.arc((x - s * 0.13, y + s * 0.18, x + s * 0.13, y + s * 0.38), 25, 155, fill=(190, 60, 70), width=max(2, int(s * 0.045)))


def some_person(r):
    return (r.choice([(28, 20, 24), (70, 38, 24), (230, 190, 120), rgb(r.random(), 0.65, 0.85), (190, 190, 205)]), r.choice([(250, 220, 198), (236, 196, 164), (180, 126, 92), (250, 228, 214)]), rgb(r.random(), r.uniform(0.2, 0.9), r.uniform(0.3, 0.95)))


def magazine(r, i):
    im, d = canvas(112, 152)
    w, h = im.size
    hue = i * 0.618
    shade(im, [rgb(hue, r.uniform(0.2, 0.7), 1), rgb(hue + 0.1, r.uniform(0.4, 0.8), 0.85)])
    if i % 4 == 1:
        food = dish(r.choice(FOODS), r, 100)
        im.paste(food, (int(w * 0.05), int(h * 0.3)), food)
    elif i % 4 == 3:
        d.polygon([(w * 0.02, h * 0.72), (w * 0.2, h * 0.52), (w * 0.45, h * 0.44), (w * 0.75, h * 0.46), (w * 0.98, h * 0.62), (w * 0.98, h * 0.76)], fill=rgb(hue + 0.5, 0.9, 0.6))
        for x in (0.22, 0.78):
            d.ellipse((w * (x - 0.1), h * 0.66, w * (x + 0.1), h * 0.8), fill=(18, 18, 20), outline=(190, 190, 195), width=9)
    else:
        person(d, w * 0.5, h * 0.44, h * 0.2, r, some_person(r))
    title = MAGAZINES[i % len(MAGAZINES)]
    write(d, (w * 0.04, h * 0.02, w * 0.96, h * 0.2), title, "wide" if title.isascii() else r.choice(["poster", "rock", "serif", "round"]), r.choice([(255, 255, 255), (235, 25, 50), (255, 230, 40), (20, 20, 30)]), edge=(20, 20, 24), thick=3)
    for k in range(3):
        y = h * (0.62 + k * 0.1)
        write(d, (w * 0.04, y, w * r.uniform(0.45, 0.75), y + h * 0.07), r.choice(["夜の街を歩く", "新作30選", "冬の着こなし", "総力特集", "名店めぐり", "絶品", "最速試乗", "付録つき", "独占取材"]), "black", r.choice([(255, 255, 255), (255, 240, 60)]), edge=(20, 20, 30), thick=5, side="l")
    d.rectangle((w * 0.74, h * 0.88, w * 0.96, h * 0.97), fill=(255, 255, 255))
    for x in range(int(w * 0.76), int(w * 0.94), 7):
        d.line((x, h * 0.89, x, h * 0.96), fill=(0, 0, 0), width=r.choice([2, 4]))
    return im


def record(r, i):
    im, d = canvas(144, 144)
    w, h = im.size
    hue = r.random()
    shade(im, [rgb(hue, 0.8, r.uniform(0.2, 0.9)), rgb(hue + r.uniform(0.1, 0.4), 0.8, r.uniform(0.2, 0.9))], across=i % 2 == 0)
    style = i % 6
    if style == 0:
        for k in range(9, 0, -1):
            d.ellipse((w * (0.5 - k * 0.045), h * (0.52 - k * 0.045), w * (0.5 + k * 0.045), h * (0.52 + k * 0.045)), fill=rgb(hue + k * 0.07, 0.8, 1 if k % 2 else 0.3))
    elif style == 1:
        for k in range(14):
            y = h * (0.45 + k * 0.04)
            d.line([(x, y - abs(math.sin(x * 0.012 + k)) * h * 0.13 * math.exp(-((x / w - 0.5) / 0.22) ** 2)) for x in range(0, w, 8)], fill=(255, 255, 255), width=4)
    elif style == 2:
        person(d, w * 0.5, h * 0.45, h * 0.25, r, some_person(r))
    elif style == 3:
        for _ in range(16):
            x, y, s = r.random() * w, r.random() * h, r.uniform(0.08, 0.3) * w
            d.polygon([(x, y), (x + s, y + s * 0.3), (x + s * 0.2, y + s)], fill=rgb(hue + r.random() * 0.4, 0.9, r.uniform(0.4, 1)))
    elif style == 4:
        d.ellipse((w * 0.2, h * 0.16, w * 0.8, h * 0.76), fill=(255, 215, 90))
        for k in range(6):
            d.rectangle((0, h * (0.5 + k * 0.055), w, h * (0.515 + k * 0.065)), fill=rgb(hue, 0.9, 0.3))
        d.rectangle((0, h * 0.78, w, h), fill=(16, 14, 26))
    else:
        d.rectangle((w * 0.12, h * 0.12, w * 0.88, h * 0.88), outline=(255, 255, 255), width=12)
        d.line((w * 0.12, h * 0.88, w * 0.88, h * 0.12), fill=(255, 255, 255), width=12)
    write(d, (w * 0.06, h * 0.82, w * 0.94, h * 0.95), r.choice(["RAIN CHOIR", "夜の回路", "TOKO & KIRI", "SLOW TRAMS", "雨粒", "GLASS CATS", "午前三時", "OKO FIVE", "深海ラジオ"]), "black", (255, 255, 255), edge=(10, 10, 16), thick=4)
    return im


def spirit(r, i):
    im, d = canvas(72, 256)
    w, h = im.size
    glass = r.choice([(24, 60, 34), (60, 32, 14), (18, 22, 30), (120, 160, 170), (150, 90, 30), (40, 20, 50)])
    shade(im, [mix(glass, (255, 255, 255), 0.12), glass, mix(glass, (0, 0, 0), 0.3)])
    cap = r.choice([(190, 150, 60), (150, 20, 25), (230, 230, 225), (20, 20, 22)])
    d.rectangle((0, 0, w, h * 0.12), fill=cap)
    paper = r.choice([(245, 240, 225), (20, 20, 24), (185, 30, 35), (220, 190, 110), (240, 240, 240)])
    ink = (245, 235, 205) if sum(paper) < 420 else r.choice([(20, 18, 20), (150, 20, 25)])
    d.rectangle((0, h * 0.45, w, h * 0.88), fill=paper)
    d.rectangle((0, h * 0.46, w, h * 0.47), fill=(200, 165, 80))
    d.rectangle((0, h * 0.86, w, h * 0.87), fill=(200, 165, 80))
    write(d, (w * 0.16, h * 0.49, w * 0.84, h * 0.77), SPIRITS[i % len(SPIRITS)], r.choice(["brush", "serif"]), ink, upright=True)
    write(d, (w * 0.1, h * 0.79, w * 0.9, h * 0.84), r.choice(["純米吟醸", "芋焼酎", "AGED 12", "本醸造", "GIN", "RUM"]), "bold", ink)
    return round_off(im, 0.6)


def spines(r):
    im, d = canvas(512, 96, (12, 12, 14))
    w, h = im.size
    x = 0
    while x < w:
        t = r.randint(26, 58)
        tall = h * r.uniform(0.0, 0.16)
        c = rgb(r.random(), r.uniform(0.1, 0.9), r.uniform(0.35, 0.97))
        d.rectangle((x, tall, x + t - 3, h), fill=c)
        d.rectangle((x, h * 0.86, x + t - 3, h * 0.9), fill=mix(c, (255, 255, 255), 0.5))
        ink = (20, 20, 24) if sum(c) > 420 else (250, 250, 245)
        words = r.choice(["夜の街", "霧の記憶", "回路図", "猫町", "雨と珈琲", "無音", "星を継ぐ", "路地裏", "十三番線", "電気羊羹", "天霧史", "巡回者"])
        write(d, (x + 3, tall + h * 0.08, x + t - 6, h * 0.8), words, r.choice(["bold", "serif", "round"]), ink, upright=True)
        x += t
    return im


def flag(r, i):
    """An upright flag for the sidewalk"""
    base, ink, words = [((215, 25, 30), (255, 250, 235), "らーめん"), ((250, 200, 20), (190, 15, 20), "大売出し"), ((20, 40, 100), (255, 255, 255), "生ビール"), ((250, 248, 240), (200, 20, 30), "営業中"),
                        ((25, 25, 28), (255, 200, 60), "深夜営業"), ((20, 120, 70), (255, 255, 240), "新装開店"), ((235, 60, 130), (255, 255, 255), "新作入荷"), ((90, 40, 20), (255, 230, 190), "自家焙煎"), ((230, 90, 20), (255, 255, 255), "焼きたて")][i]
    im, d = canvas(96, 256, base)
    w, h = im.size
    d.rectangle((0, 0, w, h * 0.05), fill=mix(base, (0, 0, 0), 0.25))
    d.rectangle((0, h * 0.93, w, h), fill=ink)
    if i % 2 == 0:
        d.ellipse((w * 0.14, h * 0.07, w * 0.86, h * 0.07 + w * 0.72), fill=ink)
        write(d, (w * 0.22, h * 0.09, w * 0.78, h * 0.07 + w * 0.66), r.choice(["旨", "祝", "特", "夜"]), "brush", base)
    write(d, (w * 0.12, h * (0.36 if i % 2 == 0 else 0.08), w * 0.88, h * 0.91), words, r.choice(["brush", "poster", "wild"]), ink, upright=True)
    return im


def price_strip(r):
    im, d = canvas(512, 28, (238, 238, 234))
    w, h = im.size
    x = 0
    while x < w:
        t = r.randint(130, 210)
        c = r.choice([(255, 255, 255), (255, 236, 60), (255, 255, 255), (230, 30, 35), (255, 250, 220)])
        d.rectangle((x + 4, 2, x + t - 4, h - 3), fill=c)
        ink = (255, 255, 255) if c[1] < 60 else (200, 20, 25)
        write(d, (x + t * 0.42, h * 0.08, x + t - 10, h * 0.92), "¥" + str(r.choice([98, 108, 128, 148, 198, 218, 298, 398, 498, 780, 980])), "black", ink)
        small_print(d, (x + 10, h * 0.12, x + t * 0.4, h * 0.88), r, (40, 40, 40) if c[1] > 60 else (255, 255, 255), 2)
        x += t
    return im


def price_card(r, i):
    im, d = canvas(128, 84)
    w, h = im.size
    base, ink = [((255, 225, 30), (215, 15, 25)), ((225, 20, 30), (255, 245, 80)), ((255, 255, 255), (215, 15, 25)), ((20, 90, 200), (255, 255, 255)), ((245, 90, 20), (255, 255, 255)), ((20, 150, 70), (255, 255, 120))][i % 6]
    im.paste(base, (0, 0, w, h))
    d.rectangle((6, 6, w - 7, h - 7), outline=ink, width=6)
    write(d, (w * 0.06, h * 0.1, w * 0.94, h * 0.4), r.choice(["本日限り", "大特価", "店長おすすめ", "売れてます", "2個で", "半額", "新発売", "SALE", "激安"]), r.choice(["poster", "wild", "marker"]), ink)
    write(d, (w * 0.08, h * 0.42, w * 0.92, h * 0.93), "¥" + str(r.choice([78, 98, 158, 198, 298, 498, 777, 980])), "poster", ink)
    return im


def phone(r, i):
    im, d = canvas(64, 128)
    w, h = im.size
    hue = r.random()
    shade(im, [rgb(hue, 0.8, 1), rgb(hue + 0.2, 0.9, 0.7), rgb(hue + 0.35, 0.9, 0.35)])
    if i % 2:
        for _ in range(7):
            x, y, s = r.random() * w, r.random() * h, r.uniform(0.1, 0.4) * w
            d.ellipse((x - s, y - s, x + s, y + s), fill=rgb(hue + r.random() * 0.4, 0.7, 1))
    write(d, (w * 0.1, h * 0.12, w * 0.9, h * 0.26), r.choice(["21:04", "23:41", "02:17"]), "tight", (255, 255, 255))
    for k in range(8):
        x, y = w * (0.1 + 0.21 * (k % 4)), h * (0.72 + 0.12 * (k // 4))
        d.rounded_rectangle((x, y, x + w * 0.16, y + w * 0.16), 6, fill=rgb(r.random(), 0.7, 1))
    d.rounded_rectangle((0, 0, w - 1, h - 1), 14, outline=(8, 8, 10), width=8)
    return im


def washer(r, i):
    """The front of a washing machine with a round door."""
    im, d = canvas(144, 208, (236, 238, 240))
    w, h = im.size
    d.rectangle((0, 0, w - 1, h - 1), outline=(120, 124, 130), width=6)
    d.rectangle((w * 0.04, h * 0.03, w * 0.96, h * 0.2), fill=(40, 60, 110) if i % 2 else (30, 32, 38))
    write(d, (w * 0.08, h * 0.05, w * 0.4, h * 0.18), str(i % 8 + 1), "wide", (255, 255, 255))
    d.rectangle((w * 0.46, h * 0.06, w * 0.72, h * 0.16), fill=(10, 30, 20))
    write(d, (w * 0.48, h * 0.07, w * 0.7, h * 0.15), r.choice(["0:24", "0:08", "¥400", "END"]), "pixel", (90, 255, 140))
    for k in range(3):
        d.ellipse((w * (0.76 + 0.07 * k), h * 0.08, w * (0.81 + 0.07 * k), h * 0.08 + w * 0.05), fill=[(255, 60, 60), (80, 255, 120), (255, 210, 60)][k])
    x, y, s = w * 0.5, h * 0.58, w * 0.4
    d.ellipse((x - s, y - s, x + s, y + s), fill=(170, 174, 180), outline=(110, 112, 118), width=8)
    d.ellipse((x - s * 0.8, y - s * 0.8, x + s * 0.8, y + s * 0.8), fill=(26, 34, 44))
    for _ in range(26 if i % 3 else 0):
        a, q = r.uniform(0.1, math.pi - 0.1), r.uniform(0, 0.6) * s
        px, py, t = x + math.cos(a) * q, y + math.sin(a) * q * 0.8 + s * 0.1, s * r.uniform(0.1, 0.24)
        d.ellipse((px - t, py - t * 0.6, px + t, py + t * 0.6), fill=rgb(r.random(), r.uniform(0.1, 0.8), r.uniform(0.4, 0.95)))
    d.arc((x - s * 0.7, y - s * 0.7, x + s * 0.7, y + s * 0.7), 200, 260, fill=(200, 220, 235), width=16)
    small_print(d, (w * 0.08, h * 0.88, w * 0.6, h * 0.96), r, (90, 94, 100), 2)
    return im


def capsule_machine(r, i):
    """A toy capsule machine: picture card on top, window with colored capsules, knob and flap."""
    hue = i * 0.29
    im, d = canvas(112, 176, rgb(hue, 0.85, 0.85))
    w, h = im.size
    d.rectangle((w * 0.07, h * 0.03, w * 0.93, h * 0.34), fill=rgb(hue + 0.5, 0.3, 1))
    for k in range(3):
        burst(d, (w * (0.24 + 0.26 * k), h * 0.24), w * 0.07, w * 0.12, 7, rgb(r.random(), 0.8, 0.9), r.random())
    write(d, (w * 0.1, h * 0.04, w * 0.9, h * 0.16), r.choice(["ねこ寿司", "ミニ信号", "踊る電柱", "夜光魚", "豆ロボ", "雨がっぱ犬", "小さな看板", "眠る狐"]), r.choice(["round", "poster", "rock"]), (200, 20, 60), edge=(255, 255, 255), thick=5)
    d.rectangle((w * 0.1, h * 0.37, w * 0.9, h * 0.68), fill=(40, 44, 56))
    for _ in range(60):
        x, y, s = r.uniform(0.14, 0.86) * w, r.uniform(0.44, 0.65) * h, w * 0.055
        c = rgb(r.random(), 0.75, 1)
        d.ellipse((x - s, y - s, x + s, y + s), fill=c)
        d.pieslice((x - s, y - s, x + s, y + s), 180, 360, fill=mix(c, (255, 255, 255), 0.65))
    d.ellipse((w * 0.36, h * 0.71, w * 0.64, h * 0.71 + w * 0.28), fill=(225, 225, 228), outline=(110, 110, 114), width=6)
    d.rectangle((w * 0.46, h * 0.72, w * 0.54, h * 0.71 + w * 0.27), fill=(150, 150, 156))
    d.rectangle((w * 0.3, h * 0.91, w * 0.7, h * 0.98), fill=(24, 24, 28))
    write(d, (w * 0.7, h * 0.74, w * 0.95, h * 0.84), "¥" + r.choice(["300", "400", "500"]), "black", (255, 255, 255))
    d.rectangle((0, 0, w - 1, h - 1), outline=mix(rgb(hue, 0.85, 0.85), (0, 0, 0), 0.5), width=5)
    return im


def machine_panel(r, i):
    """Colorful front of a claw machine."""
    hue = i / 6
    im, d = canvas(192, 112)
    w, h = im.size
    shade(im, [rgb(hue, 0.9, 1), rgb(hue + 0.18, 0.95, 0.8)], across=True)
    for k in range(12):
        d.polygon([(w / 2, h / 2), (w / 2 + math.cos(k * math.pi / 6) * w, h / 2 + math.sin(k * math.pi / 6) * w), (w / 2 + math.cos((k + 0.5) * math.pi / 6) * w, h / 2 + math.sin((k + 0.5) * math.pi / 6) * w)], fill=rgb(hue + 0.08, 0.6, 1))
    burst(d, (w * 0.5, h * 0.5), h * 0.44, h * 0.62, 16, (255, 255, 255))
    write(d, (w * 0.12, h * 0.2, w * 0.88, h * 0.78), ["つかめ!", "GET!", "とれる!", "ぬいぐるみ", "1回¥100", "LUCKY"][i], ["poster", "wide", "wild", "round", "rock", "wide"][i], rgb(hue + 0.5, 0.95, 0.75), edge=(255, 255, 255), thick=7)
    return im


# ---- Prints ----

def skyline(d, w, h, ground, r, color, lit):
    x = 0
    while x < w:
        t, top = r.uniform(0.05, 0.12) * w, ground - r.uniform(0.08, 0.4) * h
        d.rectangle((x, top, x + t, ground), fill=color)
        for wy in np.arange(top + 8, ground - 8, 16):
            for wx in np.arange(x + 6, x + t - 10, 14):
                if r.random() < 0.45:
                    d.rectangle((wx, wy, wx + 7, wy + 8), fill=lit)
        x += t


def poster(r, i):
    im, d = canvas(224, 320)
    w, h = im.size
    hue = i * 0.381
    style = i % 9
    if style == 0:  # film
        shade(im, [(8, 8, 26), rgb(hue, 0.8, 0.5), rgb(hue + 0.12, 0.85, 1)])
        d.ellipse((w * 0.22, h * 0.24, w * 0.78, h * 0.64), fill=rgb(hue + 0.14, 0.45, 1))
        skyline(d, w, h, h * 0.76, r, (10, 8, 22), rgb(hue + 0.12, 0.5, 1))
        person(d, w * 0.5, h * 0.5, h * 0.13, r, ((14, 10, 24), (60, 40, 70), (14, 10, 24)))
        d.rectangle((0, h * 0.76, w, h), fill=(10, 8, 22))
        write(d, (w * 0.06, h * 0.77, w * 0.94, h * 0.89), r.choice(["霧の終電", "十三番目の雨", "硝子の都"]), "serif", (255, 255, 255))
        small_print(d, (w * 0.1, h * 0.91, w * 0.9, h * 0.97), r, (190, 190, 210), 2)
    elif style == 1:  # concert
        im.paste(rgb(hue, 0.95, 0.95), (0, 0, w, h))
        for k in range(12):
            d.polygon([(w * 0.5, h * 0.42)] + [(w * 0.5 + math.cos(a) * h, h * 0.42 + math.sin(a) * h) for a in (k * math.pi / 6, (k + 0.5) * math.pi / 6)], fill=rgb(hue + 0.08, 0.9, 1))
        person(d, w * 0.5, h * 0.36, h * 0.15, r, some_person(r))
        d.polygon([(0, h * 0.62), (w, h * 0.54), (w, h * 0.78), (0, h * 0.86)], fill=(16, 16, 20))
        write(d, (w * 0.05, h * 0.62, w * 0.95, h * 0.78), r.choice(["雷鳴祭", "RAIN CHOIR", "爆音夜会"]), "wild", (255, 255, 255))
        write(d, (w * 0.08, h * 0.86, w * 0.92, h * 0.94), "12.31 天霧ホール", "black", (16, 16, 20))
    elif style == 2:  # food
        shade(im, [(120, 10, 14), (215, 30, 24), (120, 10, 14)])
        food = dish(r.choice(["ramen", "donburi", "curry", "burger"]), r, 200)
        im.paste(food, (int(w * 0.05), int(h * 0.28)), food)
        write(d, (w * 0.06, h * 0.04, w * 0.94, h * 0.24), r.choice(["旨い!", "特盛", "寒い夜に", "新発売"]), "brush", (255, 235, 90), edge=(60, 0, 0), thick=12)
        write(d, (w * 0.4, h * 0.82, w * 0.96, h * 0.96), "¥" + r.choice(["780", "890", "650"]), "poster", (255, 255, 255), edge=(60, 0, 0), thick=9)
    elif style == 3:  # cosmetics
        shade(im, [rgb(hue, 0.12, 1), rgb(hue, 0.35, 1)])
        person(d, w * 0.5, h * 0.36, h * 0.2, r, some_person(r))
        d.rounded_rectangle((w * 0.68, h * 0.55, w * 0.88, h * 0.86), 20, fill=rgb(hue + 0.05, 0.7, 0.8))
        d.rectangle((w * 0.72, h * 0.48, w * 0.84, h * 0.56), fill=(220, 180, 100))
        write(d, (w * 0.06, h * 0.86, w * 0.94, h * 0.96), r.choice(["うるり、夜の肌。", "透きとおる冬"]), "serif", rgb(hue, 0.9, 0.35))
    elif style == 4:  # game
        shade(im, [(10, 0, 40), (90, 0, 120), (255, 60, 120)])
        for k in range(12):
            d.line((w * 0.5, h * 0.58, w * (k / 11 * 3 - 1), h), fill=(0, 230, 255), width=5)
            y = h * (0.58 + 0.42 * (k / 11) ** 2)
            d.line((0, y, w, y), fill=(0, 230, 255), width=5)
        d.ellipse((w * 0.25, h * 0.26, w * 0.75, h * 0.61), fill=(255, 220, 90))
        skyline(d, w, h, h * 0.58, r, (24, 0, 60), (255, 120, 220))
        write(d, (w * 0.05, h * 0.05, w * 0.95, h * 0.24), r.choice(["NEON RUNNER", "ZERO TRAM", "回路戦士"]), "wide", (255, 255, 255), edge=(255, 0, 140), thick=10)
    elif style == 5:  # travel
        shade(im, [(250, 170, 130), (250, 220, 190), (120, 190, 220)])
        d.polygon([(w * 0.08, h * 0.7), (w * 0.5, h * 0.24), (w * 0.92, h * 0.7)], fill=(70, 90, 150))
        d.polygon([(w * 0.36, h * 0.39), (w * 0.5, h * 0.24), (w * 0.64, h * 0.39), (w * 0.56, h * 0.36), (w * 0.5, h * 0.41), (w * 0.43, h * 0.37)], fill=(255, 255, 255))
        for k in range(14):
            d.ellipse((w * (k / 12 - 0.08), h * r.uniform(0.62, 0.68), w * (k / 12 + 0.12), h * 0.86), fill=mix((40, 110, 70), (20, 70, 60), r.random()))
        d.rectangle((0, h * 0.8, w, h), fill=(245, 245, 240))
        write(d, (w * 0.06, h * 0.82, w * 0.94, h * 0.93), r.choice(["雪の湯へ", "北へ、一泊。"]), "serif", (30, 50, 90))
    elif style == 6:  # sale
        im.paste((255, 225, 0), (0, 0, w, h))
        burst(d, (w * 0.5, h * 0.47), w * 0.36, w * 0.48, 18, (225, 15, 30))
        write(d, (w * 0.16, h * 0.36, w * 0.84, h * 0.58), ["70%", "半額"][i // 9], "poster", (255, 255, 255))
        write(d, (w * 0.05, h * 0.03, w * 0.95, h * 0.14), "大売出し", "poster", (225, 15, 30))
        write(d, (w * 0.05, h * 0.74, w * 0.95, h * 0.94), "12/31まで", "black", (20, 20, 20))
    elif style == 7:  # cute
        shade(im, [rgb(hue, 0.25, 1), rgb(hue + 0.3, 0.3, 1)])
        c = rgb(hue + 0.5, 0.35, 1)
        for x in (0.3, 0.7):
            d.polygon([(w * (x - 0.13), h * 0.4), (w * x, h * 0.2), (w * (x + 0.13), h * 0.4)], fill=c)
        d.ellipse((w * 0.15, h * 0.28, w * 0.85, h * 0.7), fill=c)
        for x in (0.36, 0.64):
            d.ellipse((w * (x - 0.05), h * 0.44, w * (x + 0.05), h * 0.51), fill=(30, 20, 40))
        d.ellipse((w * 0.46, h * 0.52, w * 0.54, h * 0.55), fill=(240, 110, 130))
        write(d, (w * 0.06, h * 0.76, w * 0.94, h * 0.9), r.choice(["もちねこ展", "ふわふわ祭", "ねこの日"]), "round", (240, 60, 120), edge=(255, 255, 255), thick=8)
    else:  # karaoke and drinks
        im.paste((18, 14, 34), (0, 0, w, h))
        for _ in range(60):
            x, y, s = r.random() * w, r.random() * h, r.uniform(0.01, 0.05) * w
            d.ellipse((x - s, y - s, x + s, y + s), fill=rgb(r.random(), 0.8, r.uniform(0.2, 0.7)))
        for k, kind in enumerate(("beer", "drink", "drink")):
            food = dish(kind, r, 88)
            im.paste(food, (int(w * (0.02 + 0.3 * k)), int(h * 0.4)), food)
        write(d, (w * 0.05, h * 0.05, w * 0.95, h * 0.22), "飲み放題", "poster", (255, 230, 60), edge=(200, 0, 90), thick=8)
        write(d, (w * 0.08, h * 0.24, w * 0.92, h * 0.38), "90分 ¥1,480", "black", (255, 255, 255))
        write(d, (w * 0.08, h * 0.76, w * 0.92, h * 0.92), "朝5時まで", "wild", (90, 240, 255))
    return im


def menu(r, i):
    """Wide board with dishes and prices."""
    base, ink, price = [((250, 244, 228), (40, 24, 18), (200, 20, 25)), ((26, 22, 22), (250, 244, 230), (255, 210, 60)), ((170, 20, 20), (255, 248, 230), (255, 230, 70)), ((34, 52, 44), (244, 244, 236), (255, 220, 110))][i % 4]
    im, d = canvas(512, 256, base)
    w, h = im.size
    write(d, (w * 0.02, h * 0.03, w * 0.2, h * 0.17), ["お品書き", "MENU", "人気!", "本日の"][i % 4], "brush", price, side="l")
    kinds = [["ramen", "gyoza", "donburi", "beer"], ["skewer", "sushi", "tempura", "beer"], ["ramen", "curry", "soup", "gyoza"], ["coffee", "cake", "crepe", "drink"]][i % 4]
    dishes = {"ramen": ["醤油麺", "味噌麺", "塩麺", "霧らーめん"], "gyoza": ["焼餃子", "水餃子"], "donburi": ["牛めし", "かつ丼"], "beer": ["生ビール", "角ジョッキ"], "skewer": ["焼鳥五本", "ねぎま"], "sushi": ["にぎり", "特上"],
             "tempura": ["海老天", "天ぷら"], "curry": ["夜カレー"], "soup": ["辛鍋"], "coffee": ["珈琲"], "cake": ["本日のケーキ"], "crepe": ["いちごクレープ"], "drink": ["ソーダ", "ゆずソーダ"]}
    for k in range(8):
        kind = kinds[k % 4]
        x, y = w * (0.015 + 0.245 * (k % 4)), h * (0.19 + 0.4 * (k // 4))
        food = dish(kind, r, 66)
        im.paste(food, (int(x), int(y)), food)
        write(d, (x + w * 0.135, y + h * 0.05, x + w * 0.24, y + h * 0.15), r.choice(dishes[kind]), "black", ink, side="l")
        write(d, (x + w * 0.135, y + h * 0.17, x + w * 0.235, y + h * 0.29), "¥" + str(r.choice([480, 580, 680, 780, 850, 920])), "black", price, side="l")
    d.rectangle((3, 3, w - 4, h - 4), outline=mix(base, ink, 0.5), width=6)
    return im


def board(r, i):
    """Print for a board that stands on the sidewalk."""
    im, d = canvas(192, 320, [(24, 26, 26), (250, 246, 235), (200, 25, 25), (24, 26, 26), (30, 50, 110), (250, 246, 235), (20, 20, 22)][i])
    w, h = im.size
    if i in (0, 3):  # chalk
        write(d, (w * 0.08, h * 0.05, w * 0.92, h * 0.17), ["本日のおすすめ", "", "", "OPEN〜朝まで"][i], "marker", (255, 240, 170))
        for k in range(5):
            write(d, (w * 0.08, h * (0.21 + 0.085 * k), w * 0.68, h * (0.275 + 0.085 * k)), r.choice(["熱燗", "おでん盛り", "焼き牡蠣", "もつ煮", "手羽先", "だし巻き", "ハイボール"]), "marker", r.choice([(255, 255, 255), (255, 200, 210), (190, 240, 255)]), side="l")
            write(d, (w * 0.7, h * (0.21 + 0.085 * k), w * 0.93, h * (0.275 + 0.085 * k)), str(r.choice([380, 480, 580, 680])), "marker", (255, 230, 120), side="r")
        food = dish("beer" if i else "soup", r, 96)
        im.paste(food, (int(w * 0.25), int(h * 0.66)), food)
        d.rectangle((0, 0, w - 1, h - 1), outline=(130, 85, 45), width=20)
    else:
        kind = ["", "ramen", "burger", "", "coffee", "crepe", "donburi"][i]
        ink = (255, 255, 255) if i in (2, 4, 6) else (190, 20, 25)
        write(d, (w * 0.06, h * 0.04, w * 0.94, h * 0.2), ["", "麺処", "バーガー", "", "珈琲", "クレープ", "深夜めし"][i], "poster" if i % 2 else "wild", ink)
        food = dish(kind, r, 180)
        im.paste(food, (int(w * 0.03), int(h * 0.2)), food)
        write(d, (w * 0.08, h * 0.72, w * 0.92, h * 0.86), "¥" + ["", "780", "690", "", "380", "520", "850"][i], "poster", (255, 225, 60) if i in (2, 4, 6) else (30, 24, 24))
        write(d, (w * 0.08, h * 0.88, w * 0.92, h * 0.96), ["", "24時間営業", "2階へどうぞ", "", "Wi-Fi あります", "焼きたて", "替玉無料"][i], "black", ink)
    return im


def vending(r, i):
    """Front of a drink machine: lit rows of cans with buttons, a slot panel and the flap."""
    base = [(225, 228, 232), (190, 20, 28), (28, 70, 150)][i]
    im, d = canvas(224, 320, base)
    w, h = im.size
    d.rectangle((w * 0.05, h * 0.03, w * 0.95, h * 0.62), fill=(250, 252, 255))
    for row in range(3):
        y1 = h * (0.21 + row * 0.195)
        for k in range(9):
            x = w * (0.075 + k * 0.096)
            c = rgb(r.random(), 0.85, r.uniform(0.4, 0.95))
            tall = 0.12 if row < 2 else 0.095
            d.rounded_rectangle((x, y1 - h * tall, x + w * 0.07, y1), 8, fill=c)
            d.rectangle((x, y1 - h * tall * 0.62, x + w * 0.07, y1 - h * tall * 0.3), fill=mix(c, (255, 255, 255), 0.75))
            d.line((x + w * 0.015, y1 - h * tall * 0.92, x + w * 0.015, y1 - h * 0.01), fill=(255, 255, 255), width=5)
            d.rectangle((x, y1 + h * 0.008, x + w * 0.07, y1 + h * 0.028), fill=(30, 110, 230) if r.random() < 0.7 else (225, 40, 40))
        d.rectangle((w * 0.05, y1 + h * 0.034, w * 0.95, y1 + h * 0.038), fill=(150, 155, 165))
    d.rectangle((w * 0.05, h * 0.65, w * 0.6, h * 0.78), fill=mix(base, (0, 0, 0), 0.35))
    write(d, (w * 0.08, h * 0.665, w * 0.57, h * 0.765), ["つめた〜い", "あったか〜い", "雨の日割引"][i], "round", (255, 255, 255))
    d.rectangle((w * 0.68, h * 0.64, w * 0.93, h * 0.8), fill=(60, 64, 72))
    d.rectangle((w * 0.72, h * 0.655, w * 0.89, h * 0.69), fill=(20, 60, 40))
    write(d, (w * 0.73, h * 0.66, w * 0.88, h * 0.686), "¥130", "pixel", (120, 255, 160))
    d.rectangle((w * 0.78, h * 0.71, w * 0.8, h * 0.76), fill=(10, 10, 12))
    d.rounded_rectangle((w * 0.1, h * 0.84, w * 0.9, h * 0.94), 10, fill=(24, 24, 28), outline=(120, 124, 130), width=6)
    return im


def screen(r, i):
    """Pictures for screens of all kinds."""
    im, d = canvas(256, 144)
    w, h = im.size
    hue = r.random()
    style = i % 8
    if style == 0:  # landscape
        shade(im, [(60, 120, 220), (250, 190, 150), (250, 230, 200)])
        for k in range(4):
            pts = [(x, h * (0.45 + k * 0.13) + math.sin(x * 0.01 * (k + 1) + k * 2) * h * 0.07) for x in range(0, w + 20, 20)]
            d.polygon(pts + [(w, h), (0, h)], fill=mix((90, 130, 160), (10, 60, 50), k / 3))
    elif style == 1:  # race
        shade(im, [(20, 10, 60), (240, 90, 120), (30, 30, 40)])
        d.polygon([(w * 0.44, h * 0.5), (w * 0.56, h * 0.5), (w * 1.1, h), (w * -0.1, h)], fill=(50, 50, 60))
        for k in range(5):
            y = h * (0.52 + 0.48 * (k / 5) ** 1.5)
            d.rectangle((w * 0.49, y, w * 0.51, y + h * 0.03 * (k + 1)), fill=(255, 255, 255))
        d.rounded_rectangle((w * 0.36, h * 0.64, w * 0.64, h * 0.86), 26, fill=(230, 30, 40))
        d.rectangle((w * 0.42, h * 0.62, w * 0.58, h * 0.72), fill=(30, 40, 60))
        for x in (0.38, 0.58):
            d.rectangle((w * x, h * 0.75, w * (x + 0.05), h * 0.79), fill=(255, 220, 120))
        write(d, (w * 0.03, h * 0.04, w * 0.3, h * 0.18), "1st 214km/h", "space", (255, 255, 90))
    elif style == 2:  # singer with words, karaoke
        shade(im, [rgb(hue, 0.9, 0.3), rgb(hue + 0.2, 0.9, 0.7)])
        for _ in range(24):
            x, y, s = r.random() * w, r.random() * h * 0.7, r.uniform(0.02, 0.09) * w
            d.ellipse((x - s, y - s, x + s, y + s), fill=rgb(hue + r.random() * 0.3, 0.7, r.uniform(0.5, 1)))
        person(d, w * 0.5, h * 0.36, h * 0.24, r, some_person(r))
        write(d, (w * 0.08, h * 0.74, w * 0.92, h * 0.94), r.choice(["雨の街をひとり", "終電は待たない", "君と夜明けまで"]), "black", (255, 255, 255), edge=(20, 60, 230), thick=9)
    elif style == 3:  # news
        shade(im, [(20, 40, 110), (60, 120, 210)])
        skyline(d, w, h, h * 0.72, r, (14, 24, 60), (255, 230, 140))
        person(d, w * 0.3, h * 0.42, h * 0.22, r, some_person(r))
        d.rectangle((0, h * 0.74, w, h), fill=(245, 245, 250))
        d.rectangle((0, h * 0.74, w * 0.2, h), fill=(210, 20, 30))
        write(d, (w * 0.02, h * 0.78, w * 0.18, h * 0.96), "速報", "black", (255, 255, 255))
        write(d, (w * 0.23, h * 0.78, w * 0.98, h * 0.96), "天霧で大雨 続く", "black", (20, 20, 40), side="l")
    elif style == 4:  # a game in big pixels: somebody with an umbrella catches colored drops between two roofs
        shade(im, [(16, 10, 52), (70, 20, 96), (150, 40, 110)])
        px = w // 64

        def block(x, y, wide, high, color):
            d.rectangle((x * px, y * px, (x + wide) * px - 1, (y + high) * px - 1), fill=color)

        for x, y, wide in ((0, 20, 9), (9, 26, 7), (48, 25, 7), (55, 17, 9)):
            block(x, y, wide, 40, (14, 10, 34))
            for k in range(1, wide - 1, 2):
                for q in range(y + 2, 36, 3):
                    if r.random() < 0.6:
                        block(x + k, q, 1, 2, (255, 214, 110))
        block(0, 33, 64, 4, (34, 26, 60))
        for _ in range(15):
            x, y, c = r.randrange(10, 54), r.randrange(4, 22), r.choice([(80, 230, 255), (255, 90, 170), (255, 220, 70), (120, 255, 130)])
            block(x, y, 1, 1, c)
            block(x - 1, y + 1, 3, 2, c)
        for y, wide in ((20, 5), (21, 9), (22, 13), (23, 15)):
            block(32 - wide // 2, y, wide, 1, (255, 70, 90) if y % 2 else (255, 240, 240))
        block(32, 24, 1, 6, (230, 230, 240))
        block(28, 26, 3, 3, (250, 210, 170))
        block(27, 29, 5, 3, (60, 110, 240))
        block(28, 32, 1, 1, (20, 20, 40))
        block(30, 32, 1, 1, (20, 20, 40))
        write(d, (w * 0.02, h * 0.02, w * 0.4, h * 0.11), "SCORE 048200", "pixel", (255, 255, 255), side="l")
    elif style == 5:  # colors, test picture of a TV shop
        for k in range(7):
            d.rectangle((w * k / 7, 0, w * (k + 1) / 7, h), fill=rgb(k / 7 + hue, 0.85, 1))
        d.ellipse((w * 0.3, h * 0.1, w * 0.7, h * 0.82), fill=(250, 250, 255))
        write(d, (w * 0.33, h * 0.3, w * 0.67, h * 0.62), "8K", "wide", (20, 20, 30))
    elif style == 6:  # sea
        shade(im, [(10, 60, 110), (0, 130, 160), (0, 40, 80)])
        for _ in range(26):
            x, y, s = r.random() * w, r.random() * h, r.uniform(0.02, 0.06) * w
            c = r.choice([(255, 150, 40), (255, 230, 90), (120, 230, 255), (255, 110, 140)])
            d.ellipse((x - s, y - s * 0.5, x + s, y + s * 0.5), fill=c)
            d.polygon([(x + s * 0.8, y), (x + s * 1.6, y - s * 0.5), (x + s * 1.6, y + s * 0.5)], fill=c)
    else:  # fight
        shade(im, [(250, 130, 40), (200, 30, 60), (50, 10, 50)])
        for x, c, side in ((0.3, (40, 90, 220), 1), (0.7, (220, 40, 40), -1)):
            d.ellipse((w * x - h * 0.1, h * 0.3, w * x + h * 0.1, h * 0.5), fill=(250, 210, 170))
            d.rounded_rectangle((w * x - h * 0.14, h * 0.48, w * x + h * 0.14, h * 0.76), 14, fill=c)
            d.line((w * x, h * 0.54, w * x + side * h * 0.34, h * 0.48), fill=(250, 210, 170), width=26)
            d.line((w * x, h * 0.74, w * x - side * h * 0.16, h * 0.96), fill=c, width=30)
            d.line((w * x, h * 0.74, w * x + side * h * 0.14, h * 0.96), fill=c, width=30)
        d.rectangle((w * 0.05, h * 0.06, w * 0.46, h * 0.13), fill=(255, 230, 60))
        d.rectangle((w * 0.54, h * 0.06, w * 0.86, h * 0.13), fill=(255, 230, 60))
    return im


def noren(r, i):
    """Cloth curtain above a door, drawn as one wide piece."""
    base, ink = [((26, 38, 84), (240, 238, 230)), ((150, 20, 24), (250, 240, 220)), ((236, 228, 210), (30, 26, 26)), ((64, 40, 26), (240, 226, 200))][i]
    im, d = canvas(512, 200, base)
    w, h = im.size
    if i == 0:
        for k in range(20):
            for row in range(3):
                x, y = w * (k + 0.5 * (row % 2)) / 19, h * (0.9 + row * 0.09)
                for q in (0.05, 0.035, 0.02):
                    d.ellipse((x - w * q * 0.55, y - w * q * 0.55, x + w * q * 0.55, y + w * q * 0.55), outline=ink, width=5)
    elif i == 1:
        d.rectangle((0, h * 0.86, w, h * 0.9), fill=ink)
    words = ["らーめん", "居酒屋", "すし処", "おでん"][i]
    n = len(words)
    for k, c in enumerate(words):
        x0, x1 = w * k / n, w * (k + 1) / n
        if i == 1:
            d.ellipse(((x0 + x1) / 2 - h * 0.36, h * 0.1, (x0 + x1) / 2 + h * 0.36, h * 0.82), fill=ink)
        write(d, (x0 + w * 0.02, h * 0.16, x1 - w * 0.02, h * 0.78), c, ["brush", "serif", "serif", "brush"][i], base if i == 1 else ink)
    weave = np.asarray(im, "f4") * (1 + 0.05 * np.random.default_rng(i).standard_normal((h, w, 1)))
    return Image.fromarray(np.clip(weave, 0, 255).astype("u1"))


def shutter(r, i):
    """A closed roller shutter, square. The slats themselves are geometry."""
    base = [(150, 152, 150), (112, 124, 128), (168, 160, 142), (96, 98, 104)][i]
    im, d = canvas(512, 344, base)
    w, h = im.size
    grime = Image.fromarray((np.random.default_rng(i).random((12, 40)) * 255).astype("u1")).resize((w, h), Image.Resampling.BICUBIC)
    im.paste(mix(base, (30, 26, 22), 0.6), (0, 0, w, h), grime.point(lambda v: int(max(0, v - 110) * 0.8)))
    for _ in range(26):
        x, y = r.random() * w, r.random() * h * 0.5
        d.line((x, y, x + r.uniform(-4, 4), y + r.uniform(0.1, 0.5) * h), fill=mix(base, (70, 50, 36), 0.5), width=r.randint(2, 7))

    def tag(words, center, size, name, fill, edge, turn):
        """Spray paint: a wide outline, the filling and a soft edge around it."""
        n = len(words)
        layer = Image.new("RGBA", (int(size * (n + 1.5)), int(size * 2.2)))
        q = ImageDraw.Draw(layer)
        f = font(name if words.isascii() or name not in LATIN else "wild", int(size))
        middle = (layer.width / 2, layer.height / 2)
        q.text(middle, words, font=f, anchor="mm", fill=edge, stroke_width=int(size * 0.16), stroke_fill=edge)
        q.text((middle[0], middle[1] - size * 0.02), words, font=f, anchor="mm", fill=fill, stroke_width=int(size * 0.05), stroke_fill=(250, 250, 250))
        q.text((middle[0], middle[1] - size * 0.02), words, font=f, anchor="mm", fill=fill)
        bright = Image.new("L", layer.size)
        ImageDraw.Draw(bright).text((middle[0], middle[1] - size * 0.02), words, font=f, anchor="mm", fill=255)
        fade = Image.linear_gradient("L").resize(layer.size)
        light = Image.new("RGBA", layer.size, mix(fill, (255, 255, 255), 0.7) + (255,))
        layer.paste(light, (0, 0), ImageChops.multiply(bright, ImageChops.invert(fade).point(lambda v: max(0, v - 90))))
        layer = layer.rotate(turn, expand=True, resample=Image.Resampling.BICUBIC)
        mist = layer.filter(ImageFilter.GaussianBlur(size * 0.12))
        at = (int(center[0] - layer.width / 2), int(center[1] - layer.height / 2))
        im.paste(mist, at, mist.getchannel("A").point(lambda v: v // 3))
        im.paste(layer, at, layer)

    if i < 3:
        tag(["YORU", "夜光", "ZEM9"][i], (w * 0.5, h * 0.52), h * 0.42, ["wide", "wild", "wide"][i], [(255, 40, 130), (40, 220, 200), (250, 190, 30)][i], [(30, 10, 60), (20, 20, 40), (120, 10, 20)][i], r.uniform(-7, 7))
        for words, x, y, s in (("oto", 0.14, 0.86, 0.13), ("霧", 0.87, 0.2, 0.2), ("RAT", 0.86, 0.84, 0.12), ("☂", 0.12, 0.18, 0.15)):
            if words == "☂":
                d.arc((w * 0.06, h * 0.1, w * 0.18, h * 0.34), 180, 360, fill=(30, 30, 40), width=12)
                d.line((w * 0.12, h * 0.1, w * 0.12, h * 0.36), fill=(30, 30, 40), width=10)
            else:
                write(d, (w * x - h * s, h * (y - s / 2), w * x + h * s, h * (y + s / 2)), words, "marker", rgb(r.random(), 0.9, r.choice([0.2, 0.9])))
        for _ in range(9):
            x, y = w * r.uniform(0.25, 0.75), h * r.uniform(0.55, 0.7)
            d.line((x, y, x, y + h * r.uniform(0.05, 0.25)), fill=[(255, 40, 130), (40, 220, 200), (250, 190, 30)][i], width=5)
    else:
        d.rectangle((w * 0.38, h * 0.28, w * 0.62, h * 0.66), fill=(246, 244, 236))
        write(d, (w * 0.4, h * 0.31, w * 0.6, h * 0.44), "本日休業", "black", (30, 30, 34))
        small_print(d, (w * 0.41, h * 0.47, w * 0.59, h * 0.63), r, (60, 60, 64), 4)
        write(d, (w * 0.05, h * 0.74, w * 0.3, h * 0.92), "NAZO", "marker", (30, 60, 180))
    return im


# ---- Names ----

def upright_field(words, name="noto", size=50, margin=8):
    """The same as field() for a word whose letters stand below each other"""
    scale = 4
    big, m = size * scale, margin * scale
    im = Image.new("L", (big + 2 * m, int(big * 1.04 * len(words)) + 2 * m))
    write(ImageDraw.Draw(im), (m, m, im.width - m, im.height - m), words, name, 255, upright=True)
    return distance_field(im, m, scale)


def distance_field(im, reach, scale):
    inside = np.asarray(im) > 127
    distance = distance_transform_edt(inside) - distance_transform_edt(~inside)
    out = Image.fromarray((np.clip(0.5 + distance / (2 * reach), 0, 1) * 255).astype("u1"))
    return out.resize((im.width // scale, im.height // scale), Image.Resampling.BOX)


def field(words, small, name, height=80, margin=8):
    """A name as a distance field: 0.5 on the edge, 0 or 1 at `margin` pixels from it. small is a second line below."""
    scale = 4
    big = height * scale
    f = ImageFont.truetype(names.font(name), int(big * (0.62 if small else 0.86)))
    if name == "noto":
        f.set_variation_by_axes([900])
    a = f.getbbox(words)
    width = a[2] - a[0]
    m = margin * scale
    space = max(0, int(width * 0.02))
    im = Image.new("L", (width + space + 2 * m, big + 2 * m))
    d = ImageDraw.Draw(im)
    top = m + big * (0.34 if small else 0.5)
    d.text((im.width / 2, top - (a[1] + a[3]) / 2), words, font=f, fill=255, anchor="ma")
    if small:
        low = (m, m + big * 0.76, im.width - m, m + big * 0.96)
        write(d, low, small.upper(), "narrow", 255)
    return distance_field(im, m, scale)


# Running text for LED signs. Up to 42 letters of 48 pixels fill the width of the picture, so it repeats without a seam.
TICKERS = ["本日の天気　雨　　明日の天気　雨　　明後日の天気　雨　　傘の忘れ物が増えています　　",
           "年末大売出し　　　雨の日は全品２割引　　　レジ袋は有料です　　　終電は待ちません　　",
           "新台入荷　　ハイスコア９９９９９９０　　景品は毎晩入れ替え　　ＧＡＭＥ　ＳＴＡＲＴ　"]
TICKER = 63  # pixels, height of one line: 21 lamps of 3 pixels


def make_names():
    """All shop names and some general words, packed into the red and the green channel of one picture.
    The left edge of names in the green channel is moved by the width of the picture, so that one number tells the channel."""
    items = [(b.id, b.japanese, b.latin if b.latin.isascii() and len(b.latin) < 26 else "", b.font) for b in names.BRANDS if b.kind in SIGN_KINDS]
    items += [(f"{kind}/{i}", word, "", "noto") for kind in SIGN_KINDS for i, word in enumerate(names.WORDS[kind][:3])]
    pictures = [(key, field(words, small, name)) for key, words, small, name in items]
    for n, kind in enumerate(SIGN_KINDS):
        upright = [w for w in names.WORDS[kind] if 1 < len(w) < 8][:2]
        pictures += [(f"{kind}|{i}", upright_field(word, ("black", "poster", "wild", "round", "brush")[(n + i) % 5])) for i, word in enumerate(upright)]
    pictures.sort(key=lambda q: (-q[1].height, -q[1].width, q[0]))
    sheets, cells, free = [Image.new("L", (SIZE, SIZE)) for _ in range(2)], {}, []
    for key, im in pictures:
        # The first row with room for it, else a new row
        row = next((f for f in free if f[2] + im.width <= SIZE and im.height <= f[3]), None)
        if row is None:
            sheet = 0 if sum(f[3] for f in free if f[0] == 0) + im.height <= SIZE else 1
            y = sum(f[3] for f in free if f[0] == sheet)
            if y + im.height > SIZE:
                raise RuntimeError(f"No room for the name {key}")
            row = [sheet, y, 0, im.height]
            free.append(row)
        if row[0] == 1 and row[1] + im.height > SIZE - 200:
            raise RuntimeError("The names run into the running text")
        sheets[row[0]].paste(im, (row[2], row[1]))
        left = row[2] + row[0] * SIZE
        cells[key] = [left, row[1], left + im.width, row[1] + im.height]
        row[2] += im.width
    print(len(pictures), "names, rows end at", [sum(f[3] for f in free if f[0] == k) for k in (0, 1)])
    draw = ImageDraw.Draw(sheets[1])
    draw.fontmode = "1"  # hard pixels
    tickers = []
    for i, words in enumerate(TICKERS):
        y = (SIZE - TICKER * (len(TICKERS) - i)) // 3 * 3
        draw.text((0, y + 48), words, 255, ImageFont.truetype(names.font("dot"), 48), "ls")
        tickers.append([y, y + TICKER])
    # Unreal keeps only red and green in this format
    return Image.merge("RGB", (sheets[0], sheets[1], Image.new("L", (SIZE, SIZE), 255))), cells, tickers


def make_goods():
    r = random.Random(41)
    s = Sheet()
    for i in range(25):
        s.put("bottle", bottle(r, i))
    s.new_row()
    for i in range(28):
        s.put("can", can(r, i))
    s.new_row()
    for i in range(17):
        s.put("bag", bag(r, i))
    s.new_row()
    for i in range(18):
        s.put("cup", cup(r, i))
    s.new_row()
    for i in range(16):
        s.put("flatbox", box(r, i, 128, 88))
    s.new_row()
    for i in range(25):
        s.put("tallbox", box(r, i + 7, 80, 128))
    s.new_row()
    for i in range(8):
        s.put("bento", bento(r, i))
    for i in range(8):
        s.put("riceball", riceball(r, i))
    s.new_row()
    for i in range(18):
        s.put("magazine", magazine(r, i))
    s.new_row()
    for i in range(14):
        s.put("record", record(r, i))
    s.new_row()
    for i in range(16):
        s.put("spirit", spirit(r, i))
    for i in range(9):
        s.put("flag", flag(r, i))
    s.new_row()
    for i in range(6):
        s.put("washer", washer(r, i))
    for i in range(10):
        s.put("capsules", capsule_machine(r, i))
    s.new_row()
    for i in range(4):
        s.put("spines", spines(r))
    s.new_row()
    for i in range(16):
        s.put("card", price_card(r, i))
    s.new_row()
    for i in range(6):
        s.put("panel", machine_panel(r, i))
    for i in range(14):
        s.put("phone", phone(r, i))
    s.new_row()
    for i in range(8):
        s.put("strip", price_strip(r))
    print("goods end at", s.y + s.row)
    return s


def make_prints():
    r = random.Random(97)
    s = Sheet()
    for i in range(18):
        s.put("poster", poster(r, i))
    s.new_row()
    for i in range(4):
        s.put("menu", menu(r, i))
    s.new_row()
    for i in range(7):
        s.put("board", board(r, i))
    for i in range(3):
        s.put("vending", vending(r, i))
    s.new_row()
    for i in range(16):
        s.put("screen", screen(r, i))
    s.new_row()
    for i in range(4):
        s.put("noren", noren(r, i))
    s.new_row()
    for i in range(4):
        s.put("shutter", shutter(r, i))
    print("prints end at", s.y + s.row)
    return s


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    goods, prints = make_goods(), make_prints()
    goods.image.save(OUT / "goods.png")
    prints.image.save(OUT / "prints.png")
    picture, cells, tickers = make_names()
    picture.save(OUT / "names.png")
    (OUT / "cells.json").write_text(json.dumps({"goods": goods.cells, "prints": prints.cells, "names": cells, "tickers": tickers}))


if __name__ == "__main__":
    main()
