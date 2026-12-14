"""The race HUD's signs for HD HUD (src/runtime/texture_pack.h), drawn 4 times larger than the
game's textures they replace:

  damage      the yellow diamonds by the damage percentages: the car's body and its tyres
  co-driver   the blue plate with the arrow of the next bend (the game turns it for bends the
              other way)
  WRONG WAY   the blue plate with WRONG WAY
  Mexico      its own: nine co-driver glyphs in gold on carved green stone, and its WRONG WAY
  the others  New York City, Nevada, Canada, Colorado and Louisiana: the same glyphs on their own
              plates, and their WRONG WAY

Nothing of the game's is copied: the outlines and the places of the pictures and the words were
measured on the textures SPB_TEXTURE_DUMP writes, and each is drawn here.

  python tools/make_hud_signs.py
writes textures/hud/<hash>.png, the hash being the replaced texture's. Needs Pillow, and
Windows' Arial Black and Arial Bold.

A track's co-driver pictures reach a texture only when the game shows them; the ones not seen yet
were found among the surfaces the game fills (Unlock), and their hashes worked out as the drawn
texture's: the colour key's magenta pixels clear.
"""
import math
import os
import random

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT = os.path.join(ROOT, "textures", "hud")
FONT = os.path.join(os.environ.get("WINDIR", "C:\\Windows"), "Fonts", "ariblk.ttf")
S = 4               # picture pixels per texture pixel
SS = 3              # supersampling while drawing
K = S * SS

# The textures replaced (texture_pack.h's hash of each)
DAMAGE_CAR = "30916ae6bb191976"     # 64 x 64
DAMAGE_TYRE = "0a055e72c5555941"    # 64 x 64
CO_DRIVER = "e7b5c10b14298210"      # 64 x 64, a bend to the right
WRONG_WAY = "55b3a2a2f45d73fa"      # 128 x 32


def big(pts):
    return [(x * K, y * K) for x, y in pts]


def finish(img, w, h, name):
    out = img.resize((w * S, h * S), Image.LANCZOS)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, name + ".png")
    out.save(path)
    print(path)


