"""PE helpers for the Watcom-built 1998 binaries.

Their PE headers are unusual: the import/export/resource data directories are
zeroed or carry bogus file offsets, so everything is resolved by hand through
the section table (the imports really live in a `.idata` section).
"""
import struct

def _sections(d):
    e = struct.unpack_from("<I", d, 0x3c)[0]
    nsec, = struct.unpack_from("<H", d, e + 6)
    optsz, = struct.unpack_from("<H", d, e + 20)
    magic, = struct.unpack_from("<H", d, e + 24)
    so = e + 24 + optsz
    secs = []
    for i in range(nsec):
        name = d[so + i * 40: so + i * 40 + 8].rstrip(b"\0").decode("latin1", "replace")
        vsz, va, rsz, pr = struct.unpack_from("<IIII", d, so + i * 40 + 8)
        secs.append([name, va, vsz, pr, rsz])
    for s in secs:
        # Watcom leaves VirtualSize 0: derive the extent from the next section
        others = [t[1] for t in secs if t[1] > s[1]]
        end = min(others) if others else s[1] + max(s[2], s[4], 0x1000)
        s.append(end)
    return secs, struct.unpack_from("<I", d, e + 24 + 28)[0], magic

def offsets(data):
    secs, image_base, _ = _sections(data)
    def off(rva):
        for name, va, vsz, pr, rsz, end in secs:
            if va <= rva < end and pr:
                o = pr + (rva - va)
                if 0 <= o < len(data):
                    return o
        return None
    return off, image_base, secs

def dir_entry(data, index):
    """RVA of a data directory entry (MSVC-built modules fill them, Watcom ones do not)."""
    e = struct.unpack_from("<I", data, 0x3c)[0]
    magic, = struct.unpack_from("<H", data, e + 24)
    ddoff = e + 24 + (96 if magic == 0x10b else 112)
    rva, size = struct.unpack_from("<II", data, ddoff + index * 8)
    return rva or None


def _cstr(d, o):
    if o is None or o >= len(d):
        return None
    z = d.find(b"\0", o)
    if z < 0 or z - o > 200 or not all(32 < c < 127 for c in d[o:z]):
        return None
    return d[o:z].decode("latin1")

def exports(path):
    """[(name, rva)] — number of names is capped because Watcom pads the table."""
    d = open(path, "rb").read()
    off, image_base, _ = offsets(d)
    # the export directory is found by scanning for the section named .edata
    secs, _, _ = _sections(d)
    ed = next((s for s in secs if s[0] == ".edata"), None)
    eo = off(ed[1]) if ed else off(dir_entry(d, 0) or 0)
    if eo is None:
        return [], image_base
    _, _, _, name_ptr, ord_base, nfuncs, nnames, addr_funcs, addr_names, addr_ords = \
        struct.unpack_from("<IIIIIIIIII", d, eo)
    fo, na, ao = off(addr_funcs), off(addr_names), off(addr_ords)
    out = []
    if not fo or not na:
        return out, image_base
    for i in range(min(nnames, 512)):
        nm = _cstr(d, off(struct.unpack_from("<I", d, na + i * 4)[0]))
        if nm is None:
            break
        # the name table is alphabetical and the address table is by ordinal:
        # only AddressOfNameOrdinals links the two, skipping it mislabels every
        # function (caught comparing against rizin, which gets it right)
        slot = i
        if ao is not None:
            slot = struct.unpack_from("<H", d, ao + i * 2)[0]
        if slot * 4 + 4 > len(d) or fo + slot * 4 >= len(d):
            break
        rva = struct.unpack_from("<I", d, fo + slot * 4)[0]
        if rva == 0 or rva > 0x400000:
            break
        out.append((nm, rva))
    return out, image_base

def imports(path):
    """[(dll, [function names])] from the `.idata` section."""
    d = open(path, "rb").read()
    off, _, _ = offsets(d)
    secs, _, _ = _sections(d)
    idata = next((s for s in secs if s[0] == ".idata"), None)
    if not idata:
        return []
    o = idata[3]
    out = []
    for i in range(48):
        desc = d[o + i * 20: o + i * 20 + 20]
        if len(desc) < 20:
            break
        oft, _, _, name_ptr, ft = struct.unpack("<IIIII", desc)
        nm = _cstr(d, off(name_ptr))
        if not nm:
            break
        funcs, t = [], off(oft) or off(ft)
        if t:
            for j in range(4000):
                th = struct.unpack_from("<I", d, t + j * 4)[0]
                if th == 0:
                    break
                if th & 0x80000000:
                    funcs.append("#%d" % (th & 0xFFFF))
                else:
                    s = _cstr(d, off(th & 0x7FFFFFFF))
                    if s is None:
                        break
                    funcs.append(s)
        out.append((nm, funcs))
    return out

if __name__ == "__main__":
    import sys, os
    args = sys.argv[1:]
    if not args:                      # default: the GOG program and its renderer
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import game
        args = [game.file(n) for n in ("SpeedBusters.exe", "RenderD3D5.dll")]
    for p in args:
        ex, base = exports(p)
        print("==", os.path.basename(p), "imagebase", hex(base), "exports", len(ex))
        for n, r in ex:
            print("   %-46s %#x" % (n, r))
        for dll, fs in imports(p):
            print("   IMPORT %-16s (%d) %s" % (dll, len(fs), ", ".join(fs[:8])))
