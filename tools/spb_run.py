"""Baseline harness: run the original SpeedBusters.exe, auto-answer its Win32
dialogs, screenshot the screen and dump the text of every dialog it shows.

  python tools/spb_run.py --renderer 1 --seconds 12 --tag r1
  python tools/spb_run.py --trace --seconds 12 --tag trace     # injects spbhook.dll
"""
import argparse, ctypes, os, re, shutil, struct, subprocess, sys, time
from ctypes import wintypes

import sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import game as _game
GAME_DIR = _game.game_dir()
EXE = os.path.join(GAME_DIR, "SpeedBusters.exe")
INI = os.path.join(GAME_DIR, "SPB.ini")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "out", "baseline")
TRACE = os.path.join(ROOT, "out", "trace")
# virtual-key codes (ctypes.wintypes has no VK_* names)
VK = {"RETURN": 0x0D, "ENTER": 0x0D, "ESCAPE": 0x1B, "LEFT": 0x25, "UP": 0x26,
      "RIGHT": 0x27, "DOWN": 0x28, "SPACE": 0x20, "TAB": 0x09, "SHIFT": 0x10,
      "CONTROL": 0x11, "F1": 0x70, "F2": 0x71, "F3": 0x72, "F4": 0x73}
VK.update({c: ord(c) for c in "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"})
SHOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "shot.ps1")
# the oracle, built by tools/build_oracle.bat
LOADER = os.path.join(ROOT, "build", "oracle", "bin", "spbloader.exe")
PROXY = os.path.join(ROOT, "build", "oracle", "bin", "spb_render_proxy.dll")
u, k32 = ctypes.windll.user32, ctypes.windll.kernel32
CB = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
WM_KEYDOWN, WM_KEYUP, VK_RETURN = 0x0100, 0x0101, 0x0D
WM_CLOSE = 0x0010
BM_CLICK = 0x00F5
DIALOG_CLASS = "#32770"
GAME_CLASS = "Fenetre Speed Busters"          # RegisterClassA in SpeedBusters.exe @0x403264
KILL_NAMES = {"speedbusters.exe", "spbloader.exe"}
IDOK, IDCANCEL, IDABORT, IDRETRY, IDIGNORE = 1, 2, 3, 4, 5
BUTTON_IDS = (IDOK, 1, 2)                     # OK / Cancel / the game's own buttons
# The dialogs the game itself owns are answered with Enter; foreign ones (the CRT's
# "Debug Error!", "Windows GUI Failure"…) are answered by button id, preferring the one
# that keeps the process alive: Ignore, then TryAgain, then OK/Cancel. Abort would kill it.
GAME_DIALOG_TITLES = {"Speed Busters - Graphic options", "Speed Busters - Direct3D",
                      "Speed Busters", "Speed Busters Fatal error", "Error"}
FOREIGN_BUTTON_IDS = (IDIGNORE, IDCANCEL, IDOK)   # Ignore keeps it alive; never Abort(3)/Retry(4)

def top_windows():
    out = []
    def cb(h, _):
        if u.IsWindowVisible(h):
            t = ctypes.create_unicode_buffer(512); u.GetWindowTextW(h, t, 512)
            c = ctypes.create_unicode_buffer(256); u.GetClassNameW(h, c, 256)
            pid = wintypes.DWORD()
            u.GetWindowThreadProcessId(h, ctypes.byref(pid))
            out.append((h, t.value or "", c.value or "", pid.value))
        return True
    u.EnumWindows(CB(cb), 0)
    return out

def dialog_text(h):
    texts = []
    def cb(ch, _):
        c = ctypes.create_unicode_buffer(256); u.GetClassNameW(ch, c, 256)
        if c.value in ("Static", "Button", "Edit", "ComboLBox", "ListBox"):
            t = ctypes.create_unicode_buffer(1024); u.GetWindowTextW(ch, t, 1024)
            if t.value: texts.append(t.value)
        return True
    u.EnumChildWindows(h, CB(cb), 0)
    return texts

