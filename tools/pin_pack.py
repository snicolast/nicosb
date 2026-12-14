"""Moves the game to another release of its art, its folder of Nico HD Packs.

Each folder of snicolast/nicohdpacks is published as releases of its own,
<folder>-<commit>, holding <folder>.zip (that repository's
.github/workflows/packs.yml). The release is written in third_party/deps.txt
(build.bat and CMakeLists.txt), with the zip's URL and its SHA256, and in
hub.toml's "HD pack" fetch too once the game has a hub.toml (NicoLauncher).

    python tools/pin_pack.py <release>    that release, e.g. nicosb-xxxxxxx
    python tools/pin_pack.py --latest     the newest release of this game's folder
    python tools/pin_pack.py --check      only check deps.txt (and hub.toml) (no download)
"""
import hashlib
import json
import re
import sys
import urllib.request
from pathlib import Path

PACK = "nicosb"    # this game's folder in Nico HD Packs
REPO = "snicolast/nicohdpacks"
ROOT = Path(__file__).resolve().parent.parent
DEPS = ROOT / "third_party" / "deps.txt"
HUB = ROOT / "hub.toml"
LINE = re.compile(r"^HDPack[ \t]+(\S+)[ \t]+(\S+)[ \t]+([0-9a-f]{64})[ \t]*$", re.M)
BLOCK = re.compile(r'(\[\[fetch\]\]\nname = "HD pack"\n)url = "[^"]*"\nsha256 = "[^"]*"\nto = "[^"]*"\n')


def check():
    m = LINE.search(DEPS.read_text(encoding="utf-8"))
    if not m:
        print("error: third_party/deps.txt has no HDPack line")
        return 1
    file, url, sha = m.groups()
    if not url.startswith(f"https://github.com/{REPO}/releases/download/{PACK}-") or not url.endswith(f"/{PACK}.zip"):
        print(f"error: the HD pack's URL is not a release of {PACK}: {url}")
        return 1
    if HUB.exists():
        import tomllib
        fetch = [f for f in tomllib.loads(HUB.read_text(encoding="utf-8")).get("fetch", []) if f.get("name") == "HD pack"]
        want = {"url": url, "sha256": sha, "to": f"third_party/downloads/{file}"}
        if len(fetch) != 1 or any(fetch[0].get(k) != v for k, v in want.items()):
            print("error: hub.toml's HD pack is not third_party/deps.txt's (python tools/pin_pack.py <release> writes both)")
            return 1
    print(f"HD pack: {url}")
    return 0


def latest():
    req = urllib.request.Request(f"https://api.github.com/repos/{REPO}/releases?per_page=100",
                                 headers={"Accept": "application/vnd.github+json"})
    with urllib.request.urlopen(req, timeout=60) as r:
        tags = [x["tag_name"] for x in json.load(r) if x["tag_name"].startswith(PACK + "-")]
    return tags[0] if tags else None   # newest first


def pin(tag):
    if not re.fullmatch(rf"{PACK}-[0-9a-f]{{7,40}}", tag):
        print(f"error: a release of {PACK}, such as {PACK}-1234abc")
        return 1
    url = f"https://github.com/{REPO}/releases/download/{tag}/{PACK}.zip"
    with urllib.request.urlopen(url, timeout=300) as r:
        sha = hashlib.sha256(r.read()).hexdigest()
    file = f"{tag}.zip"
    deps = DEPS.read_text(encoding="utf-8")
    if not LINE.search(deps):
        print("error: no HDPack line in third_party/deps.txt")
        return 1
    DEPS.write_text(LINE.sub(f"HDPack {file} {url} {sha}", deps), encoding="utf-8", newline="\n")
    written = "third_party/deps.txt"
    if HUB.exists():
        hub = HUB.read_text(encoding="utf-8")
        if not BLOCK.search(hub):
            print("error: no [[fetch]] named \"HD pack\" in hub.toml")
            return 1
        HUB.write_text(BLOCK.sub(rf'\g<1>url = "{url}"\nsha256 = "{sha}"\nto = "third_party/downloads/{file}"\n', hub),
                       encoding="utf-8", newline="\n")
        written += " and hub.toml"
    print(f"HD pack at {tag} (SHA256 {sha}): {written} written")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(1)
    if sys.argv[1] == "--check":
        sys.exit(check())
    if sys.argv[1] == "--latest":
        tag = latest()
        if not tag:
            print(f"error: no release of {PACK} in {REPO}")
            sys.exit(1)
        sys.exit(pin(tag))
    sys.exit(pin(sys.argv[1]))
