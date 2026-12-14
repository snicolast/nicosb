"""The race HUD's dials for HD HUD (src/runtime/texture_pack.h), drawn as vectors 4 times
larger than the game's textures they replace, in the same places: the game draws the needles
over them, so the ticks are where its own are (measured on the textures SPB_TEXTURE_DUMP
writes; nothing of them is copied).

  speedometer, KM/H   the game's 128 x 128 dial: 20 to 280, a tick every 10 from -122.5
                      to +122.5 degrees round the centre (0 up, clockwise), yellow from 210
  speedometer, MPH    the same dial in MPH: 10 to 170, 15 degrees apart from -120 to +120
  rev counter         the game's 64 x 64 one, left of the speedometer and cut by it: 24 ticks
                      from 120 to 371 degrees, the last five yellow
  gear arc            the green arc over the gear's window, 128 x 32, its edges two circles

  python tools/make_hud_dials.py
writes textures/hud/<hash>.png, the hash being the replaced texture's. Needs Pillow.
"""
import math
import os

from PIL import Image, ImageChops, ImageDraw, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
OUT = os.path.join(ROOT, "textures", "hud")
FONT = os.path.join(ROOT, "third_party", "fonts", "BarlowCondensed-Bold.ttf")
S = 4               # picture pixels per texture pixel
SS = 4              # supersampling while drawing
K = S * SS

WHITE = (240, 240, 236, 255)
YELLOW = (246, 206, 24, 255)
FACE = (6, 6, 7, 255)

# The textures replaced (texture_pack.h's hash of each)
SPEEDO_KMH = "9becd1f7fafa6e0f"
SPEEDO_MPH = "ddd56159da006058"
REV_COUNTER = "acaad5f15f4ade07"
GEAR_ARC = "eea3af4910194c9c"


def polar(cx, cy, r, deg):
    """A point r from (cx, cy) at deg (0 up, clockwise), in texture pixels."""
    a = math.radians(deg)
    return cx + r * math.sin(a), cy - r * math.cos(a)


def big(p):
    return p[0] * K, p[1] * K


def metal_ring(size, cx, cy, r_out, r_in):
    """A brushed metal ring: light at the top left, dark at the bottom right."""
    w, h = size
    ring = Image.new("RGBA", (w * K, h * K), (0, 0, 0, 0))
    shade = Image.new("L", (w * K, h * K), 0)
    d = ImageDraw.Draw(shade)
    for i in range(64):   # a soft light from the top left
        f = i / 63
        v = int(70 + 110 * (1 - f))
        d.pieslice([(cx - r_out) * K, (cy - r_out) * K, (cx + r_out) * K, (cy + r_out) * K],
                   -135 - 180 * (1 - f), -135 + 180 * (1 - f), fill=v)
    colour = Image.merge("RGBA", (shade.point(lambda v: min(255, v + 12)), shade.point(lambda v: min(255, v + 6)),
                                  shade, Image.new("L", shade.size, 255)))
    mask = Image.new("L", (w * K, h * K), 0)
    dm = ImageDraw.Draw(mask)
    dm.ellipse([(cx - r_out) * K, (cy - r_out) * K, (cx + r_out) * K, (cy + r_out) * K], fill=255)
    dm.ellipse([(cx - r_in) * K, (cy - r_in) * K, (cx + r_in) * K, (cy + r_in) * K], fill=0)
    ring.paste(colour, (0, 0), mask)
    # a fine dark line on each edge
    d2 = ImageDraw.Draw(ring)
    d2.ellipse([(cx - r_out) * K, (cy - r_out) * K, (cx + r_out) * K, (cy + r_out) * K], outline=(20, 20, 18, 255), width=int(0.5 * K))
    d2.ellipse([(cx - r_in) * K, (cy - r_in) * K, (cx + r_in) * K, (cy + r_in) * K], outline=(20, 20, 18, 255), width=int(0.4 * K))
    return ring


def tick(d, cx, cy, r0, r1, deg, width, colour):
    d.line([big(polar(cx, cy, r0, deg)), big(polar(cx, cy, r1, deg))], fill=colour, width=int(width * K))