def press_child(hwnd, ids):
    """Click the first child button whose control id is in ids (order matters)."""
    hit = []
    def cb(ch, _):
        c = ctypes.create_unicode_buffer(256); u.GetClassNameW(ch, c, 256)
        if c.value == "Button":
            bid = u.GetDlgCtrlID(ch)
            t = ctypes.create_unicode_buffer(128); u.GetWindowTextW(ch, t, 128)
            if bid in ids:
                hit.append((bid, t.value))
                u.PostMessageW(ch, BM_CLICK, 0, 0)
                return False
        return True
    u.EnumChildWindows(hwnd, CB(cb), 0)
    return hit

def game_pids(names=("SpeedBusters.exe", "spbloader.exe")):
    pids = set()
    for name in names:
        r = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {name}", "/FO", "CSV", "/NH"],
                           capture_output=True, text=True).stdout
        pids |= {int(m.group(1)) for m in re.finditer(rf'"{name}",(\d+)', r)}
    return pids

def child_pid():
    """The pid spbloader created: the windows belong to it, and it is the only reliable
    way to know whether the game is still there (tasklist by name also matches leftovers
    from previous runs)."""
    try:
        return int(open(os.path.join(TRACE, "game.pid")).read().strip())
    except Exception:
        return None


def alive(pid):
    if not pid:
        return bool(game_pids())
    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    h = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not h:
        return False
    code = wintypes.DWORD()
    ok = k32.GetExitCodeProcess(h, ctypes.byref(code))
    k32.CloseHandle(h)
    return bool(ok) and code.value == 259      # STILL_ACTIVE


def parse_keys(items):
    """'enter,5:down,12.5:enter' -> [(None,'enter'), (5.0,'down'), (12.5,'enter')].
    A 'T:' prefix means: send it T seconds after the game window first appeared, which is
    how we walk menus (they are timed, and blasting every key at once just skips them)."""
    out = []
    for raw in items:
        k = raw.strip()
        t = None
        if ':' in k:
            ts, _, k = k.partition(':')
            try:
                t = float(ts)
            except ValueError:
                pass
        if k:
            out.append((t, k))
    return out


# The game's menus do not read posted WM_KEYDOWN (they poll the raw keyboard), so we also
# inject real key events with SendInput while its window is in the foreground.
KEYEVENTF_EXTENDEDKEY, KEYEVENTF_KEYUP = 0x0001, 0x0002
INPUT_KEYBOARD = 1

class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wintypes.WORD), ("wScan", wintypes.WORD),
                ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD),
                ("dwExtraInfo", ctypes.POINTER(wintypes.ULONG))]

class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD),
                ("dwExtraInfo", ctypes.POINTER(wintypes.ULONG))]

class INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [("ki", KEYBDINPUT), ("mi", MOUSEINPUT)]
    _fields_ = [("type", wintypes.DWORD), ("u", _U)]

u32 = ctypes.windll.user32
u32.MapVirtualKeyW.restype = wintypes.UINT


def send_key(vk, up):
    inp = INPUT()
    inp.type = INPUT_KEYBOARD
    inp.u.ki.wVk = vk
    inp.u.ki.wScan = u32.MapVirtualKeyW(vk, 0)
    inp.u.ki.dwFlags = (KEYEVENTF_KEYUP if up else 0) | (
        KEYEVENTF_EXTENDEDKEY if vk in (0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2D, 0x2E) else 0)
    u32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))


MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP = 0x0002, 0x0004


class POINT(ctypes.Structure):
    _fields_ = [("x", wintypes.LONG), ("y", wintypes.LONG)]


def client_to_screen(hwnd, x, y):
    """The game's window is 646x509 around a 640x480 client area, so clicking by adding the
    client offset to the window rect lands ~29 px too low: convert properly."""
    pt = POINT(int(x), int(y))
    u32.ClientToScreen(hwnd, ctypes.byref(pt))
    return pt.x, pt.y


