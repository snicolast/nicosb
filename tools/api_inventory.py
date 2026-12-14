"""docs/api_inventory.md from an API log (step 5, milestone 1; docs/phase5_plan.md).

  python tools/spb_run.py --bridge --own3d --plan tools/race_plan.json --autopilot \
         --seconds 100 --tag api --api-log
  python tools/api_inventory.py out/trace/api_api.txt "title to a race, 100 s (test PC)"

The log (oracle/spbhook.c, SPB_API_LOG) counts every call the game's modules make
through an import slot, and through what they get from a system DLL with
GetProcAddress (importer marked *). The inventory is what our own 64-bit program has
to answer: per system DLL, the functions called, by which modules and how often, and
the ones imported but never called in the run.
"""
import collections
import datetime
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    path = sys.argv[1]
    what = sys.argv[2] if len(sys.argv) > 2 else "one run"
    rows = []
    for line in open(path, encoding="latin1"):
        if line.startswith("#") or not line.strip():
            continue
        n, importer, dll, fn = line.rstrip("\n").split("\t")
        rows.append((int(n), importer, dll.upper().replace(".DLL", ""), fn))
    by = collections.defaultdict(lambda: collections.defaultdict(lambda: [0, set()]))
    for n, importer, dll, fn in rows:
        e = by[dll][fn]
        e[0] += n
        e[1].add(importer)
    called = sum(1 for d in by.values() for e in d.values() if e[0])
    total = sum(len(d) for d in by.values())
    out = ["# What the game calls of Windows and DirectX",
           "",
           "Step 5, milestone 1 (`docs/phase5_plan.md`): the functions our own 64-bit program",
           "has to answer. Made by `tools/api_inventory.py` from the oracle's API log",
           "(`spb_run.py --api-log`): %s, %s." % (what, datetime.date.today().isoformat()),
           "",
           "**%d of the %d imported functions were called.** A `*` marks a function the module" % (called, total),
           "got with `GetProcAddress`. COM methods (DirectDraw, Direct3D, DirectInput and",
           "DirectSound objects) are not imports: they are not counted here. Counts are of",
           "this run; the menus' other screens, a championship, the network and the videos",
           "call more.",
           ""]
    order = sorted(by, key=lambda d: -sum(e[0] for e in by[d].values()))
    out += ["| DLL | called | imported | calls |", "|---|---|---|---|"]
    for dll in order:
        d = by[dll]
        out.append("| %s | %d | %d | %s |" % (dll, sum(1 for e in d.values() if e[0]), len(d),
                                            format(sum(e[0] for e in d.values()), ",")))
    for dll in order:
        d = by[dll]
        hit = sorted(((e[0], fn, e[1]) for fn, e in d.items() if e[0]), key=lambda x: (-x[0], x[1]))
        miss = sorted(fn for fn, e in d.items() if not e[0])
        out += ["", "## %s" % dll, ""]
        if hit:
            out += ["| function | calls | called by |", "|---|---|---|"]
            for n, fn, who in hit:
                out.append("| `%s` | %s | %s |" % (fn, format(n, ","), ", ".join(sorted(who))))
        if miss:
            out += ["", "Imported, not called: " + ", ".join("`%s`" % f for f in miss) + "."]
    text = "\n".join(out) + "\n"
    dst = os.path.join(ROOT, "docs", "api_inventory.md")
    open(dst, "w", encoding="utf-8", newline="\n").write(text)
    print("%d of %d functions called -> %s" % (called, total, dst))


if __name__ == "__main__":
    main()
