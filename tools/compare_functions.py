"""Compares the exe's translation from Ghidra's list with the one found without it.

Translates SpeedBusters.exe twice, into out/compare/ghidra (--ghidra, needs
out/decomp/SpeedBusters.exe_functions.txt from tools/ghidra_functions.py) and
out/compare/found (as every build does), and compares them function by
function: which are only in one, and which are in both but were translated
differently (other instructions, other cases in a switch). The same C for a
function is the same behaviour; build/gen is not touched.

  python tools/compare_functions.py            the summary, and up to 40 of each
  python tools/compare_functions.py --all      every address
  python tools/compare_functions.py --diff 4a1b20   the two translations of one function
"""
import difflib
import glob
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "out", "compare")
LISTING = os.path.join(ROOT, "out", "decomp", "SpeedBusters.exe_functions.txt")
FUNC = re.compile(r"^/\* ([0-9a-f]{8}): \d+ instructions \*/\n(.*?)^}\n", re.M | re.S)


def translate(name, extra):
    d = os.path.join(OUT, name)
    r = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "x86recomp.py"), d, "all", "--split"] + extra,
                       cwd=ROOT, capture_output=True, text=True)
    print("%s: %s" % (name, (r.stdout.strip().splitlines() or ["(no output)"])[0]))
    if r.returncode:
        print(r.stdout + r.stderr)
        sys.exit(1)
    funcs = {}
    for path in glob.glob(os.path.join(d, "recomp_[0-9]*.c")):
        for m in FUNC.finditer(open(path, encoding="utf-8").read()):
            funcs[int(m.group(1), 16)] = m.group(0)
    return funcs


def main():
    args = sys.argv[1:]
    if not os.path.exists(LISTING):
        print("no %s: python tools/ghidra_functions.py first" % LISTING)
        return 1
    ghidra = translate("ghidra", ["--ghidra"])
    found = translate("found", [])
    if "--diff" in args:
        a = int(args[args.index("--diff") + 1], 16)
        sys.stdout.writelines(difflib.unified_diff(
            ghidra.get(a, "").splitlines(True), found.get(a, "").splitlines(True), "ghidra", "found"))
        return 0
    limit = None if "--all" in args else 40
    only_g = sorted(set(ghidra) - set(found))
    only_f = sorted(set(found) - set(ghidra))
    changed = sorted(a for a in set(ghidra) & set(found) if ghidra[a] != found[a])

    def show(title, addrs, note):
        print("\n%s: %d%s" % (title, len(addrs), note))
        if addrs:
            print("  " + " ".join("%08x" % a for a in addrs[:limit]) + (" ..." if limit and len(addrs) > limit else ""))

    print("\nIn both, the same C: %d" % (len(set(ghidra) & set(found)) - len(changed)))
    show("Only with Ghidra's list", only_g,
         " (if one of these runs, the game stops with \"... is not implemented\" or a missing function)")
    show("Only without it", only_f, " (found through calls or pointers; extra code does no harm)")
    show("In both, translated differently", changed, " (python tools/compare_functions.py --diff <address>)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