def click_at(x, y, hold=0.15, hover=0.3):
    """Real click at screen coordinates: the game reads the mouse the same raw way it reads
    the keyboard, so posted WM_LBUTTONDOWN does not reach its menus either. The button is held
    well past one frame because the 1998 code polls the button state instead of consuming
    messages, and a 30 ms click can fall between two polls."""
    u32.SetCursorPos(int(x), int(y))
    time.sleep(hover)      # let the game see the hover state before we press
    for flags, wait in ((MOUSEEVENTF_LEFTDOWN, hold), (MOUSEEVENTF_LEFTUP, 0.05)):
        inp = INPUT()
        inp.type = INPUT_KEYBOARD          # union shares the size; only mi is read
        inp.u.mi.dwFlags = flags
        u32.SendInput(1, ctypes.byref(inp), ctypes.sizeof(INPUT))
        time.sleep(wait)
    u32.SetCursorPos(int(x) + 1, int(y))   # a move afterwards, so the state change is seen


def parse_clicks(items):
    """'311,24@4' -> (4.0, 311, 24): click client coordinates at T seconds."""
    out = []
    for raw in items:
        k = raw.strip()
        if not k:
            continue
        t = None
        if '@' in k:
            k, _, ts = k.partition('@')
            try:
                t = float(ts)
            except ValueError:
                pass
        try:
            xs, ys = k.split(',')
            out.append((t, int(xs), int(ys)))
        except ValueError:
            continue
    return out


def focus(hwnd):
    """Bring the game window really to the front. DirectInput only delivers button and key
    state to the active window, and SetForegroundWindow from another process is often refused
    by the foreground lock, so fall back to SwitchToThisWindow and report what we got."""
    u.SetForegroundWindow(hwnd)
    if u.GetForegroundWindow() != hwnd:
        u32.SwitchToThisWindow(hwnd, True)
        time.sleep(0.15)
        if u.GetForegroundWindow() != hwnd:
            u.SetForegroundWindow(hwnd)
    return u.GetForegroundWindow() == hwnd


def post_keys_to(hwnd, names, mode="both"):
    for n in names:
        vk = VK.get(n.upper())
        if vk is None:
            continue
        if not focus(hwnd):
            print(f"      (warning: {hwnd:#x} is not the foreground window)")
        if mode in ("both", "pm"):
            u.PostMessageW(hwnd, WM_KEYDOWN, vk, 1)
            u.PostMessageW(hwnd, WM_KEYUP, vk, 0xC0000001)
        if mode in ("both", "si"):
            send_key(vk, False)
            time.sleep(0.02)
            send_key(vk, True)
        time.sleep(0.35)


def shot(path, hwnd=None):
    cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", SHOT, "-out", path]
    if hwnd:
        cmd += ["-hwnd", str(hwnd)]        # only the game window: it is small on screen
    subprocess.run(cmd, capture_output=True, text=True)


# What to do when we recognise a screen. Coordinates are client coords of the 640x480 client area
# and come from the screenshots classified in tools/spb_screen.py. The point of the whole thing is
# that the title screen only accepts a key at certain moments, so a fixed timeline either works or
# bounces back to the logo, while reacting to pixels converges.
#
# Each state cycles through a list of strategies: clicks hover the plates but never activate them
# (verified by watching the game's own cursor land exactly where aimed), while keys do activate -
# the sequence recorded in notas.md (enter, down, down, right, right, enter, space) is what got us
# to the 3D selection screen. So keys come first and the click is the last attempt, with a long
# hover in case the game needs the pointer to sit still before it accepts a press.
AUTOPILOT_STRATEGIES = {
    "title": [[("keys", ["RETURN"])], [("click", (311, 24), 1.0, 0.4)]],
    "menu": [
        # 'home' navigation: LEFT clamps into the left column, UP clamps at its first plate, which
        # is ARCADE, then activate. Deterministic, unlike spraying RETURN/SPACE, whose focus we do
        # not know from the screenshot. (An earlier run ended in _ShutDown3DEngine@0 followed by
        # ACCESS VIOLATION at 0x14de162c fault=14DE162C - the user quit the game by hand at that
        # moment, so it is not evidence about our keys; it does show the original's shutdown path
        # jumps to a garbage EIP, worth a look on its own. out/trace/hook_auto3.log.)
        [("keys", ["LEFT", "LEFT", "LEFT", "LEFT", "UP", "UP", "UP", "UP", "RETURN"])],
        [("keys", ["DOWN", "DOWN", "RIGHT", "RIGHT", "RETURN", "SPACE"])],   # measured, reaches selection
        [("click", (311, 24), 1.0, 0.4)],
        [("click", (311, 24), 1.5, 0.8)],
    ],
    "options": [[("keys", ["ESCAPE"])], [("click", (214, 222), 1.0, 0.4)]],  # BACK, dead end for us
    "selection": [
        [("keys", ["LEFT", "LEFT", "UP", "UP", "RETURN"])],                   # home, then activate
        [("keys", ["SPACE"])],                                                 # RACE under the cursor
        [("click", (594, 438), 1.0, 0.4)],
        [("click", (594, 438), 1.5, 0.8)],
    ],
}
AUTOPILOT_COOLDOWN = 3.0                   # s between actions for the same state


