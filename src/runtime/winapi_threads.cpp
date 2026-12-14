// KERNEL32's threads, synchronisation and time. Each thread of the game is one
// of ours (guest_thread) and its events, mutexes and semaphores are Windows'
// own behind handles of the guest, so what waits for what is as it was.
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>

#include "winapi.h"

namespace spb {

// ---- handles -----------------------------------------------------------------------
HostObject::~HostObject() {
    if (h) CloseHandle(h);
}

namespace {
std::mutex g_handles_mutex;
std::vector<std::unique_ptr<HostObject>> g_handles;     // by (handle - FIRST) / 4
constexpr uint32_t FIRST = 0x100;                       // not 0 nor anything like -1
}  // namespace

uint32_t handle_new(HostObject* o) {
    std::lock_guard<std::mutex> lock(g_handles_mutex);
    size_t i = 0;
    while (i < g_handles.size() && g_handles[i]) i++;
    if (i == g_handles.size()) g_handles.emplace_back();
    g_handles[i].reset(o);
    return FIRST + 4u * (uint32_t)i;
}

HostObject* handle_get(uint32_t h) {
    std::lock_guard<std::mutex> lock(g_handles_mutex);
    uint32_t i = (h - FIRST) / 4;
    return h >= FIRST && !(h & 3) && i < g_handles.size() ? g_handles[i].get() : nullptr;
}

HostObject* handle_get(uint32_t h, HostObject::Kind kind) {
    HostObject* o = handle_get(h);
    return o && o->kind == kind ? o : nullptr;
}

bool handle_close(uint32_t h) {
    std::unique_ptr<HostObject> o;
    if (!handle_get(h)) return false;
    std::lock_guard<std::mutex> lock(g_handles_mutex);
    o = std::move(g_handles[(h - FIRST) / 4]);
    return true;
}

namespace {

void CloseHandle_(Ctx* c) {
    c->eax = handle_close(ARG(0)) ? 1 : 0;
    if (!c->eax) set_error(c, ERROR_INVALID_HANDLE);
}

// ---- threads ----------------------------------------------------------------------------
void GetCurrentThreadId_(Ctx* c) { c->eax = guest_thread_id(); }

void CreateThread_(Ctx* c) {
    // (security, stack size, start, its argument, flags, where its id goes)
    uint32_t id = 0;
    HANDLE h = guest_thread(ARG(2), ARG(3), ARG(1), (ARG(4) & CREATE_SUSPENDED) != 0, &id);
    c->eax = 0;
    if (!h) return set_error(c, ERROR_NOT_ENOUGH_MEMORY);
    if (ARG(5)) WR32(ARG(5), id);
    c->eax = handle_new(new HostObject(HostObject::THREAD, h));
}
void ExitThread_(Ctx* c) { throw GuestThreadExit{ARG(0)}; }

// SetThreadPriority, ResumeThread...: on a thread's handle, or GetCurrentThread's -2
HANDLE thread_of(Ctx* c, uint32_t h) {
    if (h == 0xfffffffeu) return GetCurrentThread();
    HostObject* o = handle_get(h, HostObject::THREAD);
    if (o) return o->h;
    set_error(c, ERROR_INVALID_HANDLE);
    return nullptr;
}
void SetThreadPriority_(Ctx* c) {
    HANDLE h = thread_of(c, ARG(0));
    c->eax = h && SetThreadPriority(h, (int)ARG(1)) ? 1 : 0;
}
void SuspendThread_(Ctx* c) {
    HANDLE h = thread_of(c, ARG(0));
    c->eax = h ? (uint32_t)guest_thread_suspend(h) : 0xffffffffu;
}
void ResumeThread_(Ctx* c) {
    HANDLE h = thread_of(c, ARG(0));
    c->eax = h ? (uint32_t)guest_thread_resume(h) : 0xffffffffu;
}
void TerminateThread_(Ctx* c) {
    HANDLE h = thread_of(c, ARG(0));
    c->eax = h && guest_thread_terminate(h, ARG(1)) ? 1 : 0;
}
void GetCurrentThread_(Ctx* c) { c->eax = 0xfffffffeu; }

// ---- each thread's own values (TLS), in its TEB where Windows NT has them -----------------
constexpr uint32_t TLS_SLOTS = 64, TEB_TLS = 0xe10;
std::mutex g_tls_mutex;
bool g_tls_used[TLS_SLOTS];

void TlsAlloc_(Ctx* c) {
    std::lock_guard<std::mutex> lock(g_tls_mutex);
    for (uint32_t i = 0; i < TLS_SLOTS; i++)
        if (!g_tls_used[i]) {
            g_tls_used[i] = true;
            WR32(c->fs_base + TEB_TLS + 4 * i, 0);
            c->eax = i;
            return;
        }
    c->eax = 0xffffffffu;
    set_error(c, ERROR_NO_MORE_ITEMS);
}
void TlsFree_(Ctx* c) {
    std::lock_guard<std::mutex> lock(g_tls_mutex);
    c->eax = ARG(0) < TLS_SLOTS && g_tls_used[ARG(0)] ? 1 : 0;
    if (c->eax) g_tls_used[ARG(0)] = false;
}
void TlsSetValue_(Ctx* c) {
    c->eax = ARG(0) < TLS_SLOTS ? 1 : 0;
    if (c->eax) WR32(c->fs_base + TEB_TLS + 4 * ARG(0), ARG(1));
}
void TlsGetValue_(Ctx* c) {
    c->eax = ARG(0) < TLS_SLOTS ? RD32(c->fs_base + TEB_TLS + 4 * ARG(0)) : 0;
    set_error(c, 0);                    // as Windows: success is told apart from a stored 0
}

// ---- critical sections ---------------------------------------------------------------------
// In the guest's own CRITICAL_SECTION: who has it (0: nobody) and how many times,
// where Windows keeps both. A zeroed one works without being initialised
constexpr uint32_t CS_COUNT = 8, CS_OWNER = 12, CS_SIZE = 24;

void InitializeCriticalSection_(Ctx* c) { std::memset(ptr(ARG(0)), 0, CS_SIZE); }
void EnterCriticalSection_(Ctx* c) {
    volatile LONG* owner = ptr<volatile LONG>(ARG(0) + CS_OWNER);
    LONG me = (LONG)guest_thread_id();
    if (*owner != me)
        for (LONG has; (has = InterlockedCompareExchange(owner, me, 0)) != 0;) {
            WaitOnAddress(owner, &has, sizeof has, 100);
            guest_check_stop();
        }
    WR32(ARG(0) + CS_COUNT, RD32(ARG(0) + CS_COUNT) + 1);
}
void LeaveCriticalSection_(Ctx* c) {
    volatile LONG* owner = ptr<volatile LONG>(ARG(0) + CS_OWNER);
    uint32_t n = RD32(ARG(0) + CS_COUNT) - 1;
    WR32(ARG(0) + CS_COUNT, n);
    if (n) return;
    InterlockedExchange(owner, 0);
    WakeByAddressSingle((void*)owner);
}

void InterlockedIncrement_(Ctx* c) { c->eax = (uint32_t)InterlockedIncrement(ptr<volatile LONG>(ARG(0))); }
void InterlockedDecrement_(Ctx* c) { c->eax = (uint32_t)InterlockedDecrement(ptr<volatile LONG>(ARG(0))); }

// ---- events, mutexes, semaphores -----------------------------------------------------------
// Named ones are Windows' named ones: the game's mutex "SpeedBusters" is how it
// sees that it is already running, the original included
void made(Ctx* c, HostObject::Kind kind, HANDLE h, DWORD error) {
    set_error(c, error);
    c->eax = h ? handle_new(new HostObject(kind, h)) : 0;
}
std::string name_at(uint32_t a) { return guest_str(a); }

void CreateEventA_(Ctx* c) {
    // (security, manual reset, signalled, name)
    std::string n = name_at(ARG(3));
    HANDLE h = CreateEventA(nullptr, ARG(1) != 0, ARG(2) != 0, n.empty() ? nullptr : n.c_str());
    made(c, HostObject::EVENT, h, GetLastError());
}
void CreateMutexA_(Ctx* c) {
    // (security, owned, name)
    std::string n = name_at(ARG(2));
    HANDLE h = CreateMutexA(nullptr, ARG(1) != 0, n.empty() ? nullptr : n.c_str());
    made(c, HostObject::MUTEX, h, GetLastError());
}
void CreateSemaphoreA_(Ctx* c) {
    // (security, count, most, name)
    std::string n = name_at(ARG(3));
    HANDLE h = CreateSemaphoreA(nullptr, (LONG)ARG(1), (LONG)ARG(2), n.empty() ? nullptr : n.c_str());
    made(c, HostObject::SEMAPHORE, h, GetLastError());
}

HANDLE object_of(Ctx* c, uint32_t h, HostObject::Kind kind) {
    HostObject* o = handle_get(h, kind);
    if (o) return o->h;
    set_error(c, ERROR_INVALID_HANDLE);
    c->eax = 0;
    return nullptr;
}
void SetEvent_(Ctx* c) {
    if (HANDLE h = object_of(c, ARG(0), HostObject::EVENT)) c->eax = SetEvent(h) ? 1 : 0;
}
void ResetEvent_(Ctx* c) {
    if (HANDLE h = object_of(c, ARG(0), HostObject::EVENT)) c->eax = ResetEvent(h) ? 1 : 0;
}
void ReleaseMutex_(Ctx* c) {
    HANDLE h = object_of(c, ARG(0), HostObject::MUTEX);
    if (!h) return;
    c->eax = ReleaseMutex(h) ? 1 : 0;
    if (!c->eax) set_error(c, GetLastError());
}
void ReleaseSemaphore_(Ctx* c) {
    // (semaphore, by how many, where the count before goes)
    HANDLE h = object_of(c, ARG(0), HostObject::SEMAPHORE);
    if (!h) return;
    LONG before = 0;
    c->eax = ReleaseSemaphore(h, (LONG)ARG(1), &before) ? 1 : 0;
    if (!c->eax) set_error(c, GetLastError());
    else if (ARG(2)) WR32(ARG(2), (uint32_t)before);
}

void WaitForSingleObject_(Ctx* c) {
    HostObject* o = handle_get(ARG(0));
    if (!o || !o->h) {
        set_error(c, ERROR_INVALID_HANDLE);
        c->eax = WAIT_FAILED;
        return;
    }
    c->eax = guest_wait(&o->h, 1, ARG(1));
}
void WaitForMultipleObjects_(Ctx* c) {
    // (count, handles, all of them, time)
    HANDLE h[MAXIMUM_WAIT_OBJECTS];
    uint32_t n = ARG(0), ms = ARG(3);
    if (!n || n > 60) { c->eax = WAIT_FAILED; return; }
    for (uint32_t i = 0; i < n; i++) {
        HostObject* o = handle_get(RD32(ARG(1) + 4 * i));
        if (!o || !o->h) {
            set_error(c, ERROR_INVALID_HANDLE);
            c->eax = WAIT_FAILED;
            return;
        }
        h[i] = o->h;
    }
    if (!ARG(2)) {
        c->eax = guest_wait(h, n, ms);
        return;
    }
    for (;;) {                  // all of them, and the end of the run looked for now and then
        DWORD slice = ms < 100 ? ms : 100;
        DWORD r = WaitForMultipleObjects(n, h, TRUE, slice);
        guest_check_stop();
        if (ms != INFINITE) ms -= slice;
        if (r != WAIT_TIMEOUT || !ms) { c->eax = r; return; }
    }
}

// ---- time ----------------------------------------------------------------------------------
void Sleep_(Ctx* c) {
    uint32_t ms = ARG(0);
    if (!ms) SwitchToThread();
    else guest_wait(nullptr, 0, ms);
}
void QueryPerformanceCounter_(Ctx* c) {
    WR64(ARG(0), guest_ticks());
    c->eax = 1;
}
void QueryPerformanceFrequency_(Ctx* c) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    WR64(ARG(0), f.QuadPart);
    c->eax = 1;
}
// Milliseconds, each of them counted (Windows 98's timer, not NT's steps of 15)
uint64_t now_ms() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    int64_t t = guest_ticks();
    return (uint64_t)(t / f.QuadPart * 1000 + t % f.QuadPart * 1000 / f.QuadPart);
}