def text(d, xy, s, height, colour):
    """s centred at xy, its digits height texture pixels tall."""
    font = ImageFont.truetype(FONT, int(height * K * 1.36))
    d.text(big(xy), s, font=font, fill=colour, anchor="mm")


def finish(img, w, h, name):
    out = img.resize((w * S, h * S), Image.LANCZOS)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, name + ".png")
    out.save(path)
    print(path)


def speedometer(mph=False):
    w = h = 128
    cx, cy = 63.5, 64.0
    img = Image.new("RGBA", (w * K, h * K), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.ellipse([(cx - 62.5) * K, (cy - 62.5) * K, (cx + 62.5) * K, (cy + 62.5) * K], fill=FACE)
    # the gear's window at the bottom: the game draws the green arc (gear_arc) between two
    # bands, so they make a channel round it: 60.1 round (64.1, 148) and 55.8 round
    # (63.8, 149.7), 2.2 wide, black inside them (measured on the game's dial, Sergi 2026-12-05)
    low = Image.new("RGBA", img.size, (0, 0, 0, 0))
    dl = ImageDraw.Draw(low)
    # (grey between them too, under the arc: where the arc ends by the ring, the face between
    # them showed as a dark notch, Sergi 2026-12-05)
    for (bx, by, r), v in (((64.1, 148.0, 60.1), (104, 100, 92)), ((63.8, 149.7, 55.8), (92, 89, 82))):
        dl.ellipse([(bx - r - 1.1) * K, (by - r - 1.1) * K, (bx + r + 1.1) * K, (by + r + 1.1) * K], fill=v + (255,))
    bx, by, r = 63.8, 149.7, 55.8 - 1.1
    dl.ellipse([(bx - r) * K, (by - r) * K, (bx + r) * K, (by + r) * K], fill=(0, 0, 0, 255))
    face = Image.new("L", img.size, 0)
    # (to under the ring, so the bands meet it: at 61 a dark gap was left by the green arc's
    # end, Sergi 2026-12-05)
    ImageDraw.Draw(face).ellipse([(cx - 62.6) * K, (cy - 62.6) * K, (cx + 62.6) * K, (cy + 62.6) * K], fill=255)
    img.paste(low, (0, 0), ImageChops.multiply(low.split()[3], face))
    d = ImageDraw.Draw(img)
    if mph:
        # MPH (SPEED = MPH): 10 to 170, a tick every 10, 15 degrees apart from -120 to +120;
        # 10, 30 ... 170 long with large numbers, 20, 40 ... 160 short with small ones; yellow
        # from 120
        for v in range(10, 171, 10):
            deg = -120 + (v - 10) * 1.5
            colour = YELLOW if v >= 120 else WHITE
            if v % 20 == 10:
                tick(d, cx, cy, 34.0, 42.0, deg, 1.3, colour)
                text(d, polar(cx, cy, 51.0, deg), str(v), 8.0, colour)
            else:
                tick(d, cx, cy, 37.0, 42.0, deg, 1.0, colour)
                text(d, polar(cx, cy, 49.0, deg), str(v), 6.6, colour)
    else:
        for v in range(20, 281, 10):
            deg = -122.5 + (v - 20) * 245.0 / 260.0
            colour = YELLOW if v >= 210 else WHITE
            if v % 20 == 0:
                tick(d, cx, cy, 34.0, 42.0, deg, 1.3, colour)
                text(d, polar(cx, cy, 51.0, deg), str(v), 8.0, colour)
            else:
                tick(d, cx, cy, 37.0, 42.0, deg, 1.0, colour)
    text(d, (50.5, 79.0), "MPH" if mph else "KMH", 6.5, WHITE)
    # (a thin ring, as the game's: a wider one hid the rev counter's last ticks, Sergi 2026-12-05)
    img.alpha_composite(metal_ring((w, h), cx, cy, 63.8, 62.0))
    finish(img, w, h, SPEEDO_MPH if mph else SPEEDO_KMH)


def rev_counter():
    w = h = 64
    cx, cy = 34.0, 32.5             # (the ticks' centre)
    # its outline: its own circle, 32 round (33.4, 32), less the speedometer's at its right,
    # 69.7 round (111.2, -3.7); both fitted to the game's edge, with its rim all round (a larger
    # circle went past the texture's top and bottom and lost its rim there, and the polygon
    # before it left a notch, Sergi 2026-12-05)
    ox, oy, orr = 33.4, 32.0, 32.0
    sx, sy, sr = 111.2, -3.7, 69.7
    shape = Image.new("L", (w * K, h * K), 0)
    ds = ImageDraw.Draw(shape)
    ds.ellipse([(ox - orr) * K, (oy - orr) * K, (ox + orr) * K, (oy + orr) * K], fill=255)
    ds.ellipse([(sx - sr) * K, (sy - sr) * K, (sx + sr) * K, (sy + sr) * K], fill=0)
    # the face inside its rim, 1.6 wide (drawn, not eroded: the texture's bottom edge would
    # stop an erosion there and open the rim)
    rim_w = 1.6
    inner = Image.new("L", (w * K, h * K), 0)
    di = ImageDraw.Draw(inner)
    r = orr - rim_w
    di.ellipse([(ox - r) * K, (oy - r) * K, (ox + r) * K, (oy + r) * K], fill=255)
    r = sr + rim_w
    di.ellipse([(sx - r) * K, (sy - r) * K, (sx + r) * K, (sy + r) * K], fill=0)
    img = Image.new("RGBA", (w * K, h * K), (0, 0, 0, 0))
    rim = Image.new("RGBA", img.size, (112, 106, 94, 255))
    img.paste(rim, (0, 0), shape)
    img.paste(Image.new("RGBA", img.size, FACE), (0, 0), inner)
    d = ImageDraw.Draw(img)
    for i in range(24):
        deg = 120 + i * 251.0 / 23
        tick(d, cx, cy, 23.0, 29.0, deg, 1.0, YELLOW if i >= 19 else WHITE)
    a = img.split()[3]
    img.putalpha(ImageChops.multiply(a, shape))
    finish(img, w, h, REV_COUNTER)


def gear_arc():
    """The green arc over the gear's window: the game's 128 x 32. Its edges are two circles that
    do not share a centre, 58.9 round (63.8, 62.9) outside and 56.7 round (64.3, 64.6) inside,
    so it is thinner at the top than at its ends, cut along radii of (64, 65) at -44.5 and
    +45.3 degrees (fitted to the game's texture pixel by pixel; one centre left it a pixel
    low and short, Sergi 2026-12-05)."""
    w, h = 128, 32
    outer, inner = (63.76, 62.86, 58.87), (64.3, 64.56, 56.7)
    lerp = lambda t: tuple(o + (i - o) * t for o, i in zip(outer, inner))
    img = Image.new("RGBA", (w * K, h * K), (0, 0, 0, 0))
    ends = Image.new("L", img.size, 0)
    ImageDraw.Draw(ends).pieslice([(64 - 90) * K, (65 - 90) * K, (64 + 90) * K, (65 + 90) * K], -90 - 44.5, -90 + 45.3, fill=255)
    # light in the middle of its width, darker at its edges
    for t0, t1, colour in ((0.0, 1.0, (52, 120, 0, 255)), (0.14, 0.86, (92, 200, 0, 255)), (0.3, 0.7, (126, 250, 24, 255))):
        band = Image.new("L", img.size, 0)
        db = ImageDraw.Draw(band)
        (x1, y1, r1), (x0, y0, r0) = lerp(t0), lerp(t1)
        db.ellipse([(x1 - r1) * K, (y1 - r1) * K, (x1 + r1) * K, (y1 + r1) * K], fill=255)
        db.ellipse([(x0 - r0) * K, (y0 - r0) * K, (x0 + r0) * K, (y0 + r0) * K], fill=0)
        img.paste(Image.new("RGBA", img.size, colour), (0, 0), ImageChops.multiply(band, ends))
    finish(img, w, h, GEAR_ARC)


if __name__ == "__main__":
    speedometer()
    speedometer(mph=True)
    rev_counter()
    gear_arc()