# Unattended runs (--bridge --autopilot): the screen comes from the bridge's own frame
# dump and the keys go into the game's keyboard device (SPB_FRAME_DUMP, SPB_INJECT),
# so nothing depends on the game's window being in front or types into anyone's window.
UNATTENDED = {}
DIK = {"RETURN": 0x1C, "ENTER": 0x1C, "ESCAPE": 0x01, "SPACE": 0x39, "LEFT": 0xCB,
       "RIGHT": 0xCD, "UP": 0xC8, "DOWN": 0xD0, "TAB": 0x0F}


def load_frame_dump(path):
    """The bridge's dump as spb_screen's (w, h, rgb bytes, 3)."""
    raw = open(path, "rb").read()
    w, h = struct.unpack_from("<ii", raw, 0)
    px = raw[8:8 + w * h * 4]
    rgb = bytearray(w * h * 3)
    rgb[0::3], rgb[1::3], rgb[2::3] = px[2::4], px[1::4], px[0::4]
    return w, h, bytes(rgb), 3


def inject_keys(names, hwnd=None):
    """Into DirectInput (the game's keyboard device) and as window messages: some
    screens (the title) read WM_KEYDOWN, others DirectInput. PostMessage needs no
    focus, unlike SendInput, so nobody else's window gets the keys."""
    with open(UNATTENDED["inject"], "a") as f:
        for n in names:
            sc = DIK.get(n.upper())
            if sc is None:
                continue
            vk = VK.get(n.upper())
            if hwnd and vk:
                u.PostMessageW(hwnd, WM_KEYDOWN, vk, 1 | ((sc & 0x7f) << 16))
            f.write("%x 1\n" % sc)
            f.flush()
            time.sleep(0.12)
            f.write("%x 0\n" % sc)
            f.flush()
            if hwnd and vk:
                u.PostMessageW(hwnd, WM_KEYUP, vk, 0xC0000001 | ((sc & 0x7f) << 16))
            time.sleep(0.25)


def inject_mouse(x, y, buttons):
    """The game's own mouse (oracle/spbhook.c): x, y on the 640x480 screen."""
    with open(UNATTENDED["inject"], "a") as f:
        f.write("m %d %d %d\n" % (x, y, buttons))


def inject_hold(names):
    """Keys pressed and left down (the accelerator in a race), DirectInput only."""
    with open(UNATTENDED["inject"], "a") as f:
        for n in names:
            if n.upper() in DIK:
                f.write("%x 1\n" % DIK[n.upper()])


def autopilot_step(hwnd, path, mode, state_data):
    """Classify the screenshot we just took and act on it. Returns a line for the log."""
    try:
        import spb_screen
        img = load_frame_dump(UNATTENDED["frame"]) if UNATTENDED else spb_screen.load(path)
        state, counts = spb_screen.classify(img)
    except Exception as exc:                       # noqa: BLE001 - never break the run for this
        return "classify failed: %s" % exc
    strategies = AUTOPILOT_STRATEGIES.get(state)
    if not strategies:
        return "state=%s (idle) colorful=%d" % (state, counts.get("colorful", 0))
    now = time.time()
    info = state_data.setdefault(state, {"next": 0.0, "i": 0})
    if now < info["next"]:
        return "state=%s (cooldown)" % state
    plan = strategies[info["i"] % len(strategies)]
    info["next"] = now + AUTOPILOT_COOLDOWN
    info["i"] += 1
    done = []
    for act in plan:
        if act[0] == "mouse" and UNATTENDED:
            inject_mouse(*act[1:])
            time.sleep(0.6)
            done.append("mouse%s" % (act[1:],))
        elif act[0] == "hold" and UNATTENDED:
            inject_hold(act[1])
            done.append("hold%s" % (act[1],))
        elif act[0] == "keys" and UNATTENDED:
            post_keys_to(hwnd, act[1], mode)       # the title reads window keys, with focus
            inject_keys(act[1], hwnd)
            done.append("inject%s" % (act[1],))
        elif act[0] == "keys":
            post_keys_to(hwnd, act[1], mode)
            done.append("keys%s" % (act[1],))
        elif UNATTENDED:
            continue                               # no clicks without the desktop's mouse
        else:
            _, xy, hover, hold = act
            focus(hwnd)
            sx, sy = client_to_screen(hwnd, *xy)
            click_at(sx, sy, hold=hold, hover=hover)
            time.sleep(0.5)                        # let the game see the release before the next shot
            done.append("click%s" % (xy,))
    return "state=%s strategy %d -> %s" % (state, (info["i"] - 1) % len(strategies), " then ".join(done))