void timeGetTime_(Ctx* c) { c->eax = (uint32_t)now_ms(); }
void timeBeginPeriod_(Ctx* c) { c->eax = 0; }

void timeGetDevCaps_(Ctx* c) {
    WR32(ARG(0), 1);                    // timers from 1 ms
    WR32(ARG(0) + 4, 65535);
    c->eax = 0;
}

// WINMM's timers (timeSetEvent): menu.dll's clock, and the sound's. As in Windows
// one thread runs all their callbacks, each when it is due and one at a time
struct Timer {
    uint32_t id, every, callback, user, flags;
    uint64_t due;
};
std::mutex g_timers_mutex;
std::vector<Timer> g_timers;
uint32_t g_timer_id, g_timer_running;       // the callback being called, 0 for none
HANDLE g_timers_changed;

void timers_thread(Ctx* c) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    for (;;) {
        Timer t = {};
        DWORD wait = INFINITE;
        {
            std::lock_guard<std::mutex> lock(g_timers_mutex);
            uint64_t now = now_ms();
            size_t first = 0;
            for (size_t i = 1; i < g_timers.size(); i++)
                if (g_timers[i].due < g_timers[first].due) first = i;
            if (!g_timers.empty() && g_timers[first].due > now) wait = (DWORD)(g_timers[first].due - now);
            else if (!g_timers.empty()) {
                t = g_timers[first];
                if (t.flags & TIME_PERIODIC) {      // a late one is not made up for with several at once
                    g_timers[first].due = t.due + t.every > now ? t.due + t.every : now + t.every;
                } else {
                    g_timers.erase(g_timers.begin() + (ptrdiff_t)first);
                }
                if (!(t.flags & (TIME_CALLBACK_EVENT_SET | TIME_CALLBACK_EVENT_PULSE))) g_timer_running = t.callback;
            }
        }
        if (t.id) {
            HostObject* e = t.flags & (TIME_CALLBACK_EVENT_SET | TIME_CALLBACK_EVENT_PULSE)
                                ? handle_get(t.callback, HostObject::EVENT) : nullptr;
            if (e) SetEvent(e->h);
            else if (!(t.flags & (TIME_CALLBACK_EVENT_SET | TIME_CALLBACK_EVENT_PULSE)))
                guest_call(c, t.callback, {t.id, 0, t.user, 0, 0});
            std::lock_guard<std::mutex> lock(g_timers_mutex);
            g_timer_running = 0;
            continue;
        }
        guest_wait(&g_timers_changed, 1, wait);
    }
}

}  // namespace

