"""The race HUD's labelled panels for HD HUD (src/runtime/texture_pack.h), drawn 4 times larger
than the game's textures they replace: the box with CHECKPOINT, and the top and bottom of the
minimap's box with POS and LAP and its sides (the game writes the numbers next to them with the sheet of
tools/make_hud_sheet.py). Nothing of the game's is copied: the outlines, the frames' widths and
the words' boxes were measured on the textures SPB_TEXTURE_DUMP writes, and each is drawn here.

  python tools/make_hud_panels.py
writes textures/hud/<hash>.png, the hash being the replaced texture's. Needs Pillow, and
Windows' Arial Bold Italic (as make_hud_sheet.py).
"""
import os
import sys

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_hud_sheet as sheet  # noqa: E402  (its letters, in its scale)

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT = os.path.join(ROOT, "textures", "hud")
S, K = sheet.S, sheet.K

# The textures replaced (texture_pack.h's hash of each)
POS = "a73b798b9c73eabc"         # 128 x 32, the minimap box's top
LAP = "9013b6670d5338ce"         # 128 x 32, its bottom
SIDES = "2f4963d233982cc4"       # 128 x 16, its sides, stretched between them
CHECKPOINT = "d082329b3494e004"  # 128 x 64


def divider(img, x0, x1, y):
    """The thin bar across the minimap's box, 3 texture pixels high from y."""
    bar = sheet.gradient((x1 - x0) * K, 3 * K, [(0, (58, 58, 58)), (0.45, (92, 92, 92)), (1, (24, 24, 24))])
    img.alpha_composite(bar, (x0 * K, y * K))


def finish(img, w, h, name):
    out = img.resize((w * S, h * S), Image.LANCZOS)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, name + ".png")
    out.save(path)
    print(path)


def pos():
    # the top of the minimap's box: its frame goes on down into the box's sides
    img = sheet.frame(128, 32, sheet.Panel(0, 0, 119, 40, tr=(16, 22)), 4.5)
    divider(img, 10, 111, 28)
    sheet.letter(img, "POS", (14, 12, 47, 23), sheet.GOLD_STOPS, 0.8)
    finish(img, 128, 32, POS)


def lap():
    # its bottom, the sides coming down from above
    img = sheet.frame(128, 32, sheet.Panel(0, -10, 119, 32, br=(15, 23.5)), 4.5)
    divider(img, 10, 112, 2)
    sheet.letter(img, "LAP", (15, 10, 46, 21), sheet.GOLD_STOPS, 0.8)
    finish(img, 128, 32, LAP)


def sides():
    # the frame's two sides with black inside them, and the minimap's place clear (x 13 to 109)
    img = sheet.frame(128, 16, sheet.Panel(0, -10, 119, 26), 4.5)
    img.paste((0, 0, 0, 0), (13 * K, 0, 109 * K, 16 * K))
    finish(img, 128, 16, SIDES)


def checkpoint():
    img = sheet.frame(128, 64, sheet.Panel(0, 0, 126.5, 46, tr=(20.5, 16), br=(20.5, 17)), 5)
    sheet.letter(img, "CHECKPOINT", (13, 8, 108, 18), sheet.GOLD_STOPS, 0.8)
    finish(img, 128, 64, CHECKPOINT)


if __name__ == "__main__":
    pos()
    lap()
    sides()
    checkpoint()
