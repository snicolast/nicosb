"""Attach to the running game as a debugger and report where it crashes.

spbhook.dll's vectored handler misses some faults (the game's windowed mode died
with 0xC0000005 and nothing in hook.log), so this watches from outside:

  python tools/crashwatch.py            # attaches to the pid in out/trace/game.pid
  python tools/crashwatch.py --pid 1234

Every access violation is printed with module+offset, the address it touched and
the registers; second-chance ones are the fatal ones. Start the game first
(tools/spb_run.py --trace ...), then this within a few seconds.
"""
import argparse
import ctypes
import os
import sys
import time
from ctypes import wintypes

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

EXCEPTION_DEBUG_EVENT, EXIT_PROCESS_DEBUG_EVENT = 1, 5
DBG_CONTINUE, DBG_EXCEPTION_NOT_HANDLED = 0x00010002, 0x80010001
THREAD_ALL_ACCESS, PROCESS_ALL_ACCESS = 0x1FFFFF, 0x1FFFFF
WOW64_CONTEXT_FULL = 0x0001000B


class EXCEPTION_RECORD(ctypes.Structure):
    _fields_ = [("ExceptionCode", wintypes.DWORD), ("ExceptionFlags", wintypes.DWORD),
                ("ExceptionRecord", ctypes.c_void_p), ("ExceptionAddress", ctypes.c_void_p),
                ("NumberParameters", wintypes.DWORD),
                ("ExceptionInformation", ctypes.c_size_t * 15)]


class EXCEPTION_DEBUG_INFO(ctypes.Structure):
    _fields_ = [("ExceptionRecord", EXCEPTION_RECORD), ("dwFirstChance", wintypes.DWORD)]


class DEBUG_EVENT(ctypes.Structure):
    _fields_ = [("dwDebugEventCode", wintypes.DWORD), ("dwProcessId", wintypes.DWORD),
                ("dwThreadId", wintypes.DWORD), ("_pad", wintypes.DWORD),   # the union is 8-aligned
                ("u", ctypes.c_byte * 176)]


class WOW64_CONTEXT(ctypes.Structure):
    _fields_ = [("ContextFlags", wintypes.DWORD), ("Dr", wintypes.DWORD * 6),
                ("FloatSave", ctypes.c_byte * 112), ("SegGs", wintypes.DWORD),
                ("SegFs", wintypes.DWORD), ("SegEs", wintypes.DWORD), ("SegDs", wintypes.DWORD),
                ("Edi", wintypes.DWORD), ("Esi", wintypes.DWORD), ("Ebx", wintypes.DWORD),
                ("Edx", wintypes.DWORD), ("Ecx", wintypes.DWORD), ("Eax", wintypes.DWORD),
                ("Ebp", wintypes.DWORD), ("Eip", wintypes.DWORD), ("SegCs", wintypes.DWORD),
                ("EFlags", wintypes.DWORD), ("Esp", wintypes.DWORD), ("SegSs", wintypes.DWORD),
                ("Ext", ctypes.c_byte * 512)]


