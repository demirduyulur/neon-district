"""Copies the fonts of the menus and the HUD into Content/Fonts, each with its license. The game loads them by file name.

    ~/UnrealProjects/neon-assets/tools/venv/bin/python Tools/interface/make_fonts.py

Unreal always shows the lightest style of a variable font, so Teko and Noto Sans JP are saved in one fixed weight.
Noto Sans JP only keeps kana and the 3000 most common kanji. The license allows both, and both names stay free to use.
"""
import shutil
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

SOURCE = Path.home() / "UnrealProjects/neon-assets/fonts"
TARGET = Path(__file__).resolve().parents[2] / "Content/Fonts"


def fixed(source, target, weight, letters=None):
    font = instancer.instantiateVariableFont(TTFont(SOURCE / source), {"wght": weight})
    if letters:
        options = subset.Options(layout_features=["kern", "palt", "vert"], name_IDs=["*"], notdef_outline=True)
        cutter = subset.Subsetter(options)
        cutter.populate(unicodes=letters)
        cutter.subset(font)
    font.save(TARGET / target)


def common_japanese():
    """Latin, kana, punctuation and the kanji of level 1 of the Japanese character standard."""
    letters = set(range(0x20, 0x7F)) | set(range(0xA0, 0x100)) | set(range(0x2010, 0x2040)) | set(range(0x3000, 0x3100)) | set(range(0xFF00, 0xFFA0)) | set(range(0x2190, 0x2194))
    for row in range(16, 48):
        for cell in range(1, 95):
            try:
                letters.add(ord(bytes((0xA0 + row, 0xA0 + cell)).decode("euc_jp")))
            except UnicodeDecodeError:
                pass  # The last row isn't full.
    return letters | {ord(c) for c in "霧傘狐嘘蛸"}


if __name__ == "__main__":
    TARGET.mkdir(parents=True, exist_ok=True)
    fixed("teko_Teko[wght].ttf", "Teko-Medium.ttf", 500)
    fixed("teko_Teko[wght].ttf", "Teko-Bold.ttf", 700)
    fixed("notosansjp_NotoSansJP[wght].ttf", "NotoSansJP-Bold.ttf", 700, common_japanese())
    for source, target in (("rajdhani_Rajdhani-SemiBold.ttf", "Rajdhani-SemiBold.ttf"), ("rajdhani_Rajdhani-Bold.ttf", "Rajdhani-Bold.ttf"),
                           ("delagothicone_DelaGothicOne-Regular.ttf", "DelaGothicOne-Regular.ttf")):
        shutil.copyfile(SOURCE / source, TARGET / target)
    for family, name in (("teko", "Teko"), ("rajdhani", "Rajdhani"), ("delagothicone", "DelaGothicOne"), ("notosansjp", "NotoSansJP")):
        shutil.copyfile(SOURCE / f"{family}_OFL.txt", TARGET / f"{name}-OFL.txt")
    for file in sorted(TARGET.iterdir()):
        print(file.name, file.stat().st_size // 1024, "KB")