void timers_forget(uint32_t from, uint32_t to) {
    // one that is running is given a second to end
    for (int i = 0; i < 1000; i++) {
        {
            std::lock_guard<std::mutex> lock(g_timers_mutex);
            std::erase_if(g_timers, [&](const Timer& t) {
                return !(t.flags & (TIME_CALLBACK_EVENT_SET | TIME_CALLBACK_EVENT_PULSE)) && t.callback >= from && t.callback < to;
            });
            if (g_timer_running < from || g_timer_running >= to) return;
        }
        Sleep(1);
    }
}

namespace {
void timeSetEvent_(Ctx* c) {
    // (delay, resolution, callback or event, its argument, flags)
    std::lock_guard<std::mutex> lock(g_timers_mutex);
    if (!g_timers_changed) {
        g_timers_changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        uint32_t id;
        HANDLE h = guest_thread(host_thunk("the timers' thread", 1, timers_thread), 0, 0, false, &id);
        if (!h) throw GuestStop(false, "could not start the timers' thread");
        CloseHandle(h);
    }
    uint32_t every = ARG(0) ? ARG(0) : 1;
    g_timers.push_back({++g_timer_id, every, ARG(2), ARG(3), ARG(4), now_ms() + every});
    SetEvent(g_timers_changed);
    c->eax = g_timer_id;
}
void timeKillEvent_(Ctx* c) {
    std::lock_guard<std::mutex> lock(g_timers_mutex);
    c->eax = MMSYSERR_INVALPARAM;
    for (size_t i = 0; i < g_timers.size(); i++)
        if (g_timers[i].id == ARG(0)) {
            g_timers.erase(g_timers.begin() + (ptrdiff_t)i);
            c->eax = 0;
            return;
        }
}

// SYSTEMTIME, FILETIME and TIME_ZONE_INFORMATION are the same in 32 and 64 bits
void GetLocalTime_(Ctx* c) { GetLocalTime(ptr<SYSTEMTIME>(ARG(0))); }
void GetSystemTime_(Ctx* c) { GetSystemTime(ptr<SYSTEMTIME>(ARG(0))); }
void GetTimeZoneInformation_(Ctx* c) { c->eax = GetTimeZoneInformation(ptr<TIME_ZONE_INFORMATION>(ARG(0))); }
void FileTimeToLocalFileTime_(Ctx* c) {
    c->eax = FileTimeToLocalFileTime(ptr<FILETIME>(ARG(0)), ptr<FILETIME>(ARG(1))) ? 1 : 0;
}
void FileTimeToSystemTime_(Ctx* c) {
    c->eax = FileTimeToSystemTime(ptr<FILETIME>(ARG(0)), ptr<SYSTEMTIME>(ARG(1))) ? 1 : 0;
}

const ApiDef THREADS[] = {
    {"KERNEL32", "CloseHandle", 1, CloseHandle_},
    {"KERNEL32", "GetCurrentThreadId", 0, GetCurrentThreadId_},
    {"KERNEL32", "GetCurrentThread", 0, GetCurrentThread_},
    {"KERNEL32", "CreateThread", 6, CreateThread_},
    {"KERNEL32", "ExitThread", 1, ExitThread_},
    {"KERNEL32", "SetThreadPriority", 2, SetThreadPriority_},
    {"KERNEL32", "SuspendThread", 1, SuspendThread_},
    {"KERNEL32", "ResumeThread", 1, ResumeThread_},
    {"KERNEL32", "TerminateThread", 2, TerminateThread_},
    {"KERNEL32", "TlsAlloc", 0, TlsAlloc_},
    {"KERNEL32", "TlsFree", 1, TlsFree_},
    {"KERNEL32", "TlsSetValue", 2, TlsSetValue_},
    {"KERNEL32", "TlsGetValue", 1, TlsGetValue_},
    {"KERNEL32", "InitializeCriticalSection", 1, InitializeCriticalSection_},
    {"KERNEL32", "DeleteCriticalSection", 1, InitializeCriticalSection_},
    {"KERNEL32", "EnterCriticalSection", 1, EnterCriticalSection_},
    {"KERNEL32", "LeaveCriticalSection", 1, LeaveCriticalSection_},
    {"KERNEL32", "InterlockedIncrement", 1, InterlockedIncrement_},
    {"KERNEL32", "InterlockedDecrement", 1, InterlockedDecrement_},
    {"KERNEL32", "CreateEventA", 4, CreateEventA_},
    {"KERNEL32", "SetEvent", 1, SetEvent_},
    {"KERNEL32", "ResetEvent", 1, ResetEvent_},
    {"KERNEL32", "CreateMutexA", 3, CreateMutexA_},
    {"KERNEL32", "ReleaseMutex", 1, ReleaseMutex_},
    {"KERNEL32", "CreateSemaphoreA", 4, CreateSemaphoreA_},
    {"KERNEL32", "ReleaseSemaphore", 3, ReleaseSemaphore_},
    {"KERNEL32", "WaitForSingleObject", 2, WaitForSingleObject_},
    {"KERNEL32", "WaitForMultipleObjects", 4, WaitForMultipleObjects_},
    {"KERNEL32", "Sleep", 1, Sleep_},
    {"KERNEL32", "QueryPerformanceCounter", 1, QueryPerformanceCounter_},
    {"KERNEL32", "QueryPerformanceFrequency", 1, QueryPerformanceFrequency_},
    {"KERNEL32", "GetTickCount", 0, timeGetTime_},
    {"KERNEL32", "GetLocalTime", 1, GetLocalTime_},
    {"KERNEL32", "GetSystemTime", 1, GetSystemTime_},
    {"KERNEL32", "GetTimeZoneInformation", 1, GetTimeZoneInformation_},
    {"KERNEL32", "FileTimeToLocalFileTime", 2, FileTimeToLocalFileTime_},
    {"KERNEL32", "FileTimeToSystemTime", 2, FileTimeToSystemTime_},
    {"WINMM", "timeGetTime", 0, timeGetTime_},
    {"WINMM", "timeGetDevCaps", 2, timeGetDevCaps_},
    {"WINMM", "timeSetEvent", 5, timeSetEvent_},
    {"WINMM", "timeKillEvent", 1, timeKillEvent_},
    {"WINMM", "timeBeginPeriod", 1, timeBeginPeriod_},
    {"WINMM", "timeEndPeriod", 1, timeBeginPeriod_},
};

}  // namespace

void winapi_threads_register() {
    timeBeginPeriod(1);         // the waits and timers of the game are of a few milliseconds
    api_register(THREADS, (int)(sizeof THREADS / sizeof THREADS[0]));
}

}  // namespace spb
