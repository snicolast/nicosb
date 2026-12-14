import ctypes, os, subprocess, time, re
from ctypes import wintypes
import sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import game as _game
GAME_DIR=_game.game_dir(); EXE=os.path.join(GAME_DIR,"SpeedBusters.exe")
OUT=os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),"out","baseline","exit"); os.makedirs(OUT,exist_ok=True)
u=ctypes.windll.user32
CB=ctypes.WINFUNCTYPE(ctypes.c_bool,wintypes.HWND,wintypes.LPARAM)
subprocess.run(["taskkill","/F","/IM","SpeedBusters.exe"],capture_output=True); time.sleep(.8)
p=subprocess.Popen([EXE],cwd=GAME_DIR)
t0=time.time(); seen=set(); ok=False; n=0
while p.poll() is None and time.time()-t0<25:
    time.sleep(0.3)
    def cb(h,_):
        global ok
        if u.IsWindowVisible(h):
            t=ctypes.create_unicode_buffer(512); u.GetWindowTextW(h,t,512)
            c=ctypes.create_unicode_buffer(256); u.GetClassNameW(h,c,256)
            pid=wintypes.DWORD(); u.GetWindowThreadProcessId(h,ctypes.byref(pid))
            if pid.value==p.pid and (t.value or c.value=="#32770"):
                key=(t.value,c.value)
                if key not in seen:
                    seen.add(key)
                    txt=[]
                    def cb2(ch,_):
                        cn=ctypes.create_unicode_buffer(128); u.GetClassNameW(ch,cn,128)
                        if cn.value in ("Static","Button"):
                            s=ctypes.create_unicode_buffer(512); u.GetWindowTextW(ch,s,512)
                            if s.value: txt.append(s.value)
                        return True
                    u.EnumChildWindows(h,CB(cb2),0)
                    print(f"[{time.time()-t0:5.2f}s] NEW {c.value!r} {t.value!r} text={txt[:10]}",flush=True)
                if c.value=="#32770" and "Graphic options" in (t.value or "") and not ok:
                    u.SetForegroundWindow(h); u.PostMessageW(h,0x100,0xD,0); u.PostMessageW(h,0x101,0xD,0)
                    ok=True; print(f"[{time.time()-t0:5.2f}s] OK graphic-options",flush=True)
        return True
    u.EnumWindows(CB(cb),0)
    n+=1
    if n%7==0:
        subprocess.run(["powershell","-NoProfile","-ExecutionPolicy","Bypass","-File",
            os.path.join(os.path.dirname(os.path.abspath(__file__)),"shot.ps1"),
            "-out",os.path.join(OUT,f"e{int((time.time()-t0)*10):04d}.png")],capture_output=True)
print("exit code:", p.poll(), hex(p.poll() & 0xFFFFFFFF) if p.poll() is not None else None)
print("windows seen:", [x[0] for x in seen])