def module_of(hproc, addr):
    mods = (ctypes.c_void_p * 1024)()
    need = wintypes.DWORD()
    # LIST_MODULES_32BIT = 1: the game is a 32-bit process
    if not psapi.EnumProcessModulesEx(hproc, mods, ctypes.sizeof(mods), ctypes.byref(need), 1):
        return "?"
    best, best_base = None, 0
    for m in mods[:need.value // ctypes.sizeof(ctypes.c_void_p)]:
        if m and best_base < m <= addr:
            best, best_base = m, m
    if not best:
        return "0x%08x" % addr
    name = ctypes.create_unicode_buffer(260)
    psapi.GetModuleBaseNameW(hproc, ctypes.c_void_p(best), name, 260)
    return "%s+0x%x" % (name.value, addr - best_base)


def where_now(pid):
    """--stacks: where every thread of a hung game is, without stopping it for long."""
    import subprocess
    hproc = k32.OpenProcess(PROCESS_ALL_ACCESS, False, pid)
    out = subprocess.run(["powershell", "-NoProfile", "-Command",
                          "(Get-Process -Id %d).Threads | ForEach-Object Id" % pid],
                         capture_output=True, text=True).stdout.split()
    for tid in map(int, out):
        th = k32.OpenThread(THREAD_ALL_ACCESS, False, tid)
        k32.Wow64SuspendThread(th)
        ctx = WOW64_CONTEXT()
        ctx.ContextFlags = WOW64_CONTEXT_FULL
        k32.Wow64GetThreadContext(th, ctypes.byref(ctx))
        stack = (wintypes.DWORD * 64)()
        k32.ReadProcessMemory(hproc, ctypes.c_void_p(ctx.Esp), stack, ctypes.sizeof(stack), None)
        k32.ResumeThread(th)
        k32.CloseHandle(th)
        frames = [module_of(hproc, v) for v in stack if v > 0x10000]
        frames = [f for f in frames if not f.startswith("0x")][:12]
        print("thread %d at %s | %s" % (tid, module_of(hproc, ctx.Eip), " ".join(frames)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int)
    ap.add_argument("--stacks", action="store_true", help="print where each thread is, then exit")
    a = ap.parse_args()
    if a.stacks:
        pid = a.pid or int(open(os.path.join(ROOT, "out", "trace", "game.pid")).read().strip())
        where_now(pid)
        return
    pid = a.pid
    if not pid:
        for _ in range(100):
            try:
                pid = int(open(os.path.join(ROOT, "out", "trace", "game.pid")).read().strip())
                break
            except (OSError, ValueError):
                time.sleep(0.1)
    if not pid or not k32.DebugActiveProcess(pid):
        sys.exit("cannot attach to pid %s (error %d)" % (pid, ctypes.get_last_error()))
    k32.DebugSetProcessKillOnExit(False)
    hproc = k32.OpenProcess(PROCESS_ALL_ACCESS, False, pid)
    print("attached to", pid)
    ev = DEBUG_EVENT()
    while k32.WaitForDebugEvent(ctypes.byref(ev), 0xFFFFFFFF):
        status = DBG_CONTINUE
        if ev.dwDebugEventCode == EXCEPTION_DEBUG_EVENT:
            info = EXCEPTION_DEBUG_INFO.from_buffer_copy(bytes(ev.u)[:ctypes.sizeof(EXCEPTION_DEBUG_INFO)])
            rec = info.ExceptionRecord
            code = rec.ExceptionCode
            if code not in (0x80000003, 0x4000001F):     # the attach breakpoint (native, wow64)
                status = DBG_EXCEPTION_NOT_HANDLED
                if code == 0xC0000005:
                    addr = rec.ExceptionAddress or 0
                    th = k32.OpenThread(THREAD_ALL_ACCESS, False, ev.dwThreadId)
                    ctx = WOW64_CONTEXT()
                    ctx.ContextFlags = WOW64_CONTEXT_FULL
                    k32.Wow64GetThreadContext(th, ctypes.byref(ctx))
                    k32.CloseHandle(th)
                    print("%s AV at %s  %s %08x  eax=%08x ebx=%08x ecx=%08x edx=%08x esi=%08x edi=%08x esp=%08x ebp=%08x" % (
                        "first " if info.dwFirstChance else "FATAL ", module_of(hproc, addr),
                        "write" if rec.ExceptionInformation[0] else "read", rec.ExceptionInformation[1],
                        ctx.Eax, ctx.Ebx, ctx.Ecx, ctx.Edx, ctx.Esi, ctx.Edi, ctx.Esp, ctx.Ebp))
                    if not info.dwFirstChance:
                        stack = (wintypes.DWORD * 32)()
                        k32.ReadProcessMemory(hproc, ctypes.c_void_p(ctx.Esp), stack, ctypes.sizeof(stack), None)
                        print("  stack:", " ".join(module_of(hproc, v) for v in stack if v > 0x10000))
                else:
                    print("exception %08x at %s (%s)" % (code, module_of(hproc, rec.ExceptionAddress or 0),
                                                         "first" if info.dwFirstChance else "FATAL"))
        elif ev.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT:
            print("game exited")
            break
        k32.ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, status)


if __name__ == "__main__":
    main()
