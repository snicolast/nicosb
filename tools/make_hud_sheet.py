"""The race HUD's sheet of letters, digits and panels for HD HUD (src/runtime/texture_pack.h):
the game's 256 x 256 texture 6f0061d381645e48, drawn again 4 times larger with every piece in
the box the game's has (the game takes each from its place in the sheet: the gear's letter, the
position, the laps and the times are made of these). Nothing of the game's is copied: the boxes
were measured on the texture SPB_TEXTURE_DUMP writes, and each piece is drawn here.

  big      chrome italic capitals and digits (the gear's letter, POS 1/6, LAP 1/3)
  medium   the same smaller, small the smallest (digits and K L M N O P)
  panels   RADAR and LAST / BEST with their frames, MIN and Mph, the black box and the
           frame pieces the HUD's boxes are made of

Each track has its own copy of the sheet, with its own hash: the same but for the marks (' : ! " ?
; ,), moved in some tracks (a few pixels, or to another mark's place), and the game takes them
from where they are in that track's copy. SHEETS lists every track's copy.

  python tools/make_hud_sheet.py
writes textures/hud/<hash>.png for each of SHEETS. Needs Pillow, and Windows' Arial Bold Italic.
"""
import math
import os

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT = os.path.join(ROOT, "textures", "hud")
FONT = os.path.join(os.environ.get("WINDIR", "C:\\Windows"), "Fonts", "arialbi.ttf")
SIZE = 256
S = 4               # picture pixels per texture pixel
SS = 3              # supersampling while drawing
K = S * SS

# Each piece: its character and its box in the game's sheet (x0, y0, x1, y1, texture pixels)
BIG = [
    ("1", 17, 1, 27, 17), ("2", 28, 1, 44, 17), ("3", 45, 1, 60, 18), ("4", 61, 1, 76, 17),
    ("5", 77, 1, 92, 18), ("6", 93, 1, 107, 18), ("7", 109, 1, 122, 17), ("8", 123, 1, 138, 18),
    ("9", 139, 1, 154, 18), ("A", 155, 1, 173, 17), ("B", 174, 1, 190, 17), ("C", 191, 1, 207, 18),
    ("D", 208, 1, 225, 17), ("E", 226, 1, 242, 17), ("I", 243, 1, 251, 17), ("-", 251, 7, 256, 10),
    ("F", 1, 19, 17, 35), ("G", 18, 18, 36, 36), ("H", 37, 19, 55, 35), ("J", 56, 19, 71, 36),
    ("K", 71, 19, 90, 35), ("L", 91, 19, 104, 35), ("M", 105, 19, 128, 35), ("N", 129, 19, 149, 35),
    ("O", 150, 18, 168, 36), ("P", 169, 19, 186, 35), ("Q", 187, 18, 205, 36), ("R", 205, 19, 222, 35),
    ("S", 223, 18, 239, 36), ("T", 240, 19, 256, 35),
    ("U", 1, 37, 19, 54), ("V", 20, 37, 37, 53), ("W", 38, 37, 61, 53), ("X", 62, 37, 83, 53),
    ("Z", 84, 37, 100, 53), ("/", 100, 36, 112, 54), ("Y", 121, 37, 138, 53), ("$", 139, 36, 153, 57),
    ("0", 136, 83, 151, 99),
]
MEDIUM = [
    ("A", 10, 55, 24, 67), ("B", 25, 55, 37, 67), ("C", 38, 55, 50, 68), ("D", 51, 55, 64, 67),
    ("E", 65, 55, 77, 67), ("F", 78, 55, 89, 67), ("G", 90, 55, 103, 68), ("H", 104, 55, 117, 67),
    ("I", 118, 55, 124, 67), ("J", 125, 55, 136, 68),
    ("Q", 1, 69, 14, 82), ("R", 15, 69, 27, 81), ("S", 28, 69, 39, 82), ("T", 40, 69, 52, 81),
    ("U", 53, 69, 66, 82), ("V", 67, 69, 80, 81), ("W", 81, 69, 97, 81), ("X", 98, 69, 113, 81),
    ("Y", 114, 69, 126, 81), ("Z", 127, 69, 140, 81), ("+", 141, 73, 150, 81),
]
SMALL = [
    ("1", 166, 38, 174, 49), ("2", 175, 37, 186, 49), ("3", 187, 37, 198, 50), ("4", 199, 38, 209, 49),
    ("5", 210, 38, 221, 50), ("6", 222, 37, 233, 50), ("7", 234, 38, 244, 49), ("8", 245, 37, 256, 50),
    ("9", 245, 51, 256, 64), ("0", 245, 65, 256, 78),
    ("K", 155, 51, 169, 63), ("L", 170, 51, 179, 63), ("M", 180, 51, 197, 63), ("N", 198, 51, 213, 63),
    ("O", 214, 51, 227, 64), ("P", 228, 51, 240, 63),
    ("%", 192, 64, 203, 82), ("%", 208, 64, 218, 78),
]
# the times' marks and the rest, where California's copy has them (the one under the colon is a
# full stop: it was drawn as a second colon until 2026-12-10)
MARKS = [
    ("'", 195, 97, 200, 103), (":", 203, 97, 210, 112), ("!", 214, 97, 222, 115), ('"', 225, 97, 233, 104),
    ("?", 186, 114, 197, 131), (".", 204, 125, 208, 129), (";", 213, 116, 220, 131), (",", 227, 124, 233, 131),
]
# Each track's copy of the sheet: its hash and how far from California's each of MARKS is, in
# pixels right, or (right, down) (measured on the copies SPB_TEXTURE_DUMP writes: where each
# mark's pixels are the same as California's)
SHEETS = {
    "6f0061d381645e48": (0, 0, 0, 0, 0, 0, 0, 0),           # California
    "55fd63bfa1bd62f0": (0, -1, -2, -3, 0, -2, 0, -2),      # Mexico
    "5cd3303257034950": (0, -1, 0, 0, 6, 1, 2, 0),          # Louisiana
    "205f3ef0d7ee1628": (0, 0, -2, 0, 4, 0, 0, -4),         # Nevada
    "6f7362a63880bc34": (0, 11, -10, -2, (12, 2), (7, 2), (8, 2), (-44, 2)),   # New York City
    "faa2d868b10f3988": (0, 0, 0, 0, 2, -2, -2, -4),        # Canada
    "537ff8b78ab8119c": (0, 0, 0, (-38, 18), 16, (24, -18), 2, -2),          # Colorado
}
# The rectangles the game takes pieces from, where they are not their boxes above (texture
# pixels; logged in a race). Its u and v are these over 255 of the 256 texture, so it shows texels
# x * 256 / 255: past a piece's box at one side and short of it at the other, which cut the
# outline off the digits' right and the %'s left (Sergi 2026-12-06)
SEEN = {
    (17, 1, 27, 17): (16, 0, 26, 17), (28, 1, 44, 17): (27, 0, 43, 17), (45, 1, 60, 18): (44, 0, 59, 17),
    (61, 1, 76, 17): (60, 0, 75, 17), (77, 1, 92, 18): (76, 0, 91, 17), (93, 1, 107, 18): (92, 0, 106, 17),
    (109, 1, 122, 17): (107, 0, 121, 17), (123, 1, 138, 18): (122, 0, 137, 17), (139, 1, 154, 18): (138, 0, 153, 17),
    (136, 83, 151, 99): (135, 82, 150, 99), (100, 36, 112, 54): (100, 36, 111, 53), (129, 19, 149, 35): (128, 18, 148, 35),
    (141, 73, 150, 81): (140, 68, 149, 81), (203, 97, 210, 112): (202, 96, 209, 113), (192, 64, 203, 82): (192, 64, 203, 81),
}