def gradient(size, c0, c1):
    """From c0 at the top left to c1 at the bottom right."""
    g = Image.new("L", (64, 64))
    g.putdata([min(255, (x + y) * 255 // 126) for y in range(64) for x in range(64)])
    a = Image.new("RGBA", size, c0)
    a.paste(Image.new("RGBA", size, c1), (0, 0), g.resize(size, Image.BILINEAR))
    return a


# --- the damage signs -----------------------------------------------------------------------

DIAMOND = [(32.75, 0.6), (63.2, 31.5), (32.75, 62.2), (0.8, 31.5)]   # top, right, bottom, left


def inset(poly, d):
    """The diamond's outline d texture pixels inside."""
    cx = sum(x for x, _ in poly) / len(poly)
    cy = sum(y for _, y in poly) / len(poly)
    (tx, ty), (rx, ry), (bx, by), (lx, ly) = poly
    sx, sy = (rx - lx) / 2, (by - ty) / 2
    k = d * math.hypot(sx, sy) / (sx * sy) if sx and sy else 0   # (a side's distance to it)
    return [(cx + (x - cx) * (1 - k), cy + (y - cy) * (1 - k)) for x, y in poly]


def diamond():
    """The yellow sign: a light rim, a dark groove inside it, and the yellow face."""
    img = Image.new("RGBA", (64 * K, 64 * K), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.polygon(big(DIAMOND), fill=(150, 116, 40, 255))
    d.polygon(big(inset(DIAMOND, 0.6)), fill=(244, 210, 52, 255))
    d.polygon(big(inset(DIAMOND, 1.7)), fill=(118, 92, 42, 255))
    face = Image.new("L", img.size, 0)
    ImageDraw.Draw(face).polygon(big(inset(DIAMOND, 2.7)), fill=255)
    img.paste(gradient(img.size, (255, 238, 118, 255), (232, 190, 22, 255)), (0, 0), face)
    return img


def smooth(pts, n=8):
    """A closed Catmull-Rom curve through pts."""
    out = []
    for i in range(len(pts)):
        p0, p1, p2, p3 = (pts[(i + k) % len(pts)] for k in (-1, 0, 1, 2))
        for j in range(n):
            t = j / n
            out.append(tuple(0.5 * (2 * b + (-a + c) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (-a + 3 * b - 3 * c + d) * t ** 3)
                             for a, b, c, d in zip(p0, p1, p2, p3)))
    return out


def car_sign():
    img = diamond()
    d = ImageDraw.Draw(img)
    black = (12, 10, 8, 255)
    # a fifties saloon from the side, its long bonnet to the left, its boot rounded,
    # the roof from x 30 to 43 (its outline measured on the game's sign; the first one drawn
    # here had a square nose and looked odd, Sergi 2026-12-05)
    body = [(8.2, 33.0), (9.4, 30.8), (11.2, 29.2), (13.6, 28.3), (18.0, 28.0), (22.4, 27.6), (24.6, 26.8),
            (26.4, 25.0), (28.4, 23.2), (30.6, 22.2), (36.4, 21.9), (42.2, 22.0), (44.0, 22.8), (45.6, 24.4),
            (47.4, 25.6), (49.6, 26.6), (51.6, 28.2), (53.0, 30.4), (53.6, 33.0), (52.8, 35.0), (48.0, 35.7),
            (30.0, 36.3), (14.0, 35.8), (9.6, 35.2)]
    d.polygon(big(smooth(body)), fill=black)
    for cx in (16.6, 44.6):
        d.ellipse(big([(cx - 3.1, 36.5 - 3.1), (cx + 3.1, 36.5 + 3.1)]), fill=black)
    yellow = (246, 206, 40, 255)
    for w in ([(27.6, 24.2), (35.4, 23.6), (35.4, 26.6), (26.2, 26.8)],
              [(36.6, 23.6), (41.4, 23.6), (41.4, 26.6), (36.6, 26.6)],
              [(42.4, 23.7), (43.4, 23.8), (45.0, 26.6), (42.4, 26.6)]):
        d.polygon(big(w), fill=yellow)
    finish(img, 64, 64, DAMAGE_CAR)


def tyre_sign():
    img = diamond()
    d = ImageDraw.Draw(img)
    # a tyre seen from a little to its left: its tread on the left, its wheel to the right
    d.ellipse(big([(16.8, 13.0), (44.4, 51.4)]), fill=(26, 26, 28, 255))
    tread = Image.new("RGBA", img.size, (0, 0, 0, 0))
    dt = ImageDraw.Draw(tread)
    for i in range(15):
        y = 15.5 + i * 2.4
        dt.line(big([(16.8, y), (21.6, y + 1.2)]), fill=(70, 70, 74, 255), width=int(0.7 * K))
    clip = Image.new("L", img.size, 0)
    ImageDraw.Draw(clip).ellipse(big([(17.0, 13.2), (44.2, 51.2)]), fill=255)
    img.paste(tread, (0, 0), ImageChops.multiply(tread.split()[3], clip))
    d.ellipse(big([(20.6, 13.6), (44.8, 50.8)]), fill=(52, 52, 56, 255))       # the sidewall
    d.ellipse(big([(21.6, 14.6), (43.8, 49.8)]), fill=(36, 36, 40, 255))
    rim = big([(26.2, 20.4), (42.4, 44.6)])
    d.ellipse(rim, fill=(110, 112, 118, 255))
    shine = Image.new("L", img.size, 0)
    ImageDraw.Draw(shine).ellipse(big([(27.2, 21.4), (41.4, 43.6)]), fill=255)
    img.paste(gradient(img.size, (236, 238, 242, 255), (126, 128, 136, 255)), (0, 0), shine)
    d.ellipse(big([(31.4, 28.6), (37.6, 36.8)]), fill=(150, 152, 160, 255))    # the hub
    d.ellipse(big([(32.3, 29.6), (36.7, 35.8)]), fill=(214, 216, 222, 255))
    for i in range(5):
        a = math.radians(90 + i * 72)
        x, y = 34.5 + 4.6 * math.cos(a), 32.7 - 6.6 * math.sin(a)
        d.ellipse(big([(x - 0.9, y - 0.9), (x + 0.9, y + 0.9)]), fill=(70, 72, 78, 255))
    finish(img, 64, 64, DAMAGE_TYRE)


# --- the blue plates ------------------------------------------------------------------------

GOLD_TUBE = [(0.0, (96, 72, 30)), (0.25, (204, 170, 116)), (0.5, (255, 241, 206)), (0.75, (192, 162, 110)),
             (1.0, (64, 62, 58))]


def tube_colour(t):
    for (t0, c0), (t1, c1) in zip(GOLD_TUBE, GOLD_TUBE[1:]):
        if t0 <= t <= t1:
            k = (t - t0) / (t1 - t0)
            return tuple(int(a + (b - a) * k) for a, b in zip(c0, c1)) + (255,)
    return GOLD_TUBE[-1][1] + (255,)


def plate(w, h, blue, seed):
    """A plate w x h texture pixels: a gold frame round blue speckled like stone; blue is its
    box (x0, y0, x1, y1), the frame's sides being as wide as the space round it."""
    img = Image.new("RGBA", (w * K, h * K), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    x0, y0, x1, y1 = blue
    width = max(x0, y0, w - x1, h - y1)
    for i in range(12):   # the frame, outside in
        t = i / 11
        e = [x0 * t, y0 * t, w - (w - x1) * t, h - (h - y1) * t]
        d.rounded_rectangle([v * K for v in e], radius=max(1, (2.4 - t * 1.6)) * K, fill=tube_colour(t))
    # the stone: dark blue, lighter grains, and a few sparks
    rnd = random.Random(seed)
    bw, bh = (x1 - x0) * K, (y1 - y0) * K
    stone = Image.new("RGBA", (bw, bh), (30, 82, 126, 255))
    ds = ImageDraw.Draw(stone)
    for _ in range(int(bw * bh / 90)):
        x, y = rnd.uniform(0, bw), rnd.uniform(0, bh)
        r = rnd.uniform(0.5, 1.6) * K / 3
        v = rnd.uniform(-1, 1)
        c = (int(30 + 26 * v), int(82 + 34 * v), int(126 + 40 * v), 255)
        ds.ellipse([x - r, y - r, x + r, y + r], fill=c)
    for _ in range(int(bw * bh / 2600)):
        x, y = rnd.uniform(0, bw), rnd.uniform(0, bh)
        r = rnd.uniform(0.3, 0.6) * K / 2
        ds.ellipse([x - r, y - r, x + r, y + r], fill=(220, 236, 250, 255))
    stone = stone.filter(ImageFilter.GaussianBlur(K / 10))
    img.paste(stone, (x0 * K, y0 * K))
    return img


def emboss(img, mask):
    """mask as the plates' cream shapes: gold where the light does not reach (right and below),
    cream and white where it does, in a thin dark edge."""
    edge = mask.filter(ImageFilter.MaxFilter(int(0.9 * K) | 1))
    img.paste(Image.new("RGBA", img.size, (66, 50, 26, 255)), (0, 0), edge)
    img.paste(Image.new("RGBA", img.size, (214, 166, 98, 255)), (0, 0), mask)
    lit = ImageChops.multiply(mask, ImageChops.offset(mask, int(1.3 * K), int(1.0 * K)))
    lit = lit.filter(ImageFilter.MinFilter(int(0.5 * K) | 1)).filter(ImageFilter.GaussianBlur(K / 4))
    img.paste(Image.new("RGBA", img.size, (252, 246, 234, 255)), (0, 0), lit)


def bezier(p0, p1, p2, n=48):
    return [((1 - t) ** 2 * p0[0] + 2 * (1 - t) * t * p1[0] + t * t * p2[0],
             (1 - t) ** 2 * p0[1] + 2 * (1 - t) * t * p1[1] + t * t * p2[1]) for t in (i / n for i in range(n + 1))]


def co_driver():
    img = plate(64, 64, (4, 4, 59, 59), 7)
    # a bend to the right: the shaft rises from the bottom left and turns up to the right,
    # into the head at the top right
    mask = Image.new("L", img.size, 0)
    dm = ImageDraw.Draw(mask)
    line = bezier((21.0, 61.0), (22.0, 34.0), (36.6, 19.6))
    for (ax, ay), (bx, by) in zip(line, line[1:]):
        dm.line([(ax * K, ay * K), (bx * K, by * K)], fill=255, width=int(11.0 * K))
    for x, y in line:
        r = 5.5 * K
        dm.ellipse([x * K - r, y * K - r, x * K + r, y * K + r], fill=255)
    dm.polygon(big([(51.6, 4.8), (24.8, 12.6), (49.0, 26.0)]), fill=255)
    cut = Image.new("L", img.size, 0)
    ImageDraw.Draw(cut).rectangle(big([(4.4, 4.4), (58.6, 58.6)]), fill=255)
    emboss(img, ImageChops.multiply(mask, cut))
    finish(img, 64, 64, CO_DRIVER)


def wrong_way():
    img = plate(128, 32, (3, 3, 124, 28), 11)
    # the words, wide and leaning, in the box the game's have
    font = ImageFont.truetype(FONT, 40 * K // 3)
    l, t, r, b = font.getbbox("WRONG WAY")
    m = Image.new("L", (r - l + 8, b - t + 8), 0)
    ImageDraw.Draw(m).text((4 - l, 4 - t), "WRONG WAY", font=font, fill=255)
    m = m.crop(m.getbbox())
    lean = 0.22
    # (leaning: each row moved right by lean for each pixel above the bottom)
    m = m.transform((int(m.width + lean * m.height), m.height), Image.AFFINE, (1, lean, -lean * m.height, 0, 1, 0),
                    resample=Image.BICUBIC)
    m = m.crop(m.getbbox())
    x0, y0, x1, y1 = 8.6, 9.4, 121.6, 22.6
    m = m.resize((int((x1 - x0) * K), int((y1 - y0) * K)), Image.LANCZOS)
    mask = Image.new("L", img.size, 0)
    mask.paste(m, (int(x0 * K), int(y0 * K)))
    emboss(img, mask)
    finish(img, 128, 32, WRONG_WAY)


# --- Mexico's stone plates --------------------------------------------------------------------
# Mexico has its own: carved green stone with a dark meander, a golden glyph for each kind of
# bend, and WRONG WAY on a row of carved blocks. The glyphs' outlines were measured on the
# game's; the stone and its carving are drawn here, a pattern of our own

MEX_SIGNS = {                       # the textures replaced: 64 x 64 each
    "u_turn": "f29d4e8769c6dfb1",
    "square": "b90a5533a1bbc58d",   # a right angle to the right
    "bridge": "aa418e15527de287",
    "wiggle": "cf6b8e8c91a16892",   # straight on over bumps
    "bend": "9beb879cef2ef87f",
    "slight": "c4987ef229bd2d56",
    "chicane": "f66057feb4c9d6f5",
    "down": "93edd6570cde014b",
    "up": "e0365796c2c500ab",
}
MEX_WRONG_WAY = "519790fa6e19792e"  # 128 x 32

STONE = (112, 118, 74)
CARVING = (24, 32, 52)


def square_spiral(cx, cy, r, step):
    """A meander: a square spiral from the middle out to r, its turns step apart."""
    pts, x, y, n, d = [(cx, cy)], cx, cy, 1, 0
    dirs = [(1, 0), (0, 1), (-1, 0), (0, -1)]
    while True:
        for _ in range(2):
            dx, dy = dirs[d % 4]
            x, y = x + dx * n * step / 2, y + dy * n * step / 2
            if abs(x - cx) > r or abs(y - cy) > r:
                return pts
            pts.append((x, y))
            d += 1
        n += 1


def carve(img, lines, width, seed):
    """Grooves along lines (texture pixels): dark, lit on their far side."""
    w, h = img.size
    groove = Image.new("L", (w, h), 0)
    dg = ImageDraw.Draw(groove)
    for pts in lines:
        dg.line([(x * K, y * K) for x, y in pts], fill=255, width=max(1, int(width * K)), joint="curve")
    lit = ImageChops.subtract(ImageChops.offset(groove, int(0.5 * K), int(0.5 * K)), groove)
    img.paste(Image.new("RGBA", (w, h), (172, 180, 150, 255)), (0, 0), lit.filter(ImageFilter.GaussianBlur(K / 6)))
    img.paste(Image.new("RGBA", (w, h), CARVING + (255,)), (0, 0), groove.filter(ImageFilter.GaussianBlur(K / 8)))


def stone(w, h, seed):
    """Green stone w x h texture pixels, grained olive, grey and blue."""
    rnd = random.Random(seed)
    img = Image.new("RGBA", (w * K, h * K), STONE + (255,))
    d = ImageDraw.Draw(img)
    for _ in range(int(w * h * 3.2)):
        x, y = rnd.uniform(0, w * K), rnd.uniform(0, h * K)
        r = rnd.uniform(0.3, 0.9) * K
        kind = rnd.random()
        if kind < 0.45:
            v = rnd.uniform(-1, 1)
            c = (int(112 + 34 * v), int(118 + 34 * v), int(74 + 20 * v))
        elif kind < 0.75:
            v = rnd.uniform(0.6, 1.1)
            c = (int(128 * v), int(146 * v), int(150 * v))          # grey blue
        else:
            v = rnd.uniform(0.7, 1.1)
            c = (int(150 * v), int(150 * v), int(70 * v))           # yellow olive
        d.ellipse([x - r, y - r, x + r, y + r], fill=c + (255,))
    return img.filter(ImageFilter.GaussianBlur(K / 5))


def mex_frame(img, w, h):
    """The plate's edge: dark, a pale bevel, dark again; its corners round."""
    d = ImageDraw.Draw(img)
    for e, c, wd in ((0.0, (14, 18, 22), 1.6), (1.2, (150, 164, 158), 1.0), (2.1, (18, 24, 32), 0.9)):
        d.rounded_rectangle([e * K, e * K, (w - e) * K - 1, (h - e) * K - 1], radius=(2.0 - e * 0.5) * K,
                            outline=c + (255,), width=int(wd * K))
    cut = Image.new("L", img.size, 0)
    ImageDraw.Draw(cut).rounded_rectangle([0, 0, w * K - 1, h * K - 1], radius=1.6 * K, fill=255)
    img.putalpha(ImageChops.multiply(img.getchannel("A"), cut))


def mex_plate(seed):
    img = stone(64, 64, seed)
    rnd = random.Random(seed + 1)
    lines = []
    # a band of small meanders round the edge, larger ones in the middle
    for i in range(6):
        c = 9.2 + i * 9.1
        for x, y in ((c, 7.2), (c, 56.8), (7.2, c), (56.8, c)):
            pts = square_spiral(x, y, 3.3, 2.3)
            if rnd.random() < 0.5:
                pts = [(2 * x - px, py) for px, py in pts]
            lines.append(pts)
    lines.append([(3.6, 11.4), (60.4, 11.4)])
    lines.append([(3.6, 52.6), (60.4, 52.6)])
    for gx in range(3):
        for gy in range(3):
            x, y = 17 + gx * 15, 17 + gy * 15
            pts = square_spiral(x, y, 6.2, 2.6)
            if (gx + gy) % 2:
                pts = [(px, 2 * y - py) for px, py in pts]
            lines.append(pts)
    carve(img, lines, 0.7, seed)
    mex_frame(img, 64, 64)
    return img


def gold(img, mask):
    """mask as a golden glyph: a dark rim, shaded gold, lit at its top and left."""
    rim = mask.filter(ImageFilter.MaxFilter(int(1.1 * K) | 1))
    img.paste(Image.new("RGBA", img.size, (30, 24, 12, 255)), (0, 0), rim)
    img.paste(Image.new("RGBA", img.size, (176, 132, 62, 255)), (0, 0), mask)
    inner = mask.filter(ImageFilter.MinFilter(int(0.7 * K) | 1))
    img.paste(Image.new("RGBA", img.size, (226, 192, 116, 255)), (0, 0), inner)
    lit = ImageChops.subtract(inner, ImageChops.offset(inner, int(1.4 * K), int(1.4 * K)))
    lit = lit.filter(ImageFilter.GaussianBlur(K / 2))
    img.paste(Image.new("RGBA", img.size, (255, 242, 196, 255)), (0, 0), lit)
    dark = ImageChops.subtract(inner, ImageChops.offset(inner, -int(1.2 * K), -int(1.2 * K)))
    img.paste(Image.new("RGBA", img.size, (138, 98, 42, 255)), (0, 0), dark.filter(ImageFilter.GaussianBlur(K / 2)))


def stroke(dm, pts, width, round_ends=True):
    for (ax, ay), (bx, by) in zip(pts, pts[1:]):
        dm.line([(ax * K, ay * K), (bx * K, by * K)], fill=255, width=int(width * K))
    for x, y in (pts if round_ends else pts[1:-1]):
        r = width / 2 * K
        dm.ellipse([x * K - r, y * K - r, x * K + r, y * K + r], fill=255)


def arc(cx, cy, rx, ry, a0, a1, n=40):
    return [(cx + rx * math.cos(math.radians(a0 + (a1 - a0) * i / n)),
             cy + ry * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


def head(dm, tip, back, half):
    """An arrow's head: its tip, the middle of its back and half its back's width."""
    (tx, ty), (bx, by) = tip, back
    l = math.hypot(tx - bx, ty - by)
    nx, ny = -(ty - by) / l, (tx - bx) / l
    dm.polygon(big([(tx, ty), (bx + nx * half, by + ny * half), (bx - nx * half, by - ny * half)]), fill=255)


def through(pts, n=8):
    """An open Catmull-Rom curve through pts."""
    p = [pts[0]] + list(pts) + [pts[-1]]
    out = []
    for i in range(1, len(p) - 2):
        a, b, c, d = p[i - 1], p[i], p[i + 1], p[i + 2]
        for j in range(n):
            t = j / n
            out.append(tuple(0.5 * (2 * q + (-o + r) * t + (2 * o - 5 * q + 4 * r - z) * t * t + (-o + 3 * q - 3 * r + z) * t ** 3)
                             for o, q, r, z in zip(a, b, c, d)))
    return out + [pts[-1]]


def glyph(kind, dm):
    if kind == "u_turn":
        stroke(dm, [(12, 48), (12, 26)] + arc(28, 26, 16, 16, 180, 360)[1:] + [(44, 36)], 8, False)
        dm.rectangle(big([(8, 44), (16, 48)]), fill=255)
        head(dm, (45, 55), (45, 36), 10.5)
    elif kind == "square":
        dm.rectangle(big([(10, 17), (17, 52)]), fill=255)
        dm.rectangle(big([(10, 17), (39, 24)]), fill=255)
        head(dm, (55, 19.5), (37, 19.5), 10.5)
    elif kind == "bridge":
        band = Image.new("L", dm.im.size, 0)
        db = ImageDraw.Draw(band)
        db.pieslice(big([(7, 14), (57, 66)]), 180, 360, fill=255)
        db.pieslice(big([(11, 18), (53, 62)]), 180, 360, fill=0)
        for i in range(10):
            x = 13 + i * 4.1
            db.rectangle(big([(x, 14), (x + 1.7, 40)]), fill=255)
        clip = Image.new("L", band.size, 0)
        ImageDraw.Draw(clip).pieslice(big([(7, 14), (57, 66)]), 180, 360, fill=255)
        dm.bitmap((0, 0), ImageChops.multiply(band, clip), fill=255)
        dm.rectangle(big([(7, 37), (57, 41)]), fill=255)
    elif kind == "wiggle":
        stroke(dm, through([(30, 58), (29, 50), (33, 43), (37, 35), (34, 27), (31, 21)]), 6)
        head(dm, (31, 4), (31, 21), 8.5)
    elif kind == "bend":
        stroke(dm, [(15, 54), (15, 34)] + arc(37, 34, 22, 16, 180, 270)[1:], 7)
        head(dm, (55, 18), (37, 18), 9.5)
    elif kind == "slight":
        stroke(dm, bezier((18.5, 56), (20, 28), (40, 15)), 7)
        head(dm, (54, 6), (38.5, 16.5), 9.0)
    elif kind == "chicane":
        dm.rectangle(big([(18, 13), (48, 20)]), fill=255)
        dm.polygon(big([(41, 13), (51, 13), (17, 53), (8, 53)]), fill=255)
        dm.rectangle(big([(10, 47), (44, 53)]), fill=255)
        head(dm, (6.5, 16.5), (19, 16.5), 8.0)
        head(dm, (57.5, 50), (42, 50), 9.0)
    elif kind == "down":
        dm.polygon(big([(7, 24), (7, 51), (55, 51)]), fill=255)
        stroke(dm, [(20, 16), (42, 33)], 6)
        head(dm, (54, 42), (40, 31.5), 7.5)
    elif kind == "up":
        dm.polygon(big([(12, 50), (56, 50), (56, 23)]), fill=255)
        stroke(dm, [(9, 40), (33, 23)], 6)
        head(dm, (45, 15), (31, 24.5), 7.5)


def mexico_signs():
    for n, (kind, name) in enumerate(MEX_SIGNS.items()):
        img = mex_plate(21)
        mask = Image.new("L", img.size, 0)
        glyph(kind, ImageDraw.Draw(mask))
        gold(img, mask)
        finish(img, 64, 64, name)


def mexico_wrong_way():
    img = stone(128, 32, 31)
    lines = []
    for i in range(8):                     # a row of carved blocks, a meander in each
        x0 = 2.5 + i * 15.4
        lines.append([(x0, 3), (x0 + 13.6, 3), (x0 + 13.6, 29), (x0, 29), (x0, 3)])
        pts = square_spiral(x0 + 6.8, 16, 5.2, 2.2)
        lines.append(pts if i % 2 else [(2 * (x0 + 6.8) - px, py) for px, py in pts])
    carve(img, lines, 0.9, 31)
    mex_frame(img, 128, 32)
    # the words, light and upright, in the box the game's have
    font = ImageFont.truetype(os.path.join(os.path.dirname(FONT), "arialbd.ttf"), 40 * K // 3)
    l, t, r, b = font.getbbox("WRONG WAY")
    m = Image.new("L", (r - l + 8, b - t + 8), 0)
    ImageDraw.Draw(m).text((4 - l, 4 - t), "WRONG WAY", font=font, fill=255)
    m = m.crop(m.getbbox())
    x0, y0, x1, y1 = 12.5, 9.5, 116.0, 21.5
    m = m.resize((int((x1 - x0) * K), int((y1 - y0) * K)), Image.LANCZOS)
    mask = Image.new("L", img.size, 0)
    mask.paste(m, (int(x0 * K), int(y0 * K)))
    gold(img, mask)
    finish(img, 128, 32, MEX_WRONG_WAY)


# --- the other tracks' plates -----------------------------------------------------------------
# Each of the other tracks has a set of its own: the same nine glyphs (Mexico's above) on a plate
# of the track's, and its WRONG WAY. The plates are drawn here, after the look of the game's:
# New York City a yellow road sign, Nevada a casino panel framed in bulbs (two sets, the bulbs
# lit one way and the other), Canada planks of wood, Colorado ice, Louisiana mossy stone. Their
# hashes were worked out from the surfaces the game fills, as Mexico's (2026-12-10)

TRACK_SIGNS = {
    "new_york": {"slight": "5f9b11916b4b5f90", "up": "cef06c34e31c9e6c", "square": "472e859420a1770f",
                 "down": "ae20ceb06b322a06", "bridge": "30c90f9907c1e04b", "bend": "edb5c14bd2ef3755",
                 "wiggle": "a7634ebf0ec85af2", "chicane": "0d88dc7e0f71da0f", "u_turn": "b46ff8dc3004808d",
                 "wrong_way": "90e1dac42a91e3d1"},
    "nevada": {"down": "78f43732dc51326e", "up": "212d4b375d445ce0", "u_turn": "83d77f567d57f648",
               "slight": "737e1e570cce9cc0", "chicane": "3c518c7f75bf0027", "bridge": "96d6e12f8c5dfb6e",
               "wiggle": "8f71ac8951245d0d", "bend": "f092f7f92f650be3", "square": "5c38ed5a75da61a2",
               "wrong_way": "d9cc580dfff0f63f"},
    "nevada_b": {"u_turn": "557b3065f35a2ddd", "wiggle": "b02877a37a444aaf", "bridge": "6302e92c5f184d1f",
                 "bend": "2b35bc9d26592052", "slight": "58cec5efc35d5c8c", "down": "59eb23c25e36e182",
                 "chicane": "307e6738bc8351bb", "square": "f7fb9ea90093bf63", "up": "bfce7c0a04e1ceb9",
                 "wrong_way": "b825f470d0458ba1"},
    "canada": {"wiggle": "3477b768464a523f", "down": "908f2f15caa28002", "slight": "c34eda10f0e8cf01",
               "chicane": "161fa382986328e1", "up": "a706feb998c13299", "u_turn": "7275b2347747bde6",
               "square": "1a2753dca5e092a9", "bridge": "849b6fd0dad06e7e", "bend": "1f06f3d3eee77dda",
               "wrong_way": "a1ddd962f881866d"},
    "colorado": {"bridge": "1e90155c33121041", "slight": "1db898647948b5d8", "u_turn": "333d3f7fad20c998",
                 "chicane": "30e7a68366c79818", "wiggle": "34096c2843ca86f7", "up": "6b242a25ec22dc7b",
                 "down": "b694d46b6599fd48", "square": "7bf879bac3101cc1", "bend": "1913e89c6a0bffa3",
                 "wrong_way": "6416e11ebad27471"},
    "louisiana": {"wiggle": "5bebe10436e07883", "bridge": "5ce861ef40d8f243", "bend": "91d693a9eebaf864",
                  "chicane": "14d8771f9ac0dff5", "down": "f8d1f8e2dad72497", "up": "db015b7a9cf56a4d",
                  "slight": "bd4e316fa136a584", "square": "709ad8e1b8da5263", "u_turn": "3f015b46b078903d",
                  "wrong_way": "8e6cead2153026d9"},
}


def noise(w, h, seed, scale, lo, hi):
    """Soft noise w x h texture pixels (as K-sized pixels), lo..hi, its blobs about scale pixels."""
    rnd = random.Random(seed)
    gw, gh = max(2, int(w / scale) + 2), max(2, int(h / scale) + 2)
    g = Image.new("L", (gw, gh))
    g.putdata([rnd.randint(lo, hi) for _ in range(gw * gh)])
    return g.resize((w * K, h * K), Image.BICUBIC)


def layered(w, h, seed, base, layers):
    """A surface of base, and over it each (colour, noise scale, how much) in noise's shape."""
    img = Image.new("RGBA", (w * K, h * K), base + (255,))
    for i, (c, scale, amount) in enumerate(layers):
        m = noise(w, h, seed + i, scale, 0, 255).point(lambda v, a=amount: max(0, min(255, int((v - 128) * 2 * a + 128 * a))))
        img.paste(Image.new("RGBA", img.size, c + (255,)), (0, 0), m)
    return img


def bevel(img, w, h, width, dark, light, mid):
    """A frame width texture pixels wide round the plate: lit at its top and left."""
    d = ImageDraw.Draw(img)
    for i in range(int(width * 4)):
        t = i / (width * 4)
        e = i / 4
        k = 1 - abs(t - 0.5) * 2
        c = tuple(int(a + (b - a) * k) for a, b in zip(dark, mid))
        d.rectangle([e * K, e * K, (w - e) * K - 1, (h - e) * K - 1], outline=c + (255,), width=max(1, K // 4))
    lit = Image.new("L", img.size, 0)
    dl = ImageDraw.Draw(lit)
    dl.line([(K * 0.6, K * 0.6), ((w - 0.6) * K, K * 0.6)], fill=150, width=K // 2)
    dl.line([(K * 0.6, K * 0.6), (K * 0.6, (h - 0.6) * K)], fill=150, width=K // 2)
    img.paste(Image.new("RGBA", img.size, light + (255,)), (0, 0), lit.filter(ImageFilter.GaussianBlur(K / 4)))
    d.rectangle([0, 0, w * K - 1, h * K - 1], outline=dark + (255,), width=max(1, K // 2))


def bulbs(img, w, h, phase):
    """Nevada's frame: black, with a bulb every 7 pixels round it, yellow and orange in turn."""
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, w * K, 7 * K], fill=(14, 10, 8, 255))
    d.rectangle([0, (h - 7) * K, w * K, h * K], fill=(14, 10, 8, 255))
    d.rectangle([0, 0, 7 * K, h * K], fill=(14, 10, 8, 255))
    d.rectangle([(w - 7) * K, 0, w * K, h * K], fill=(14, 10, 8, 255))
    pts = []
    nx, ny = max(2, round((w - 7) / 7.1)), max(2, round((h - 7) / 7.1))
    for i in range(nx + 1):
        x = 3.5 + (w - 7) * i / nx
        pts += [(x, 3.5, i), (x, h - 3.5, i + ny)]
    for j in range(1, ny):
        y = 3.5 + (h - 7) * j / ny
        pts += [(3.5, y, j), (w - 3.5, y, j + nx)]
    glow = Image.new("RGBA", img.size, (0, 0, 0, 0))
    dg = ImageDraw.Draw(glow)
    for x, y, n in pts:
        yellow = (n + phase) % 2 == 0
        c = (252, 226, 64) if yellow else (238, 108, 38)
        dg.ellipse([(x - 3.4) * K, (y - 3.4) * K, (x + 3.4) * K, (y + 3.4) * K], fill=c + (150,))
    img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(K * 0.9)))
    for x, y, n in pts:
        yellow = (n + phase) % 2 == 0
        c = (252, 226, 64) if yellow else (238, 108, 38)
        d.ellipse([(x - 2.4) * K, (y - 2.4) * K, (x + 2.4) * K, (y + 2.4) * K], fill=c + (255,))
        d.ellipse([(x - 1.6) * K, (y - 1.7) * K, (x - 0.2) * K, (y - 0.3) * K], fill=(255, 250, 220, 255))


def track_plate(track, w, h):
    """The plate of track, w x h texture pixels, and the box its glyph or its words go in."""
    if track == "new_york":
        img = layered(w, h, 3, (236, 182, 18), [((250, 214, 70), 10, 0.5), ((214, 150, 10), 6, 0.35)])
        d = ImageDraw.Draw(img)
        d.rounded_rectangle([0, 0, w * K - 1, h * K - 1], radius=2 * K, outline=(46, 34, 8, 255), width=int(1.3 * K))
        d.rounded_rectangle([2.4 * K, 2.4 * K, (w - 2.4) * K, (h - 2.4) * K], radius=1.5 * K,
                            outline=(24, 18, 6, 255), width=int(0.8 * K))
        return img, 4.5
    if track in ("nevada", "nevada_b"):
        img = layered(w, h, 5, (128, 168, 128), [((150, 190, 150), 8, 0.4), ((96, 128, 96), 5, 0.3)])
        d = ImageDraw.Draw(img)
        for x in range(8, w - 7, 8):                     # the panel's boards
            d.rectangle([x * K, 0, (x + 0.3) * K, h * K], fill=(90, 122, 92, 255))
        shade = Image.new("L", img.size, 0)
        ImageDraw.Draw(shade).rectangle([7 * K, 7 * K, (w - 7) * K, (h - 7) * K], outline=255, width=int(1.6 * K))
        img.paste(Image.new("RGBA", img.size, (40, 56, 40, 255)), (0, 0), shade.filter(ImageFilter.GaussianBlur(K)))
        bulbs(img, w, h, 0 if track == "nevada" else 1)
        return img, 8.0
    if track == "canada":
        img = Image.new("RGBA", (w * K, h * K))
        rnd = random.Random(7)
        y = 0
        while y < h:
            ph = rnd.uniform(9, 12)
            tone = rnd.uniform(0.85, 1.12)
            plank = layered(w, int(ph) + 2, rnd.randint(0, 999), tuple(int(c * tone) for c in (150, 98, 58)),
                            [((112, 70, 38), 3, 0.35), ((178, 124, 78), 2, 0.25)])
            dp = ImageDraw.Draw(plank)
            for _ in range(7):                               # the grain
                gy, amp, f = rnd.uniform(0, ph), rnd.uniform(0.3, 1.2), rnd.uniform(0.05, 0.15)
                pts = [(x * K, (gy + amp * math.sin(x * f + gy)) * K) for x in range(0, w + 1)]
                dp.line(pts, fill=(92, 56, 30, 255), width=max(1, K // 3))
            img.paste(plank, (0, int(y * K)))
            ImageDraw.Draw(img).line([(0, y * K), (w * K, y * K)], fill=(54, 32, 16, 255), width=max(1, K // 2))
            y += ph
        bevel(img, w, h, 3, (58, 36, 18), (214, 170, 120), (122, 80, 44))
        return img, 4.0
    if track == "colorado":
        img = layered(w, h, 9, (206, 230, 242), [((244, 252, 255), 4, 0.55), ((150, 200, 228), 7, 0.4),
                                                  ((255, 255, 255), 1.5, 0.3)])
        bevel(img, w, h, 3, (52, 110, 150), (236, 250, 255), (120, 180, 214))
        return img, 4.0
    img = layered(w, h, 11, (150, 140, 52), [((196, 184, 86), 4, 0.5), ((86, 92, 34), 6, 0.45),
                                              ((60, 58, 24), 2, 0.25)])
    bevel(img, w, h, 3, (40, 40, 16), (210, 200, 120), (110, 104, 46))
    return img, 4.0


INKS = {   # each track's glyph: its colour, the edge's, the light's
    "new_york": ((20, 16, 8), (60, 44, 10), None),
    "nevada": ((40, 22, 20), (24, 34, 24), (120, 80, 70)),
    "nevada_b": ((40, 22, 20), (24, 34, 24), (120, 80, 70)),
    "canada": ((24, 66, 26), (12, 26, 10), (88, 140, 72)),
    "colorado": ((36, 126, 170), (18, 70, 104), (170, 226, 246)),
    "louisiana": ((44, 44, 20), (24, 24, 10), (120, 116, 64)),
}


def inked(img, mask, track):
    """mask as the track's glyph: an edge round it, its colour, light at its top and left."""
    colour, edge, light = INKS[track]
    rim = mask.filter(ImageFilter.MaxFilter(int(0.8 * K) | 1))
    img.paste(Image.new("RGBA", img.size, edge + (255,)), (0, 0), rim)
    img.paste(Image.new("RGBA", img.size, colour + (255,)), (0, 0), mask)
    if light:
        lit = ImageChops.subtract(mask, ImageChops.offset(mask, int(0.9 * K), int(0.9 * K)))
        img.paste(Image.new("RGBA", img.size, light + (255,)), (0, 0), lit.filter(ImageFilter.GaussianBlur(K / 3)))
    if track in ("colorado", "louisiana"):           # frost, or the stone's wear, over it
        wear = noise(img.width // K, img.height // K, 13, 1.2, 0, 255).point(lambda v: 90 if v > 170 else 0)
        tone = (226, 244, 252) if track == "colorado" else (150, 140, 60)
        img.paste(Image.new("RGBA", img.size, tone + (255,)), (0, 0), ImageChops.multiply(mask, wear))


def track_glyph(kind, inset):
    """Mexico's glyph of kind, made smaller to fit inside a frame inset pixels wide."""
    m = Image.new("L", (64 * K, 64 * K), 0)
    glyph(kind, ImageDraw.Draw(m))
    s = (64 - 2 * inset) / 56          # (Mexico's glyphs keep about 4 pixels from the edges)
    side = int(64 * K * s)
    out = Image.new("L", m.size, 0)
    out.paste(m.resize((side, side), Image.LANCZOS), ((64 * K - side) // 2, (64 * K - side) // 2))
    return out


def leaning_words(w, h, box, lean=0.22):
    """WRONG WAY leaning right, as a mask of a w x h plate, in box (texture pixels)."""
    font = ImageFont.truetype(FONT, 40 * K // 3)
    l, t, r, b = font.getbbox("WRONG WAY")
    m = Image.new("L", (r - l + 8, b - t + 8), 0)
    ImageDraw.Draw(m).text((4 - l, 4 - t), "WRONG WAY", font=font, fill=255)
    m = m.crop(m.getbbox())
    m = m.transform((int(m.width + lean * m.height), m.height), Image.AFFINE, (1, lean, -lean * m.height, 0, 1, 0),
                    resample=Image.BICUBIC)
    m = m.crop(m.getbbox())
    x0, y0, x1, y1 = box
    m = m.resize((int((x1 - x0) * K), int((y1 - y0) * K)), Image.LANCZOS)
    mask = Image.new("L", (w * K, h * K), 0)
    mask.paste(m, (int(x0 * K), int(y0 * K)))
    return mask


def track_signs():
    for track, signs in TRACK_SIGNS.items():
        for kind, name in signs.items():
            if kind == "wrong_way":
                img, inset = track_plate(track, 128, 32)
                inked(img, leaning_words(128, 32, (inset + 3, 9.5, 128 - inset - 3, 22.5)), track)
                finish(img, 128, 32, name)
            else:
                img, inset = track_plate(track, 64, 64)
                inked(img, track_glyph(kind, inset), track)
                finish(img, 64, 64, name)

if __name__ == "__main__":
    car_sign()
    tyre_sign()
    co_driver()
    wrong_way()
    mexico_signs()
    mexico_wrong_way()
    track_signs()
