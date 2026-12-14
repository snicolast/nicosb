"""Reads a frame F9 saved (out/snaps/<time>_frame.bin, winapi_d3d.cpp): what was drawn, batch by
batch, and how far the polygons blended onto others with the depth test (shadows, lights) are from
the ones under them, in depth.

  python tools/snap_read.py out/snaps/<time>_frame.bin [--batches]

The depth is the polygons' rhw (1/w), the nearer the larger, as tl.vert draws it. For each
blended polygon's middle, the last polygon drawn before it that writes depth and covers that point
is "under" it; the gap is (blended - under) / under: below 0 the blended one is behind.
"""
import struct
import sys

VERT = struct.Struct("<4f2I2f")             # tl_frame.h's TLVert
BATCH = struct.Struct("<2Ii2If2I3f")        # TLBatch
BLEND, ZTEST, ZWRITE = 0x1, 0x200, 0x400


def read(path):
    b = open(path, "rb").read()
    magic, version, nv, ni, nb = struct.unpack_from("<5i", b, 0)
    if magic != 0x46425053 or version != 1:
        sys.exit("not an F9 frame")
    o = 20
    verts = [VERT.unpack_from(b, o + i * VERT.size) for i in range(nv)]
    o += nv * VERT.size
    idx = struct.unpack_from("<%dI" % ni, b, o)
    o += ni * 4
    batches = [BATCH.unpack_from(b, o + i * BATCH.size) for i in range(nb)]
    o += nb * BATCH.size
    hashes = struct.unpack_from("<%dQ" % nb, b, o)
    return verts, idx, batches, hashes


def bary(p, a, b, c):
    d = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1])
    if abs(d) < 1e-9:
        return None
    l0 = ((b[1] - c[1]) * (p[0] - c[0]) + (c[0] - b[0]) * (p[1] - c[1])) / d
    l1 = ((c[1] - a[1]) * (p[0] - c[0]) + (a[0] - c[0]) * (p[1] - c[1])) / d
    l2 = 1 - l0 - l1
    return (l0, l1, l2) if min(l0, l1, l2) >= -1e-6 else None


def main():
    path = sys.argv[1]
    verts, idx, batches, hashes = read(path)
    print("%d vertices, %d triangles, %d batches" % (len(verts), len(idx) // 3, len(batches)))
    if "--batches" in sys.argv:
        for i, (first, count, tex, key, flags, aref, *_r) in enumerate(batches):
            print("%4d  %5d tris  tex %016x  %s%s%s zfunc %d  flags %#06x" % (
                i, count // 3, hashes[i], "B" if key & BLEND else "-", "T" if key & ZTEST else "-",
                "W" if key & ZWRITE else "-", (key >> 11) & 15, flags))
    # the depth writers so far, as triangles of screen points and rhw
    under = []
    gaps = []
    for i, (first, count, tex, key, flags, *_r) in enumerate(batches):
        tris = [tuple(verts[idx[first + t * 3 + k]] for k in range(3)) for t in range(count // 3)]
        if key & BLEND and key & ZTEST:
            for tri in tris:
                p = (sum(v[0] for v in tri) / 3, sum(v[1] for v in tri) / 3)
                rhw = sum(v[3] for v in tri) / 3
                for j in range(len(under) - 1, -1, -1):
                    a, b, c, hw = under[j]
                    l = bary(p, a, b, c)
                    if l:
                        w = l[0] * hw[0] + l[1] * hw[1] + l[2] * hw[2]
                        gaps.append(((rhw - w) / w, i, hashes[i], rhw))
                        break
        elif key & ZWRITE and key & ZTEST:
            for tri in tris:
                under.append(tuple((v[0], v[1]) for v in tri) + (tuple(v[3] for v in tri),))
    if not gaps:
        print("no blended polygons over others")
        return
    gaps.sort()
    print("blended over others: %d; gap (blended - under) / under:" % len(gaps))
    for q in (0, 0.01, 0.05, 0.25, 0.5, 0.75, 0.95, 1):
        g = gaps[min(len(gaps) - 1, int(q * (len(gaps) - 1)))]
        print("  %4d%%  %+.2e  (batch %d, texture %016x, rhw %.2e)" % (q * 100, g[0], g[1], g[2], g[3]))
    behind = [g for g in gaps if g[0] < 0]
    print("behind: %d; by texture:" % len(behind))
    count = {}
    for g in behind:
        count[g[2]] = count.get(g[2], [0, 0.0])
        count[g[2]][0] += 1
        count[g[2]][1] = min(count[g[2]][1], g[0])
    for h, (n, worst) in sorted(count.items(), key=lambda kv: -kv[1][0])[:20]:
        print("  %016x  %4d  worst %+.2e" % (h, n, worst))


if __name__ == "__main__":
    main()