def shown(b, dx=0, dy=0):
    """The part of box b, moved dx pixels right and dy down, the game shows (texels): in what it
    takes, as SEEN has it (moved as much); for a piece not seen, inside both what the digits' would
    be (a pixel up and left) and what the %'s would be."""
    g = SEEN.get(tuple(b))
    x0, y0, x1, y1 = b[0] + dx, b[1] + dy, b[2] + dx, b[3] + dy
    f = 256 / 255
    if g:
        g = (g[0] + dx, g[1] + dy, g[2] + dx, g[3] + dy)
        return max(x0, g[0] * f), max(y0, g[1] * f), min(x1, g[2] * f), min(y1, g[3] * f)
    return max(x0, x0 * f), max(y0, y0 * f), min(x1, (x1 - 1) * f), min(y1, (y1 - 1) * f)


# The panels, each the whole of what the game takes for it (its track files' rectangles of the
# sheet): RADAR and LAST / BEST one right under the other. They were drawn 5 pixels taller and
# lower, so the game, which takes LAST / BEST from y 128, showed RADAR's bottom frame over it, and
# RADAR without it (Sergi 2026-12-31)
RADAR, LAST_BEST = (0, 82, 134, 128), (0, 128, 134, 174)
MIN, MPH = (135, 100, 181, 116), (135, 116, 167, 132)

GOLD = [   # the panels' words
    ("RADAR", 27, 87, 101, 103), ("Kmh", 77, 109, 108, 120),
    ("LAST", 9, 137, 51, 150), ("BEST", 9, 154, 50, 167), ("Kmh", 93, 138, 124, 149), ("Kmh", 94, 155, 125, 166),
    ("MIN", 137, 102, 170, 114), ("Mph", 138, 119, 166.5, 131.5),
]


