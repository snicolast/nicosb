"""Find the translated functions that break the game, by halves.

Runs the game (tools/spb_run.py --bridge --own3d --autopilot) with a base set of
translated functions that is known to work plus part of the suspects, and judges
each run:

  default   good when the game is drawing frames at the end of it (the proxy's
            per-second count)
  --stuck   good when the cars get round the track at the full frame rate: the
            autopilot starts a race (tools/race_plan.json) with the bridge not waiting
            for the display (SPB_VK_NOVSYNC, ~118 frames a second), and the player's dot
            on the minimap must move. The recompiled build at that rate left every car
            stuck by the start (a 120 Hz screen, 2026-11-30).
  --flat    good when the selection screen's 3D is not squashed flat: the autopilot
            goes from the title to the car/track selection, and the bridge's
            "tl check" lines (oracle/display_bridge.c) count the triangles with all
            three corners on one screen row. The recompiled x87 build drew every
            vertex on the viewport's centre row (2026-11-30).

Each bad function found is printed and left out of the rest.

  python tools/recomp_bisect.py BASE_FILE SUSPECTS_FILE [--seconds 30] [--flat | --stuck]
(both files: hex addresses separated by spaces, as out/recomp_nox87.txt)

The runs need the PC to themselves for a while (a window comes and goes per run).
A game that is already running stops the bisection: it may be someone playing.
"""
import argparse
import json
import os
import re
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUN = 0
CRASH_BAD = False


class Inconclusive(Exception):
    pass


def blue_dot(img):
    """The player's dot on the race's minimap (640x480 frame), or None."""
    w, h, d, _ = img
    xs, ys = [], []
    for y in range(345, 446):
        for x in range(12, 110):
            o = (y * w + x) * 3
            r, g, b = d[o], d[o + 1], d[o + 2]
            if b > 180 and r < 90 and b - g > 40:
                xs.append(x)
                ys.append(y)
    return (sum(xs) / len(xs), sum(ys) / len(ys)) if len(xs) > 10 else None


SAMPLES = {}


def sample(tag, stop):
    """Every 2 s while the run lasts: where the player's dot is, during the race."""
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import spb_run
    import spb_screen
    path = os.path.join(ROOT, "out", "trace", "frame_%s.bin" % tag)
    out = SAMPLES.setdefault(tag, [])
    while not stop.wait(2.0):
        try:
            img = spb_run.load_frame_dump(path)
            if spb_screen.classify(img)[0] == "racing":
                dot = blue_dot(img)
                if dot:
                    out.append(dot)
        except Exception:                           # noqa: BLE001 - a frame being replaced
            pass


def run(base, subset, seconds, mode):
    global RUN
    flat = mode == "flat"
    RUN += 1
    tag = "bisect%d" % RUN
    listing = os.path.join(ROOT, "out", "trace", "bisect_list.txt")
    with open(listing, "w") as f:
        f.write(" ".join(base + subset))
    plan = []
    if flat:                    # the menus only take the mouse: ARCADE, then stay on the selection
        plan = ["--plan", os.path.join(ROOT, "out", "trace", "bisect_plan.json")]
        with open(plan[1], "w") as f:
            json.dump({"menu": [[["mouse", 280, 28, 0], ["mouse", 280, 28, 1], ["mouse", 280, 28, 0]]],
                       "options": [], "selection": []}, f)
    extra = []
    if mode == "stuck":
        plan = ["--plan", os.path.join(ROOT, "tools", "race_plan.json")]
        extra = ["--env", "SPB_VK_NOVSYNC=1"]
    cmd = [sys.executable, os.path.join(ROOT, "tools", "spb_run.py"), "--bridge", "--own3d"] + plan + [
           "--seconds", str(seconds), "--tag", tag, "--autopilot",
           "--env", "SPB_RECOMP=@" + listing, "--env", "SPB_KEEP_ACTIVE=1"] + extra
    stop = threading.Event()
    sampler = threading.Thread(target=sample, args=(tag, stop), daemon=True)
    if mode == "stuck":
        frame = os.path.join(ROOT, "out", "trace", "frame_%s.bin" % tag)
        if os.path.exists(frame):
            os.remove(frame)
        sampler.start()
    out = subprocess.run(cmd, capture_output=True, text=True).stdout
    if "already running" in out:            # the last run's game may still be closing
        time.sleep(15)
        out = subprocess.run(cmd, capture_output=True, text=True).stdout
    stop.set()
    if sampler.is_alive():
        sampler.join()
    if "already running" in out:
        print("Speed Busters is already running: stopping here.", flush=True)
        sys.exit(2)
    return tag


