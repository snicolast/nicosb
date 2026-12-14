"""Runs the 64-bit SpeedBusters.exe by itself (nobody at the keyboard): its frames
come from SPB_FRAME_DUMP and its keys go to its own window as messages, so neither
the desktop nor the focus matters and nobody else's window gets anything.

  python tools/host_run.py --seconds 40 --keys "12:enter,16:down,17:enter" --tag menus
  python tools/host_run.py --seconds 90 --autopilot --plan tools/race_plan.json --tag race

A key's time is seconds since the window appeared. The frames that differ go to
out/host/<tag>/<seconds>.png and the program's output to log.txt there (git-ignored:
they are the game's pictures).
"""
import argparse, ctypes, json, os, subprocess, sys, time
from ctypes import wintypes

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import spb_run as run

ROOT = run.ROOT
CLASS = "SpeedBustersNative"


def save(path, img):
    from PIL import Image
    w, h, rgb, _ = img
    Image.frombytes("RGB", (w, h), rgb).save(path)


def press(hwnd, name, up=None):
    """Down and up again; only one of them with up=False or True."""
    vk, sc = run.VK[name.upper()], run.DIK.get(name.upper()) or run.u32.MapVirtualKeyW(run.VK[name.upper()], 0)
    l = 1 | (sc & 0x7f) << 16 | (0x1000000 if sc & 0x80 else 0)
    if up is not True:
        run.u.PostMessageW(hwnd, run.WM_KEYDOWN, vk, l)
    if up is None:
        time.sleep(0.12)                # longer than a frame: the game looks at its state
    if up is not False:
        run.u.PostMessageW(hwnd, run.WM_KEYUP, vk, l | 0xC0000000 - (1 << 32))


def mouse(hwnd, x, y, buttons, was=[0]):
    """The picture's x, y (640x480) in the window's pixels, as vk_present.c fits it."""
    r = wintypes.RECT()
    run.u.GetClientRect(hwnd, ctypes.byref(r))
    scale = min(r.right / 640, r.bottom / 480)
    px, py = int((r.right - 640 * scale) / 2 + (x + 0.5) * scale), int((r.bottom - 480 * scale) / 2 + (y + 0.5) * scale)
    l = py << 16 | px
    run.u.PostMessageW(hwnd, 0x200, buttons, l)                         # WM_MOUSEMOVE
    if buttons != was[0]:
        run.u.PostMessageW(hwnd, 0x201 if buttons else 0x202, buttons, l)   # WM_LBUTTONDOWN, UP
    was[0] = buttons


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(ROOT, "SpeedBusters.exe"))
    ap.add_argument("--args", default="")
    ap.add_argument("--seconds", type=float, default=30)
    ap.add_argument("--tag", default="run")
    ap.add_argument("--keys", default="", help="'T:key' separated by commas, T in seconds since the window appeared")
    ap.add_argument("--autopilot", action="store_true", help="spb_run.py's: look at the screen and go to a race")
    ap.add_argument("--plan", default=None, help="with --autopilot: spb_run.py's --plan (tools/race_plan.json)")
    ap.add_argument("--save", default=None, help="the folder of saved files (default out/host/<tag>/save, emptied)")
    a = ap.parse_args()
    out = os.path.join(ROOT, "out", "host", a.tag)
    os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):
        if f.endswith(".png"):
            os.remove(os.path.join(out, f))
    frame = os.path.join(out, "frame.bin")
    if os.path.exists(frame):
        os.remove(frame)
    # (a window as big as the picture: a page in it is as the game made it, unscaled)
    env = dict(os.environ, SPB_MENU=os.environ.get("SPB_MENU", "0"), SPB_KEEP_ACTIVE="1", SPB_WINDOW="640x480", SPB_FRAME_DUMP=frame,
               SPB_GAME_DIR=run.GAME_DIR, SPB_SAVE_DIR=a.save or os.path.join(out, "save"))
    log = open(os.path.join(out, "log.txt"), "w", encoding="utf-8")
    proc = subprocess.Popen([a.exe] + a.args.split(), cwd=ROOT, env=env, stdout=log, stderr=log)
    keys, hwnd, t0, last, auto = run.parse_keys(a.keys.split(",")), None, time.time(), None, {}
    if a.plan:
        for k, v in json.load(open(a.plan)).items():
            run.AUTOPILOT_STRATEGIES[k] = [[tuple(x) for x in plan] for plan in v]
    run.UNATTENDED.update(frame=frame)
    run.inject_mouse = lambda x, y, b: mouse(hwnd, x, y, b)
    run.inject_hold = lambda names: [press(hwnd, n, up=False) for n in names]
    run.post_keys_to = lambda *_: None          # (its keys for the 32-bit game, which need the focus)
    run.inject_keys = lambda names, h=None: [(press(hwnd, n), time.sleep(0.25)) for n in names]
    try:
        while time.time() - t0 < a.seconds and proc.poll() is None:
            time.sleep(0.1)
            if not hwnd:
                hwnd = next((h for h, _, cls, pid in run.top_windows() if cls == CLASS and pid == proc.pid), None)
                if hwnd:
                    t0 = time.time()
                continue
            now = time.time() - t0
            for k in [k for k in keys if k[0] is None or now >= k[0]]:
                keys.remove(k)
                press(hwnd, k[1])
            if not os.path.exists(frame):
                continue
            try:
                img = run.load_frame_dump(frame)
            except OSError:                     # being replaced
                continue
            if img != last:
                last = img
                save(os.path.join(out, "%05.1f.png" % now), img)
            if a.autopilot:
                line = run.autopilot_step(hwnd, None, "both", auto)
                if "cooldown" not in line and "idle" not in line:
                    print("%5.1f %s" % (now, line))
        print("exit code %s" % proc.poll() if proc.poll() is not None else "time up")
    finally:
        if proc.poll() is None:
            run.u.PostMessageW(hwnd, run.WM_CLOSE, 0, 0) if hwnd else None
            try:
                proc.wait(3)
                print("closed by itself: %s" % proc.returncode)
            except subprocess.TimeoutExpired:
                proc.kill()
                print("had to be killed")
        log.close()


if __name__ == "__main__":
    main()
