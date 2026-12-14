"""Where the player's Speed Busters is, and whether it is the build we recompile.

Nothing from the game is copied into this repository: only a pointer to the
install, resolved in this order:

  1. --game-dir on the command line of any tool
  2. SPB_GAME_DIR in the environment
  3. game.path, a git-ignored file next to build.bat with the folder on one line
  4. GOG's own record of the install (registry, game id 1207658976)
  5. GOG's usual folders

The recompiler works on one exact SpeedBusters.exe: the GOG edition (MSVC 6.0,
linked 1999-10-05). The 1999 retail CD has a different program (Watcom, linked
1999-06-07, with RenderD3D6/Render3Dfx/rendergl3): every function and address
differs, so it is recognised and refused with a clear message.

  python tools/game.py              what it found and where from
  python tools/game.py --check      exit 1 unless it is the supported build
  python tools/game.py --set DIR    write game.path (DIR, or the SpeedBusters.exe in it)
"""
import argparse
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
POINTER = os.path.join(ROOT, "game.path")
EXE = "SpeedBusters.exe"
GOG_ID = "1207658976"

# The builds we know: SHA256 of SpeedBusters.exe -> (name, supported)
BUILDS = {
    "bd27b9b5e40bf453bb256c38355cf211cdcc9f958a80b1654293d639cb1e242a":
        ("GOG edition (MSVC 6.0, 1999-10-05, RenderD3D5)", True),
}
# The retail CD's exe, told apart by size without hashing it
RETAIL_SIZE = 1150976

# The files of the GOG build the port reads or replaces: path -> SHA256
GOG_FILES = {
    "RenderD3D5.dll": "e8780c90d406b8081db360ee97ae3fb9df75e78a65942b850e3ee56063b2c174",
    "CPA/DLL/menu.dll": "85aea58e66aaa804716467fc0b3e9bb24bd8b0b7b74e1d88843d45ca9f92e910",
    "video/Video.dll": "9207ca330fa14381ba1f5c13357210c6d51f1d565e0fd080680593ead58bc1ce",
}

GOG_FOLDERS = [
    r"C:\GOG Games\Speed Busters",
    r"D:\GOG Games\Speed Busters",
    r"C:\Program Files (x86)\GOG Galaxy\Games\Speed Busters",
    r"D:\Games\Speed Busters",
    r"C:\Games\Speed Busters",
]


def is_install(d):
    return bool(d) and os.path.isfile(os.path.join(d, EXE)) and os.path.isdir(os.path.join(d, "DataBin"))


def read_pointer():
    if os.path.exists(POINTER):
        for line in open(POINTER, encoding="utf-8-sig"):
            line = line.strip().strip('"')
            if line:
                return line
    return None


def gog_registry():
    try:
        import winreg
    except ImportError:
        return None
    for view in (winreg.KEY_WOW64_32KEY, winreg.KEY_WOW64_64KEY):
        try:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\GOG.com\Games\\" + GOG_ID,
                                0, winreg.KEY_READ | view) as k:
                return winreg.QueryValueEx(k, "path")[0]
        except OSError:
            pass
    return None


def resolve(explicit=None):
    for source, d in (("--game-dir", explicit),
                      ("SPB_GAME_DIR", os.environ.get("SPB_GAME_DIR")),
                      ("game.path", read_pointer()),
                      ("GOG registry", gog_registry())):
        if is_install(d):
            return os.path.abspath(d), source
    for d in GOG_FOLDERS:
        if is_install(d):
            return os.path.abspath(d), "probed"
    return None, None


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def identify(d):
    """(name, supported) of the install's SpeedBusters.exe."""
    exe = os.path.join(d, EXE)
    if os.path.getsize(exe) == RETAIL_SIZE:
        return "1999 retail CD (Watcom, 1999-06-07)", False
    return BUILDS.get(sha256(exe), ("unknown build", False))


def game_dir(explicit=None):
    d, _ = resolve(explicit)
    if not d:
        raise SystemExit("Speed Busters not found: python tools/game.py --set \"D:\\Games\\Speed Busters\"")
    return d


def file(name, explicit=None):
    """A file of the install: file('RenderD3D5.dll'), file('CPA/DLL/menu.dll')."""
    return os.path.join(game_dir(explicit), *name.split("/"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game-dir")
    ap.add_argument("--set", dest="set_dir", help="write game.path")
    ap.add_argument("--check", action="store_true", help="exit 1 unless it is the supported build")
    a = ap.parse_args()
    if a.set_dir and os.path.isfile(a.set_dir) and os.path.basename(a.set_dir).lower() == EXE.lower():
        a.set_dir = os.path.dirname(os.path.abspath(a.set_dir))     # its SpeedBusters.exe (NicoLauncher asks for it)
    if a.set_dir:
        if not is_install(a.set_dir):
            raise SystemExit("not a Speed Busters install (no %s and DataBin): %s" % (EXE, a.set_dir))
        open(POINTER, "w", encoding="utf-8").write(os.path.abspath(a.set_dir).rstrip("\\/") + "\n")
    d, source = resolve(a.game_dir or a.set_dir)
    if not d:
        print("Speed Busters not found. Install the GOG edition, or tell the build where it is:")
        print('  build.bat "D:\\Games\\Speed Busters"   (or set SPB_GAME_DIR)')
        return 1
    name, ok = identify(d)
    print("Speed Busters: %s (%s)" % (d, source))
    print("  %s: %s" % (EXE, name))
    if not ok:
        print("  This build is not supported: the port is made from the GOG edition's program.")
        return 1
    bad = [p for p, h in GOG_FILES.items()
           if not os.path.isfile(os.path.join(d, *p.split("/"))) or sha256(os.path.join(d, *p.split("/"))) != h]
    for p in bad:
        print("  warning: %s is missing or not the GOG one" % p)
    if source not in ("game.path", "--game-dir") or a.set_dir:
        open(POINTER, "w", encoding="utf-8").write(d + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