def frames_good(tag):
    frames = 0
    log = os.path.join(ROOT, "out", "trace", "render_%s.log" % tag)
    if os.path.exists(log):
        for line in open(log, encoding="latin1"):
            m = re.search(r"per second \(frames \d+\): _Affichage3D@28=(\d+)", line)
            if m:
                frames = int(m.group(1))
            elif "per second" in line:
                frames = 0
    return frames > 30, "%d frames/s at the end" % frames


def flat_good(tag):
    """The selection screen's frames: the 3D ones (100+ triangles)."""
    seen = []
    for name in ("render_%s.log", "hook_%s.log"):
        log = os.path.join(ROOT, "out", "trace", name % tag)
        if os.path.exists(log):
            for line in open(log, encoding="latin1"):
                m = re.search(r"tl check: frame \d+, (\d+) triangles, (\d+) flat", line)
                if m and int(m.group(1)) >= 100:
                    seen.append((int(m.group(1)), int(m.group(2))))
    if len(seen) < 2:
        raise Inconclusive("never reached a screen with 3D")
    tris, flat = seen[-1]
    return flat * 4 < tris, "%d of %d triangles flat" % (flat, tris)


def moving_good(tag):
    """The player's dot on the minimap during the race: how far it got from its start."""
    dots = SAMPLES.get(tag, [])
    if len(dots) < 5:
        raise Inconclusive("never saw a race (%d samples)" % len(dots))
    x0, y0 = dots[0]
    far = max(((x - x0) ** 2 + (y - y0) ** 2) ** 0.5 for x, y in dots)
    return far > 20, "the player's dot moved %.0f px on the minimap" % far


def good(base, subset, seconds, mode):
    for attempt in range(2):
        tag = run(base, subset, seconds, mode)
        try:
            ok, why = {"flat": flat_good, "stuck": moving_good}.get(mode, frames_good)(tag)
        except Inconclusive as exc:
            if CRASH_BAD:                   # --crash-bad: never getting there is a failure too
                print("  run %d: %d suspects -> BAD (%s)" % (RUN, len(subset), exc), flush=True)
                return False
            print("  run %d: %s, again" % (RUN, exc), flush=True)
            continue
        print("  run %d: %d suspects -> %s (%s)" % (RUN, len(subset), "good" if ok else "BAD", why), flush=True)
        return ok
    print("  two runs without an answer: stopping here.", flush=True)
    sys.exit(3)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("base")
    ap.add_argument("suspects")
    ap.add_argument("--seconds", type=int, default=30)
    ap.add_argument("--flat", action="store_true", help="judge by the selection screen's 3D (see above)")
    ap.add_argument("--crash-bad", action="store_true",
                    help="a run that never reaches the screen judged counts as bad (a crash)")
    ap.add_argument("--stuck", action="store_true", help="judge by the cars getting round a race (see above)")
    a = ap.parse_args()
    global CRASH_BAD
    CRASH_BAD = a.crash_bad
    mode = "flat" if a.flat else "stuck" if a.stuck else "frames"
    base = open(a.base).read().split()
    todo = open(a.suspects).read().split()
    print("base %d functions, %d suspects" % (len(base), len(todo)), flush=True)
    if not good(base, [], a.seconds, mode):
        print("the base alone is bad: nothing to bisect", flush=True)
        return
    bad = []
    while todo and not good(base, todo, a.seconds, mode):
        part = todo
        while len(part) > 1:                       # halve until one bad function is left
            half = part[:len(part) // 2]
            part = part[len(half):] if good(base, half, a.seconds, mode) else half
        print("BAD FUNCTION: %s" % part[0], flush=True)
        bad.append(part[0])
        todo = [f for f in todo if f != part[0]]
    print("bad:", " ".join(bad))
    print("good:", " ".join(todo))


if __name__ == "__main__":
    main()