def box(x0, y0, x1, y1):
    return [x0 * K, y0 * K, x1 * K, y1 * K]


def ink(text, height_px):
    """text in white on a black mask, cut to its ink."""
    font = ImageFont.truetype(FONT, height_px)
    l, t, r, b = font.getbbox(text)
    m = Image.new("L", (r - l + 4, b - t + 4), 0)
    ImageDraw.Draw(m).text((2 - l, 2 - t), text, font=font, fill=255)
    return m.crop(m.getbbox())


def gradient(w, h, stops):
    """A vertical gradient through (fraction, (r, g, b)) stops."""
    g = Image.new("RGBA", (w, h))
    d = ImageDraw.Draw(g)
    for y in range(h):
        f = y / max(1, h - 1)
        for (f0, c0), (f1, c1) in zip(stops, stops[1:]):
            if f0 <= f <= f1:
                k = (f - f0) / max(1e-6, f1 - f0)
                d.line([(0, y), (w, y)], fill=tuple(int(a + (b - a) * k) for a, b in zip(c0, c1)) + (255,))
                break
    return g


CHROME = [(0, (250, 250, 250)), (0.42, (196, 196, 200)), (0.5, (96, 96, 104)), (0.62, (150, 150, 156)), (1, (236, 236, 240))]
GOLD_STOPS = [(0, (255, 240, 120)), (0.45, (246, 196, 18)), (0.55, (176, 120, 0)), (1, (250, 214, 60))]


def letter(sheet, text, b, stops, outline):
    """text fitted to box b (texture pixels, maybe fractions), filled with stops, outlined outline
    texture pixels in black."""
    x0, y0, x1, y1 = (round(v * K) for v in b)
    w, h = x1 - x0, y1 - y0
    o = int(outline * K)
    m = ink(text, 4 * h).resize((max(1, w - 2 * o), max(1, h - 2 * o)), Image.LANCZOS)
    mask = Image.new("L", (w, h), 0)
    mask.paste(m, (o, o))
    edge = mask.filter(ImageFilter.MaxFilter(2 * o + 1)) if o else mask
    piece = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    piece.paste(Image.new("RGBA", (w, h), (12, 12, 14, 255)), (0, 0), edge)
    piece.paste(gradient(w, h, stops), (0, 0), mask)
    sheet.alpha_composite(piece, (x0, y0))


class Panel:
    """A box with a straight left side and its right corners rounded, as ellipses: x0..x1,
    y0..y1 in texture pixels (a side past the texture is open: it goes on in the next piece);
    tr and br are the corners' (rx, ry), or None."""

    def __init__(self, x0, y0, x1, y1, tr=None, br=None):
        self.x0, self.y0, self.x1, self.y1, self.tr, self.br = x0, y0, x1, y1, tr, br

    def outline(self, inset):
        """The outline inset texture pixels inside, as points in picture pixels."""
        x0, y0, x1, y1 = self.x0 + inset, self.y0 + inset, self.x1 - inset, self.y1 - inset
        pts = [(x0, y0)]
        if self.tr:
            rx, ry = self.tr
            cx, cy = self.x1 - rx, self.y0 + ry
            pts += [(cx + (rx - inset) * math.cos(a), cy - (ry - inset) * math.sin(a))
                    for a in (math.radians(90 - i * 90 / 32) for i in range(33))]
        else:
            pts.append((x1, y0))
        if self.br:
            rx, ry = self.br
            cx, cy = self.x1 - rx, self.y1 - ry
            pts += [(cx + (rx - inset) * math.cos(a), cy + (ry - inset) * math.sin(a))
                    for a in (math.radians(i * 90 / 32) for i in range(33))]
        else:
            pts.append((x1, y1))
        pts.append((x0, y1))
        return [(x * K, y * K) for x, y in pts]

    def normal(self, x, y):
        """The way the frame faces at (x, y): (nx, ny)."""
        for c, below in ((self.tr, False), (self.br, True)):
            if not c:
                continue
            rx, ry = c
            cx, cy = self.x1 - rx, (self.y1 - ry) if below else (self.y0 + ry)
            if x > cx and (y > cy if below else y < cy):
                nx, ny = (x - cx) / (rx * rx), (y - cy) / (ry * ry)
                n = math.hypot(nx, ny) or 1
                return nx / n, ny / n
        sides = ((x - self.x0, (-1, 0)), (y - self.y0, (0, -1)), (self.x1 - x, (1, 0)), (self.y1 - y, (0, 1)))
        return min(sides)[1]


