"""The list of functions Ghidra finds in one of the game's modules, for the translator
(tools/x86recomp.py ... all): out/decomp/<module>_functions.txt, one "address name"
line each, as tools/decompile.py --all writes it.

  python tools/ghidra_functions.py                    # SpeedBusters.exe
  python tools/ghidra_functions.py RenderD3D5.dll

It runs Ghidra's analysis through PyGhidra (pip install pyghidra, or the wheels in
Ghidra's Ghidra/Features/PyGhidra/pypkg/dist), without Ghidra's script host: on the test PC,
with Ghidra 12.2 and JDK 25, that host (Felix) stops with "The data file must be
inside the data dir", so decompile.py cannot run there (2026-11-30). About a minute.
Ghidra and the JDK are found as decompile.py finds them (SPB_GHIDRA, JAVA_HOME).
"""
import os
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)
import decompile
import game
# tools/ghidra (decompile.py's Java scripts) would stand for PyGhidra's "ghidra" package
sys.path[:] = [p for p in sys.path if os.path.abspath(p or ".") != TOOLS]

DEV = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    module = sys.argv[1] if len(sys.argv) > 1 else "SpeedBusters.exe"
    target = game.file(module)
    out = os.path.join(DEV, "out", "decomp", module + "_functions.txt")
    proj = os.path.join(DEV, "out", "ghidra_py")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    os.makedirs(proj, exist_ok=True)
    os.environ["GHIDRA_INSTALL_DIR"] = os.path.dirname(decompile.GHIDRA)
    os.environ["JAVA_HOME"] = decompile.JDK
    import pyghidra
    pyghidra.start()
    from ghidra.base.project import GhidraProject
    from java.io import File
    gp = GhidraProject.createProject(proj, os.path.splitext(module)[0], True)
    try:
        prog = gp.importProgram(File(target))
        GhidraProject.analyze(prog)
        n = 0
        with open(out, "w", encoding="utf-8") as f:
            for fn in prog.getFunctionManager().getFunctions(True):
                f.write("%s\t%s%s\n" % (fn.getEntryPoint(), fn.getName(), "\tthunk" if fn.isThunk() else ""))
                n += 1
    finally:
        gp.close()
    print("%d functions -> %s" % (n, out))


if __name__ == "__main__":
    main()
