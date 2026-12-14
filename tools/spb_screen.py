"""Read our own screenshots and say which screen of Speed Busters we are looking at.

Stdlib only (zlib + the five PNG row filters), because this has to run inside the harness on a
machine where we cannot assume Pillow. Two uses:

  * the --autopilot in spb_run.py reacts to what is actually on screen instead of trusting a fixed
    key timeline (the title screen only accepts a key press at certain moments, so scripted
    timelines bounce back to the logo);
  * later, the same pixel access compares our Vulkan renderer against the original frame by frame.

Probe coordinates are client coordinates of the 640x480 client area, taken from the captured
screenshots in out/baseline/ and quoted in notas.md.
"""

import os
import struct
import sys
import zlib

FILTERS = ("None", "Sub", "Up", "Average", "Paeth")


def load(path):
    """Decode a PNG written by the harness into (width, height, pixel-bytes, bytes-per-pixel).

    Rows stay in their native format (the harness writes RGBA); px() indexes with bpp so we never
    pay for a Python-level per-pixel copy.
    """
    with open(path, "rb") as fh:
        data = fh.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("%s is not a PNG" % path)
    pos, idat, header = 8, b"", None
    while pos < len(data):
        (size,) = struct.unpack(">I", data[pos:pos + 4])
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + size]
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
        pos += 12 + size
    if header is None:
        raise ValueError("%s has no IHDR" % path)
    w, h, depth, color, interlace = header[0], header[1], header[2], header[3], header[6]
    if depth != 8 or interlace != 0 or color not in (2, 6):
        raise ValueError("%s: need 8-bit non-interlaced RGB/RGBA, got depth=%d color=%d interlace=%d"
                         % (path, depth, color, interlace))
    bpp = 3 if color == 2 else 4
    raw = zlib.decompress(idat)
    stride = w * bpp
    if len(raw) != (stride + 1) * h:
        raise ValueError("%s: IDAT size %d does not match %dx%d" % (path, len(raw), w, h))
    rows = []
    prev = bytearray(stride)
    for y in range(h):
        base = y * (stride + 1)
        ft = raw[base]                                   # filter byte precedes the row
        cur = bytearray(raw[base + 1: base + 1 + stride])
        if ft == 1:                                  # Sub
            for i in range(stride):
                cur[i] = (cur[i] + (cur[i - bpp] if i >= bpp else 0)) & 0xFF
        elif ft == 2:                                # Up
            for i in range(stride):
                cur[i] = (cur[i] + prev[i]) & 0xFF
        elif ft == 3:                                # Average
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                cur[i] = (cur[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ft == 4:                                # Paeth
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                up = prev[i]
                upleft = prev[i - bpp] if i >= bpp else 0
                pa, pb, pc = abs(up - upleft), abs(left - upleft), abs(left - up)
                pick = left if (pa <= pb and pa <= pc) else (up if pb <= pc else upleft)
                cur[i] = (cur[i] + pick) & 0xFF
        elif ft != 0:
            raise ValueError("%s row %d: unknown filter %d" % (path, y, ft))
        rows.append(cur)
        prev = cur
    return w, h, b"".join(rows), bpp


def px(img, x, y):
    """Average colour of a small square, robust against the game's dithering and gradients."""
    w, h, data, bpp = img
    r = g = b = n = 0
    for yy in range(max(0, y - 2), min(h, y + 3)):
        for xx in range(max(0, x - 2), min(w, x + 3)):
            o = yy * w * bpp + xx * bpp
            r += data[o]
            g += data[o + 1]
            b += data[o + 2]
            n += 1
    return r // n, g // n, b // n


def brightness(img, x0, y0, x1, y1):
    w, h, data, bpp = img
    total = n = 0
    for yy in range(max(0, y0), min(h, y1), 3):
        for xx in range(max(0, x0), min(w, x1), 3):
            o = yy * w * bpp + xx * bpp
            total += (data[o] + data[o + 1] + data[o + 2]) // 3
            n += 1
    return total // n if n else 0


def is_yellow(rgb):
    r, g, b = rgb
    return r > 170 and g > 140 and b < 120 and abs(r - g) < 90


def is_red(rgb):
    r, g, b = rgb
    return r > 140 and g < 90 and b < 90


def is_green(rgb):
    r, g, b = rgb
    return g > 120 and r < 130 and b < 130


# Region probes in the 640x480 client area, each counted over a box because the plates are
# slanted parallelograms with dithered text - a single sampled pixel lands between glyphs.
# Boxes were fitted against the captured screenshots in out/baseline/ (menu1/009.png = main menu,
# inst2/053.png = OPTIONS panel, menuinput/035.png = car/track selection with 3D,
# race3/058.png = title logo), and the counts those images give are quoted below.
PROBES = [
    ("arcade", 250, 10, 385, 42, "yellow"),        # menu 374, title 0
    ("championship", 225, 52, 375, 84, "yellow"),  # menu 485, title 0
    ("load_game", 210, 92, 360, 124, "yellow"),    # menu 178, title 0
    ("options", 195, 132, 340, 164, "yellow"),     # menu 0, title 476 (the gold rim of the logo)
    ("link", 95, 286, 205, 316, "yellow"),         # menu 660, title 0
    ("network", 110, 370, 220, 400, "yellow"),     # menu 162, title 0
    ("back_red", 175, 205, 255, 240, "red"),       # OPTIONS panel 883, selection 141, else 0
    ("race_green", 555, 420, 635, 456, "green"),   # selection 1706, OPTIONS panel 141
    ("quit_red", 10, 410, 80, 440, "red"),         # any main-menu style screen ~980
]
PRED = {"yellow": is_yellow, "red": is_red, "green": is_green}


def count(img, x0, y0, x1, y1, kind):
    w, h, data, bpp = img
    pred = PRED[kind]
    n = 0
    for yy in range(max(0, y0), min(h, y1)):
        row = yy * w * bpp
        for xx in range(max(0, x0), min(w, x1)):
            o = row + xx * bpp
            if pred((data[o], data[o + 1], data[o + 2])):
                n += 1
    return n


def classify(img):
    """Return (state, counts) with state in title/menu/options/selection/racing/other.

    Scales are unknown before the first real race capture, so 'racing' is only the positive
    signal for now: lots of saturated colour on the right half, which the title logo (measured
    5776 colourful pixels) does not reach.
    """
    counts = {name: count(img, x0, y0, x1, y1, kind)
              for name, x0, y0, x1, y1, kind in PROBES}
    menu_plates = sum(1 for k in ("arcade", "championship", "load_game", "options",
                                  "link", "network") if counts[k] > 100)
    w, h, data, bpp = img
    colorful = 0
    for yy in range(40, min(h, 460), 2):
        row = yy * w * bpp
        for xx in range(340, min(w, 640), 2):
            o = row + xx * bpp
            r, g, b = data[o], data[o + 1], data[o + 2]
            if max(r, g, b) - min(r, g, b) > 45:
                colorful += 1
    counts["colorful"] = colorful
    # the RACE button first: the selection's yellow buttons fill the menu's plate boxes
    # too, and the selection once passed for the menu (out/baseline/race_orig, 2026-11-30)
    if counts["race_green"] > 800:
        return "selection", counts
    # and the QUIT arrow: a race's sand and buildings fill the plate boxes with yellow
    # (out/baseline/race_all, 2026-11-30)
    if menu_plates >= 3 and counts["quit_red"] > 300:
        return ("options" if counts["back_red"] > 300 else "menu"), counts
    if colorful > 20000:
        return "racing", counts
    if colorful < 9000:
        return "title", counts
    return "other", counts


def main(argv):
    for path in argv[1:]:
        try:
            img = load(path)
        except Exception as exc:                     # noqa: BLE001 - report and continue
            print("%-46s ERROR %s" % (os.path.basename(path), exc))
            continue
        state, counts = classify(img)
        print("%-46s %-10s %dx%d bpp=%d  %s"
              % (os.path.basename(path), state, img[0], img[1], img[3],
                 " ".join("%s=%d" % kv for kv in counts.items() if kv[1] > 100)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