def set_ini(key, value):
    s = open(INI, encoding="utf-8", errors="replace").read()
    if re.search(rf"^{key}=", s, re.M):
        s = re.sub(rf"^{key}=.*", f"{key}={value}", s, flags=re.M)
    else:
        s = s.rstrip() + f"\n{key}={value}\n"
    open(INI, "w", encoding="utf-8").write(s)
    return s

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--renderer", default=None)
    ap.add_argument("--resolution", default=None)
    ap.add_argument("--visual", default=None)
    ap.add_argument("--seconds", type=int, default=16)
    ap.add_argument("--tag", default="run")
    ap.add_argument("--trace", action="store_true", help="start through spbloader.exe, which injects spbhook.dll")
    ap.add_argument("--kill", action="store_true",
                    help="close a Speed Busters that is already running instead of stopping")
    ap.add_argument("--own3d", action="store_true",
                    help="with --bridge: draw the 3D ourselves (Vulkan, window resolution) from the "
                         "polygons the original hands Direct3D")
    ap.add_argument("--bridge", action="store_true",
                    help="play in a normal resizable window: the original draws, Vulkan shows it "
                         "(implies --windowed --proxy)")
    ap.add_argument("--windowed", action="store_true",
                    help="the original renderer's hidden windowed mode (implies --trace)")
    ap.add_argument("--proxy", action="store_true",
                    help="load the oracle's spb_render_proxy.dll in place of RenderD3D5.dll (implies --trace)")
    ap.add_argument("--keys", default="", help="keys to send to the game window, e.g. right,right,enter")
    ap.add_argument("--clicks", default="", help="client clicks as 'x,y@T;x,y@T' (semicolon separates entries)")
    ap.add_argument("--input", default="both", choices=("both", "pm", "si"),
                    help="how to deliver --keys: PostMessage, SendInput, or both (default)")
    ap.add_argument("--api-log", action="store_true",
                    help="count the game's calls to Windows and DirectX imports (implies --trace): "
                         "out/trace/api_<tag>.txt, the first calls' arguments in the hook log")
    ap.add_argument("--env", action="append", default=[], metavar="K=V",
                    help="extra environment variable for the game process, e.g. SPB_VK_OWNWIN=1")
    ap.add_argument("--autopilot", action="store_true",
                    help="look at the screen and drive the menus (title->Enter, menu->ARCADE, "
                         "selection->RACE) instead of trusting only the fixed timelines")
    ap.add_argument("--plan", default=None,
                    help="with --autopilot: a JSON file {state: [[action...]...]} replacing the "
                         "strategies of those states ([] = leave that state alone, for a "
                         "script that types its own keys into the inject file)")
    a = ap.parse_args()
    tag = a.tag
    d = os.path.join(OUT, tag); os.makedirs(d, exist_ok=True)
    if a.renderer is not None: print("SPB.ini Renderer =", set_ini("Renderer", a.renderer))
    if a.resolution is not None: set_ini("Resolution", a.resolution)
    if a.visual is not None: set_ini("VisualLevel", a.visual)
    log = open(os.path.join(d, "log.txt"), "w", encoding="utf-8")
    def P(*a2):
        s = " ".join(str(x) for x in a2); print(s); log.write(s + "\n"); log.flush()
    # A game that is already running may be someone playing: never close it unasked
    # (a test run once cut the loader of a game Sergi was playing, 2026-11-29)
    running = subprocess.run(["tasklist", "/FI", "IMAGENAME eq SpeedBusters.exe", "/NH"],
                             capture_output=True, text=True).stdout
    if "SpeedBusters.exe" in running and not a.kill:
        P("Speed Busters is already running: close it first, or pass --kill to close it")
        return
    for name in ("SpeedBusters.exe", "spbloader.exe"):
        subprocess.run(["taskkill", "/F", "/T", "/IM", name], capture_output=True)
    time.sleep(0.8)
    os.makedirs(TRACE, exist_ok=True)
    open(os.path.join(TRACE, "game.pid"), "w").close()
    hook_log = os.path.join(TRACE, f"hook_{a.tag}.log")
    if os.path.exists(hook_log):
        os.remove(hook_log)
    env = dict(os.environ)
    if a.bridge:
        # the original draws in its windowed mode, we show it in a normal window with
        # Vulkan (oracle/display_bridge.c)
        a.windowed = a.proxy = True
        env["SPB_RENDER_BRIDGE"] = "1"
        env["SPB_INPUT_SHARED"] = "1"           # the mouse and Alt+Tab work outside the game
        if a.own3d:
            env["SPB_OWN3D"] = "1"
            P("our own 3D: the original's polygons drawn again with Vulkan")
        if a.autopilot and a.plan:
            import json
            for k, v in json.load(open(a.plan)).items():
                AUTOPILOT_STRATEGIES[k] = [[tuple(x) for x in plan] for plan in v]
        if a.autopilot:
            UNATTENDED["frame"] = os.path.join(TRACE, f"frame_{a.tag}.bin")
            UNATTENDED["inject"] = os.path.join(TRACE, f"inject_{a.tag}.txt")
            open(UNATTENDED["inject"], "w").close()
            env["SPB_FRAME_DUMP"] = UNATTENDED["frame"]
            env["SPB_INJECT"] = UNATTENDED["inject"]
            P("unattended: frames from the bridge, keys into the game's keyboard")
        P("display bridge: the original draws, Vulkan shows it in a normal window")
    if a.windowed:
        # The original renderer has a hidden windowed mode: [GRAPHICS] WINDOWED=1, read
        # from the game's SPB.ini only through spbhook (RenderD3D5.dll asks for a bare
        # "SPB.INI", which Windows looks up in the Windows folder). It draws for a 16-bit
        # desktop, so Windows' reduced colour mode (16BITCOLOR) is needed, or the colours
        # come out garbled (out/baseline/win3 against win4, 2026-11-29).
        a.trace = True
        set_ini("WINDOWED", "1")
        env["__COMPAT_LAYER"] = "16BITCOLOR"
        P("windowed: SPB.ini WINDOWED=1, __COMPAT_LAYER=16BITCOLOR")
    if a.proxy:
        a.trace = True                          # the redirect lives in spbhook.dll
        env["SPB_RENDER_DLL"] = PROXY
        render_log = os.path.join(TRACE, f"render_{a.tag}.log")
        if os.path.exists(render_log):
            os.remove(render_log)
        env["SPB_RENDER_LOG"] = render_log
        P(f"renderer through the oracle's proxy; log {render_log}")
    if a.api_log:
        a.trace = True
        api_log = os.path.join(TRACE, f"api_{a.tag}.txt")
        if os.path.exists(api_log):
            os.remove(api_log)
        env["SPB_API_LOG"] = api_log
        P(f"API log: {api_log}")
    if a.trace:
        env["SPB_HOOK_LOG"] = hook_log          # one log per run, never appended
    for kv in a.env:
        k, _, v = kv.partition("=")
        env[k] = v
        P(f"env {k}={v}")
    argv = [LOADER, EXE] if a.trace else [EXE]
    if a.trace:
        P(f"tracing via spbloader.exe -> spbhook.dll; log {hook_log}")
    proc = subprocess.Popen(argv, cwd=GAME_DIR, env=env)
    keys = parse_keys([k for k in a.keys.split(",") if k.strip()])
    pending = list(keys)
    clicks = parse_clicks([c for c in a.clicks.split(";") if c.strip()])   # ';' separates, ',' is x,y
    game_t0 = None
    game_hwnd = None
    auto_last = {}
    try:
        seen = set()
        answered = set()
        t0 = time.time()
        ended = False
        while time.time() - t0 < a.seconds:
            time.sleep(1.5)
            # everything our processes own, not only what carries "Speed Busters" in the
            # title: the CRT and WER boxes are what we most need to see
            ours = {proc.pid}
            if a.trace:
                cp = child_pid()
                if cp:
                    ours.add(cp)
                ours |= game_pids()
            for h, title, cls, pid in top_windows():
                if pid not in ours:
                    continue
                key = (h, title, cls)
                if key not in seen:
                    seen.add(key)
                    r = wintypes.RECT()
                    u.GetWindowRect(h, ctypes.byref(r))
                    P(f"[{time.time()-t0:5.1f}s] window #{h:#x} pid={pid} class={cls!r} "
                      f"title={title!r} rect={r.left},{r.top},{r.right},{r.bottom} "
                      f"({r.right-r.left}x{r.bottom-r.top}) text={dialog_text(h)}")
                    shot(os.path.join(d, f"win_{h:#x}_{int(time.time()-t0):02d}s.png"), h)
                if cls == "#32770" or cls.startswith("#3"):
                    if (h, "answered") in answered:
                        continue
                    answered.add((h, "answered"))
                    u.SetForegroundWindow(h)
                    if title in GAME_DIALOG_TITLES:
                        u.PostMessageW(h, WM_KEYDOWN, VK_RETURN, 0)
                        u.PostMessageW(h, WM_KEYUP, VK_RETURN, 0xC0000001)
                        P(f"[{time.time()-t0:5.1f}s] -> Enter to game dialog {title!r}")
                    else:
                        hit = press_child(h, FOREIGN_BUTTON_IDS)
                        P(f"[{time.time()-t0:5.1f}s] -> button {hit} on foreign dialog "
                          f"{title!r} (class {cls!r})")
                elif cls == GAME_CLASS:
                    game_hwnd = h
                    if game_t0 is None:
                        game_t0 = time.time() - t0
                    now = time.time() - t0 - game_t0
                    due = [(t, k) for (t, k) in pending if t is None or now >= t]
                    for item in due:
                        pending.remove(item)
                    if due:
                        names = [k for _, k in due]
                        post_keys_to(h, names, a.input)
                        P(f"[{time.time()-t0:5.1f}s] -> keys {names} to game window #{h:#x}")
                    due_clicks = [(t, x, y) for (t, x, y) in clicks if t is None or now >= t]
                    for item in due_clicks:
                        clicks.remove(item)
                    if due_clicks:
                        if not focus(h):
                            P(f"      (warning: {h:#x} is not the foreground window)")
                        for _, x, y in due_clicks:
                            sx, sy = client_to_screen(h, x, y)
                            click_at(sx, sy)
                        P(f"      clicked at client {[(x, y) for _, x, y in due_clicks]}")
                        P(f"[{time.time()-t0:5.1f}s] -> clicks {[(x, y) for _, x, y in due_clicks]}")

            shot_path = os.path.join(d, f"{int(time.time()-t0):03d}.png")
            shot(shot_path, game_hwnd)
            if a.autopilot and game_hwnd and (not UNATTENDED or os.path.exists(UNATTENDED["frame"])) and alive(child_pid() if a.trace else proc.pid):
                line = autopilot_step(game_hwnd, shot_path, a.input, auto_last)
                P(f"[{time.time()-t0:5.1f}s] autopilot: {line}")
            if not alive(child_pid() if a.trace else proc.pid):
                ended = True
                P(f"[{time.time()-t0:5.1f}s] process gone (exit {proc.poll()})")
                break
        if not ended:
            P("time up, killing")
    finally:
        # always leave the desktop clean, even when this script is interrupted
        for name in ("SpeedBusters.exe", "spbloader.exe"):
            subprocess.run(["taskkill", "/F", "/T", "/IM", name], capture_output=True)
    log.close()

if __name__ == "__main__":
    main()