def frame(w, h, panel, width, fill=(0, 0, 0, 255), layers=12):
    """The panel filled with fill (None: left clear) and its metal frame round it, width texture
    pixels: a tube, light along its middle; its sides catch more light than its top and bottom
    (as the game's). w x h texture pixels, the panel's coordinates in them."""
    depth = Image.new("L", (w * K, h * K), 0)
    d = ImageDraw.Draw(depth)
    for k in range(layers):
        d.polygon(panel.outline(width * k / layers), fill=k + 1)
    d.polygon(panel.outline(width), fill=layers + 1)
    img = Image.new("RGBA", depth.size, (0, 0, 0, 0))
    src, dst = depth.load(), img.load()
    for py in range(depth.height):
        for px in range(depth.width):
            v = src[px, py]
            if not v:
                continue
            if v > layers:
                if fill:
                    dst[px, py] = fill
                continue
            t = (v - 0.5) / layers
            nx, ny = panel.normal(px / K, py / K)
            f = abs(nx) + (1 - abs(nx)) * (0.46 if ny < 0 else 0.6)
            p = (0.2 + 0.8 * math.exp(-((t - 0.42) / 0.24) ** 2)) * f
            dst[px, py] = (int(205 * p), int(185 * p), int(168 * p), 255)
    return img


def metal(d, xy, width, radius, corners):
    """A metal frame: dark, light and dark again across its width."""
    x0, y0, x1, y1 = xy
    for i, v in enumerate((40, 92, 150, 104, 52)):
        inset = i * width / 5
        d.rounded_rectangle([(x0 + inset) * K, (y0 + inset) * K, (x1 - inset) * K, (y1 - inset) * K],
                            radius=max(1, (radius - inset)) * K, outline=(v, v - 2, v - 10, 255),
                            width=max(1, int(width / 5 * K) + 1), corners=corners)


def panels(sheet):
    d = ImageDraw.Draw(sheet)
    # RADAR, and LAST / BEST: black, a metal frame, the right side rounded
    for b in (RADAR, LAST_BEST):
        d.rounded_rectangle(box(*b), radius=16 * K, fill=(0, 0, 0, 255), corners=(False, True, True, False))
        metal(d, b, 5, 16, (False, True, True, False))
    # MIN and Mph on black
    d.rectangle(box(*MIN), fill=(0, 0, 0, 255))
    d.rectangle(box(*MPH), fill=(0, 0, 0, 255))
    # the black box with rounded ends, and the frame pieces the HUD's boxes are made of
    d.rounded_rectangle(box(5, 180, 196, 255), radius=14 * K, fill=(0, 0, 0, 255))
    # (the minimap's box takes its sides from the first: its left side is at x 234, 5 wide, its
    # corners 25 round; they met POS and LAP's frames 2 pixels off, Sergi 2026-12-05)
    left = frame(23, 88, Panel(-40, 8, 22, 88, tr=(25, 25), br=(25, 25)), 5, fill=None)   # (drawn as ")")
    sheet.alpha_composite(left.transpose(Image.FLIP_LEFT_RIGHT), (233 * K, 88 * K))
    right = frame(48, 80, Panel(-60, 0, 48, 79.5, tr=(16, 26), br=(16, 27.5)), 4, fill=None)
    sheet.alpha_composite(right, (208 * K, 176 * K))


def main():
    sheet = Image.new("RGBA", (SIZE * K, SIZE * K), (0, 0, 0, 0))
    panels(sheet)
    for c, *b in BIG:
        letter(sheet, c, shown(b), CHROME, 1.0)
    for c, *b in MEDIUM:
        letter(sheet, c, shown(b), CHROME, 0.8)
    for c, *b in SMALL:
        letter(sheet, c, shown(b), CHROME, 0.7)
    d = ImageDraw.Draw(sheet)
    # the bar and the two dots under the small digits
    sheet.alpha_composite(gradient(32 * K, 7 * K, [(0, (120, 120, 120)), (0.5, (246, 246, 246)), (1, (110, 110, 110))]), (160 * K, 64 * K))
    d.ellipse(box(160, 72, 168, 80), fill=(20, 110, 240, 255))
    d.ellipse(box(160, 80, 168, 88), fill=(244, 196, 20, 255))
    for word, *b in GOLD:
        letter(sheet, word, b, GOLD_STOPS, 0.8)
    os.makedirs(OUT, exist_ok=True)
    for name, moves in SHEETS.items():
        copy = sheet.copy()
        for (c, *b), move in zip(MARKS, moves):
            letter(copy, c, shown(b, *(move if isinstance(move, tuple) else (move, 0))), CHROME, 0.7)
        path = os.path.join(OUT, name + ".png")
        copy.resize((SIZE * S, SIZE * S), Image.LANCZOS).save(path)
        print(path)


if __name__ == "__main__":
    main()
