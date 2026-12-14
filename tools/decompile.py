"""Decompile the 1998 renderer plugins with Ghidra 12.2 (headless).

  python tools/decompile.py                          # the three renderers, ABI functions only
  python tools/decompile.py -t rendergl3.dll         # one module, ABI functions
  python tools/decompile.py -t rendergl3.dll --all   # everything Ghidra knows

Output: out/decomp/<module>__<function>.c, plus <module>_index.txt and
<module>_functions.txt.  Cite those files (module + address) in docs/.
"""
import argparse
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import game
import peinfo

DEV = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Each PC keeps Ghidra and its JDK in its own place: SPB_GHIDRA (the ghidra_12.2_PUBLIC
# folder) and JAVA_HOME override these, else the first folder that exists is used
def _first(*dirs):
    return next((d for d in dirs if d and os.path.isdir(d)), dirs[-1])


GHIDRA = os.path.join(_first(os.environ.get("SPB_GHIDRA"),
                             r"C:\Apps\ReverseEng\ghidra\ghidra_12.2_PUBLIC",
                             r"C:\Apps\ReverseEng\ghidra_12.2_PUBLIC"), "support")
# (Ghidra 12.2 needs a JDK 25: JAVA_HOME only when it is one)
_jh = os.environ.get("JAVA_HOME") or ""
JDK = _first(_jh if "jdk-25" in _jh else None, r"C:\Apps\ReverseEng\jdk\jdk-25.0.5.1+2",
             r"C:\Apps\ReverseEng\jdk\jdk-21.0.12.1+1")
PROJ = os.path.join(DEV, "out", "ghidra")
OUT = os.path.join(DEV, "out", "decomp")
SCRIPTS = os.path.join(DEV, "tools", "ghidra")

ABI_NAMES = [
    "Init3DEngine", "Start3DEngine", "Close3DEngine", "ShutDown3DEngine",
    "GetAvailableAdaptersDLL", "GetBuffer[XYZ][23]D", "DisplayTriangles",
    "DisplayTrianglesCar", "DisplayQuadrilateres", "DisplayQuadrilateresCar",
    "ComputeProjections", "InitTxtPrjctDll", "Material2IdTextureDll",
    "IdTexture2AttrMapDll", "fn_lReplaceTexture", "fn_vGetTexCoords",
    "RescaleTexCoordsDll", "fn_vFreeTextureProject", "fn_vEnableFog",
    "fn_vFogSetColor", "fn_vSetFogSettings", "fn_vDisplaySprites3D",
    "Affichage3D", "AffichePageEcran", "fn_vDisplayForGrndPolice.*",
    "fn_vDisplayPoliceQuadrilatere", "TraceLigne", "TraceRectangle", "Trace_Cercle",
    "fn_WM.*", "InitFaceDll", "InitDesSpriteDll",
    "fn_vCalculNormalesPyramideVisionDll", "fn_vScreenCapture",
]
ABI = "|".join(ABI_NAMES)


def filter_arg(pattern):
    """cmd.exe eats the | of a regex on its way through analyzeHeadless.bat, so a
    multi-alternative filter is handed to the post-script as a file instead."""
    if "|" not in pattern:
        return pattern
    os.makedirs(PROJ, exist_ok=True)
    f = os.path.join(PROJ, "filter.txt")
    with open(f, "w", encoding="utf-8") as fh:
        fh.write("\n".join(pattern.split("|")) + "\n")
    return f


def exports_file(target):
    """name<TAB>rva table for Ghidra, which cannot read the Watcom export directory."""
    ex, _ = peinfo.exports(target)
    if not ex:
        return ""
    os.makedirs(PROJ, exist_ok=True)
    f = os.path.join(PROJ, os.path.basename(target) + ".exports.txt")
    with open(f, "w", encoding="utf-8") as fh:
        fh.write("# name rva\n")
        for n, r in ex:
            fh.write("%s\t%x\n" % (n, r))
    print("   %d exports" % len(ex))
    return f


def run(target, pattern):
    env = dict(os.environ, JAVA_HOME=JDK)
    os.makedirs(PROJ, exist_ok=True)
    os.makedirs(OUT, exist_ok=True)
    name = os.path.basename(target)
    post = ["-scriptPath", SCRIPTS, "-postScript", "SbDecompile.java", OUT,
            filter_arg(pattern), exports_file(target)]
    headless = os.path.join(GHIDRA, "analyzeHeadless.bat")
    # always -import -overwrite: -process only sees files already in the project,
    # which silently skipped every module after the first
    cmd = [headless, PROJ, "speedbusters", "-import", target, "-overwrite"] + post
    print("running Ghidra on", name, flush=True)
    r = subprocess.run(cmd, env=env, cwd=DEV, capture_output=True, text=True,
                       encoding="utf-8", errors="replace")
    out = (r.stdout or "") + (r.stderr or "")
    keep = [l.strip()[:170] for l in out.splitlines()
            if re.search(r"SbDecompile|ERROR|Exception|ANALYSIS|IMPORTING|PROCESSING|language", l, re.I)]
    for line in keep[-20:]:
        print("   ", line)
    if r.returncode:
        for line in out.splitlines()[-20:]:
            print("  |", line.strip()[:170])
    return r.returncode


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("-t", "--target", action="append",
                    help="file in the game folder, or an absolute path (default: the three renderers)")
    ap.add_argument("-f", "--filter", default=None, help="regex over function names (default: the ABI)")
    ap.add_argument("--all", action="store_true", help="decompile everything Ghidra knows")
    ap.add_argument("--game-dir", default=None, help="Speed Busters install (default: see tools/game.py)")
    a = ap.parse_args()
    game_dir = game.game_dir(a.game_dir)
    targets = a.target or ["RenderD3D5.dll"]
    pattern = ".*" if a.all else (a.filter or ABI)
    code = 0
    for t in targets:
        code |= run(t if os.path.isabs(t) else os.path.join(game_dir, t), pattern)
    made = [f for f in os.listdir(OUT) if f.endswith(".c")] if os.path.isdir(OUT) else []
    print("decompiled files:", len(made))
    sys.exit(code)
