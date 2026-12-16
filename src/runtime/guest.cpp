// See guest.h.
#include "guest.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "guest_internal.h"
#include "winapi.h"

extern "C" {
uint8_t* g_guest;       // GUEST(a) in x86_rt.h
uint32_t g_rb;          // the exe is at its own base: nothing moves
}

namespace spb {

uint32_t g_image_base;

namespace {

// ---- the guest's address space -------------------------------------------
// The layout, chosen by us (the exe's image fixes only its own range):
//   0x00100000  the first thread's stack, 1 MB, growing down from 0x00200000
//   0x00400000  SpeedBusters.exe's image (its own base)
//   0x10000000  the game's DLLs, each at an address of its own (guest_modules.cpp)
//   0x14000000  reservations (VirtualAlloc, the heap, the other threads' stacks)
//   0x7ffd0000  the threads' TEBs, one page each, from the top down
//   0xf0000000  thunks (imports and functions of ours): addresses only, never read
constexpr uint32_t STACK_BASE = 0x00100000, STACK_SIZE = 0x00100000;
constexpr uint32_t ARENA_BASE = 0x14000000, ARENA_END = 0x70000000;
constexpr uint32_t TEB_TOP = 0x7ffde000;
constexpr int MAX_THREADS = 64;                 // at a time; the game and its DLLs run about 5
constexpr uint32_t THUNK_BASE = 0xf0000000;

// The guest's memory, and with it these, outlive every other static: the sounds (winapi_dsound.cpp's
// g_sounds) give theirs back while the program ends, after main, and the order in which statics of
// different files go is not set. Never destroyed: llvm-mingw's build crashed on the way out locking
// a mutex already gone (2026-12-14)
std::recursive_mutex& g_memory = *new std::recursive_mutex;     // the reservations and the heap
std::map<uint32_t, uint32_t>& g_reserved = *new std::map<uint32_t, uint32_t>;   // start -> size

// ---- translated functions and thunks --------------------------------------
// By address: a table for each 64 KB that has any
RecompFn* g_code[0x10000];

struct Thunk {
    std::string name;
    ApiFn fn;
    int nargs;
};
// Never moved or removed: other threads call through them while one is added
constexpr uint32_t MAX_THUNKS = 4096;
Thunk g_thunks[MAX_THUNKS];
std::atomic<uint32_t> g_thunk_count;
std::map<std::string, uint32_t> g_thunk_of;     // "DLL!name" -> its address
std::mutex g_thunk_mutex;
std::vector<ApiDef> g_apis;
uint32_t g_stop_at;

// Why the run ends, once something ends it
std::atomic<bool> g_stopping;
std::mutex g_stop_mutex;
bool g_stop_ok;
std::string g_stop_what;
HANDLE g_stop_event;

// Our menu is up (guest_freeze): every thread of the game but the first waits for this, and its
// clock stands still at g_frozen_at, behind the real one by all the times before
std::atomic<bool> g_frozen;
HANDLE g_thaw_event;
std::atomic<int64_t> g_frozen_at, g_frozen_for;

int64_t ticks() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

struct GuestThread {
    Ctx ctx;
    uint32_t id, teb, stack, stack_size;
    uint32_t start, param;
    int slot;
    HANDLE handle;                  // the first thread has none: nobody else has a handle of it
    std::atomic<int> suspended;
    std::atomic<bool> ended;        // by another thread
    uint32_t end_code;
    HANDLE changed;                 // set with each of the three
};
thread_local GuestThread* t_thread;
// What guest_thread_terminate makes a thread throw (GuestThreadExit would run its DLLs' code)
struct GuestThreadKilled { uint32_t code; };

RecompFn translated(uint32_t a) {
    RecompFn* page = g_code[a >> 16];
    return page ? page[a & 0xffff] : nullptr;
}

std::string hex(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%08x", v);
    return b;
}

// SPB_API_TRACE=1: every call to Windows, with its first arguments (as many as
// it has, up to 6) and what it returned
const bool g_trace = std::getenv("SPB_API_TRACE") != nullptr;

void trace_call(Ctx* c, const Thunk& t, uint32_t from, const uint32_t* args, int n) {
    char line[256];
    int at = std::snprintf(line, sizeof line, "[%u] %s(", guest_thread_id(), t.name.c_str());
    for (int i = 0; i < n; i++) at += std::snprintf(line + at, sizeof line - at, i ? ", %x" : "%x", args[i]);
    std::printf("%s) = %x  from %08x\n", line, c->eax, from);
    std::fflush(stdout);
}

// A call or jump to an address that is not translated code: a thunk runs our
// implementation; anything else stops the guest
void call_out(Ctx* c, uint32_t target, uint32_t from) {
    uint32_t i = (target - THUNK_BASE) / 4;
    if (target >= THUNK_BASE && i < g_thunk_count) {
        const Thunk& t = g_thunks[i];
        if (g_stopping || g_frozen || t_thread->suspended > 0 || t_thread->ended) guest_check_stop();
        c->eip = from;   // the guest return address, already off the stack when an import runs
        if (!t.fn) throw GuestStop(false, t.name + " is not implemented (called from " + hex(from) + ")");
        if (g_trace) {
            uint32_t args[6];
            int n = std::min(t.nargs, 6);
            for (int k = 0; k < n; k++) args[k] = ARG(k);
            t.fn(c);
            trace_call(c, t, from, args, n);
        } else {
            t.fn(c);
        }
        c->esp += 4u * (uint32_t)t.nargs;
        return;
    }
    throw GuestStop(false, "call to " + hex(target) + " from " + hex(from) + ": neither translated code nor an import");
}

uint32_t add_thunk(const std::string& name, ApiFn fn, int nargs) {
    uint32_t i = g_thunk_count;
    if (i == MAX_THUNKS) throw GuestStop(false, "no room for " + name + " (MAX_THUNKS)");
    g_thunks[i] = {name, fn, nargs};
    g_thunk_count = i + 1;
    return THUNK_BASE + 4u * i;
}

}  // namespace

void code_set(uint32_t addr, RecompFn fn) {
    RecompFn*& page = g_code[addr >> 16];
    if (!page) page = (RecompFn*)std::calloc(0x10000, sizeof(RecompFn));
    page[addr & 0xffff] = fn;
}

// ---- memory ---------------------------------------------------------------
uint32_t guest_reserve(uint32_t at, uint32_t size) {
    std::lock_guard<std::recursive_mutex> lock(g_memory);
    size = (size + 0xffffu) & ~0xffffu;
    if (!size) return 0;
    if (!at) {                  // the first gap that holds it
        at = ARENA_BASE;
        for (auto it = g_reserved.lower_bound(ARENA_BASE); it != g_reserved.end(); ++it) {
            if (it->first >= at + (uint64_t)size) break;
            at = it->first + it->second;
        }
        if (at + (uint64_t)size > ARENA_END) return 0;
    } else {
        at &= ~0xffffu;
        auto next = g_reserved.lower_bound(at);
        if (next != g_reserved.end() && next->first < at + size) return 0;
        if (next != g_reserved.begin()) {
            auto prev = std::prev(next);
            if (prev->first + prev->second > at) return 0;
        }
    }
    g_reserved[at] = size;
    return at;
}

bool guest_commit(uint32_t addr, uint32_t size) {
    if (!size) return true;
    return VirtualAlloc(g_guest + addr, size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}

void guest_decommit(uint32_t addr, uint32_t size) {
    if (size) VirtualFree(g_guest + addr, size, MEM_DECOMMIT);
}

bool guest_reservation(uint32_t addr, uint32_t* start, uint32_t* size) {
    std::lock_guard<std::recursive_mutex> lock(g_memory);
    auto it = g_reserved.upper_bound(addr);
    if (it == g_reserved.begin()) return false;
    --it;
    if (addr - it->first >= it->second) return false;
    if (start) *start = it->first;
    if (size) *size = it->second;
    return true;
}

void guest_release(uint32_t start) {
    std::lock_guard<std::recursive_mutex> lock(g_memory);
    auto it = g_reserved.find(start);
    if (it == g_reserved.end()) return;
    guest_decommit(it->first, it->second);
    g_reserved.erase(it);
}

// ---- the heap ---------------------------------------------------------------
// Blocks of 16-byte multiples with an 8-byte header (size, a mark), kept in
// free lists by size once freed; large ones get pages of their own. Simple
// on purpose: the C runtime of the game sits on top with its own small-block
// heap, and asks this one for few, big blocks.
namespace {
constexpr uint32_t HEAP_MARK = 0x48454150;      // "PAEH"
constexpr uint32_t HEAP_CHUNK = 0x00400000, HEAP_BIG = 0x00010000;
uint32_t g_heap_at, g_heap_left;
std::map<uint32_t, std::vector<uint32_t>>& g_heap_free = *new std::map<uint32_t, std::vector<uint32_t>>;   // (never destroyed, as g_memory)
}  // namespace

uint32_t guest_malloc(uint32_t size, bool zero) {
    std::lock_guard<std::recursive_mutex> lock(g_memory);
    uint32_t need = ((size ? size : 1) + 15u) & ~15u;
    uint32_t block = 0;
    if (need >= HEAP_BIG) {
        uint32_t total = (need + 16 + 0xfffu) & ~0xfffu;
        uint32_t at = guest_reserve(0, total);
        if (!at || !guest_commit(at, total)) return 0;
        block = at + 8;             // fresh pages: already zero
        WR32(at, need);
        WR32(at + 4, HEAP_MARK);
        return block;
    }
    auto it = g_heap_free.find(need);
    if (it != g_heap_free.end() && !it->second.empty()) {
        block = it->second.back();
        it->second.pop_back();
        if (zero) std::memset(g_guest + block, 0, need);
    } else {
        if (g_heap_left < need + 8) {
            g_heap_at = guest_reserve(0, HEAP_CHUNK);
            if (!g_heap_at || !guest_commit(g_heap_at, HEAP_CHUNK)) return 0;
            g_heap_left = HEAP_CHUNK;
        }
        block = g_heap_at + 8;
        g_heap_at += need + 8;
        g_heap_left -= need + 8;
    }
    WR32(block - 8, need);
    WR32(block - 4, HEAP_MARK);
    return block;
}

uint32_t guest_msize(uint32_t p) {
    return p && RD32(p - 4) == HEAP_MARK ? RD32(p - 8) : 0;
}

void guest_free(uint32_t p) {
    std::lock_guard<std::recursive_mutex> lock(g_memory);
    if (!p || RD32(p - 4) != HEAP_MARK) return;
    uint32_t need = RD32(p - 8);
    WR32(p - 4, 0);                 // a second free of it is ignored
    if (need >= HEAP_BIG) guest_release(p - 8);
    else g_heap_free[need].push_back(p);
}

uint32_t guest_strdup(const std::string& s) {
    uint32_t p = guest_malloc((uint32_t)s.size() + 1, false);
    if (p) std::memcpy(g_guest + p, s.c_str(), s.size() + 1);
    return p;
}

std::string guest_str(uint32_t a) {
    return a ? std::string((const char*)g_guest + a) : std::string();
}

// ---- the API table ------------------------------------------------------------
void api_register(const ApiDef* defs, int n) {
    g_apis.insert(g_apis.end(), defs, defs + n);
}

const ApiDef* api_find(const std::string& dll, const std::string& name) {
    for (const ApiDef& d : g_apis)
        if (dll == d.dll && name == d.name) return &d;
    return nullptr;
}

bool api_has_dll(const std::string& dll) {
    for (const ApiDef& d : g_apis)
        if (dll == d.dll) return true;
    return false;
}

uint32_t api_thunk(const std::string& dll, const std::string& name) {
    std::lock_guard<std::mutex> lock(g_thunk_mutex);
    uint32_t& at = g_thunk_of[dll + "!" + name];
    if (!at) {
        const ApiDef* api = api_find(dll, name);
        if (api && api->nargs == API_DATA) at = guest_malloc(4, true);
        else at = add_thunk(dll + "!" + name, api ? api->fn : nullptr, api ? api->nargs : 0);
    }
    return at;
}

uint32_t host_thunk(const char* what, int nargs, ApiFn fn) {
    std::lock_guard<std::mutex> lock(g_thunk_mutex);
    return add_thunk(what, fn, nargs);
}

// ---- set-up ---------------------------------------------------------------------
// ---- threads -----------------------------------------------------------------------
namespace {

std::mutex g_threads_mutex;
bool g_teb_used[MAX_THREADS];
std::vector<GuestThread*> g_threads;            // running, but for the first
uint32_t g_next_id = 1;

constexpr uint32_t RETURN_SENTINEL = THUNK_BASE - 4;    // where a function called by us "returns"

// Its TEB as the C runtime's code reads it (the SEH chain: none, the stack's
// limits, itself), and its registers
bool thread_set_up(GuestThread* t, std::string* err) {
    {
        std::lock_guard<std::mutex> lock(g_threads_mutex);
        t->slot = 0;
        while (t->slot < MAX_THREADS && g_teb_used[t->slot]) t->slot++;
        if (t->slot == MAX_THREADS) {
            *err = "more than " + std::to_string(MAX_THREADS) + " threads";
            return false;
        }
        g_teb_used[t->slot] = true;
        t->id = g_next_id++;
    }
    t->teb = TEB_TOP - 0x1000u * (uint32_t)t->slot;
    if (!guest_commit(t->stack, t->stack_size) || !guest_commit(t->teb, 0x1000)) {
        *err = "could not commit a thread's stack";
        return false;
    }
    std::memset(g_guest + t->teb, 0, 0x1000);
    WR32(t->teb + 0x00, 0xffffffffu);
    WR32(t->teb + 0x04, t->stack + t->stack_size);
    WR32(t->teb + 0x08, t->stack);
    WR32(t->teb + 0x18, t->teb);
    WR32(t->teb + 0x24, t->id);
    std::memset(&t->ctx, 0, sizeof t->ctx);
    t->ctx.esp = t->stack + t->stack_size - 0x100;
    t->ctx.fs_base = t->teb;
    t->ctx.fcw = 0x027f;            // as Windows starts a thread: 53 bits, to nearest
    return true;
}

}  // namespace

void guest_describe_fault(EXCEPTION_POINTERS* ep, char* out, size_t cap) {
    const EXCEPTION_RECORD* r = ep->ExceptionRecord;
    uint64_t a = r->ExceptionInformation[1];
    uint64_t g = (uint64_t)(uintptr_t)g_guest;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && g && a >= g && a < g + (1ull << 32)) {
        const Ctx* c = t_thread ? &t_thread->ctx : nullptr;
        std::snprintf(out, cap, "the guest %s 0x%08x, which is not mapped (esp %08x, last returned to %08x)",
                      r->ExceptionInformation[0] ? "wrote to" : "read", (unsigned)(a - g), c ? c->esp : 0, c ? c->eip : 0);
        return;
    }
    // Ours (or a driver's): the module and the offset in it, which a build's map file names
    HMODULE m = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)r->ExceptionAddress, &m) && m) {
        GetModuleFileNameA(m, name, sizeof name);
        if (const char* slash = std::strrchr(name, '\\')) std::memmove(name, slash + 1, std::strlen(slash));
    }
    uintptr_t off = (uintptr_t)r->ExceptionAddress - (uintptr_t)m;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
        std::snprintf(out, cap, "access violation at %s+0x%llx (%s host address %p)", name, (unsigned long long)off,
                      r->ExceptionInformation[0] ? "writing" : "reading", (void*)(uintptr_t)a);
    else
        std::snprintf(out, cap, "exception 0x%08lx at %s+0x%llx", (unsigned long)r->ExceptionCode, name,
                      (unsigned long long)off);
}

namespace {

#if defined(_MSC_VER)
// A fault in the guest's code (a read or write outside what is committed):
// reported with the guest address, not as a crash of ours
int fault_filter(EXCEPTION_POINTERS* ep, char* out, size_t cap) {
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    guest_describe_fault(ep, out, cap);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

// What a thread does, until it ends or the run is stopped: its exit code
uint32_t run_guarded(GuestThread* t) {
    try {
        if (t->id == 1) {
            guest_call(&t->ctx, t->start, {});
            guest_stop(true, "the entry function returned");
            return 0;
        }
        uint32_t code;
        guest_check_stop();                 // created suspended
        modules_thread(&t->ctx, 2);
        try {
            code = guest_call(&t->ctx, t->start, {t->param});
        } catch (const GuestThreadExit& e) {
            code = e.code;
        }
        modules_thread(&t->ctx, 3);
        return code;
    } catch (const GuestThreadKilled& k) {
        return k.code;
    } catch (const GuestStop& s) {
        guest_stop(s.ok, s.what());
    } catch (const GuestThreadExit&) {
        guest_stop(true, "the first thread ended");
    }
    return 0;
}

void stop_at_fault(const char* what) { guest_stop(false, what); }

uint32_t run_thread(GuestThread* t) {
    t_thread = t;
#if defined(_MSC_VER)
    static thread_local char fault[200];        // (MSVC allows no __try in a function with objects to unwind)
    fault[0] = 0;
    __try {
        return run_guarded(t);
    } __except (fault_filter(GetExceptionInformation(), fault, sizeof fault)) {
        stop_at_fault(fault);
        return 0;
    }
#else
    return run_guarded(t);
#endif
}

DWORD WINAPI thread_main(void* p) {
    GuestThread* t = (GuestThread*)p;
    uint32_t code = run_thread(t);
    if (!g_stopping) guest_release(t->stack);
    std::lock_guard<std::mutex> lock(g_threads_mutex);
    if (!g_stopping) g_teb_used[t->slot] = false;
    g_threads.erase(std::find(g_threads.begin(), g_threads.end(), t));
    CloseHandle(t->handle);
    CloseHandle(t->changed);
    delete t;
    return code;
}

}  // namespace

uint32_t guest_thread_id() { return t_thread ? t_thread->id : 0; }

uint32_t guest_thread_host_id(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_threads_mutex);
    for (GuestThread* t : g_threads)
        if (t->id == id) return GetThreadId(t->handle);
    return 0;
}

void* guest_thread(uint32_t start, uint32_t param, uint32_t stack_size, bool suspended, uint32_t* id) {
    GuestThread* t = new GuestThread();
    std::string err;
    t->start = start;
    t->param = param;
    t->stack_size = std::max(stack_size, STACK_SIZE);       // (0 asks for the exe's own, 1 MB)
    t->stack = guest_reserve(0, t->stack_size);
    if (!t->stack || !thread_set_up(t, &err)) {
        if (t->stack) guest_release(t->stack);
        delete t;
        return nullptr;
    }
    *id = t->id;
    // the host's stack: the translated functions' C frames, far bigger than the x86's
    t->suspended = suspended ? 1 : 0;
    t->changed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE h = CreateThread(nullptr, 64u << 20, thread_main, t,
                            STACK_SIZE_PARAM_IS_A_RESERVATION | CREATE_SUSPENDED, nullptr);
    if (!h) {
        guest_release(t->stack);
        CloseHandle(t->changed);
        delete t;
        return nullptr;
    }
    DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &t->handle, 0, FALSE, DUPLICATE_SAME_ACCESS);
    {
        std::lock_guard<std::mutex> lock(g_threads_mutex);
        g_threads.push_back(t);
    }
    ResumeThread(h);                        // suspended for the game: in run_guarded's first check
    return h;
}

namespace {
// Does something to the running thread a handle is of; false when it is of none
template <class F>
bool with_thread(HANDLE h, F f) {
    std::lock_guard<std::mutex> lock(g_threads_mutex);
    DWORD id = GetThreadId(h);
    for (GuestThread* t : g_threads)
        if (GetThreadId(t->handle) == id) {
            f(t);
            SetEvent(t->changed);
            return true;
        }
    return false;
}
}  // namespace

int guest_thread_suspend(void* thread) {
    int before = -1;
    with_thread(thread, [&](GuestThread* t) { before = t->suspended++; });
    return before;
}
int guest_thread_resume(void* thread) {
    int before = -1;
    with_thread(thread, [&](GuestThread* t) {
        before = t->suspended;
        if (before > 0) t->suspended--;
    });
    return before;
}
bool guest_thread_terminate(void* thread, uint32_t code) {
    return with_thread(thread, [&](GuestThread* t) {
        t->end_code = code;
        t->ended = true;
    });
}

void guest_stop(bool ok, const std::string& what) {
    std::lock_guard<std::mutex> lock(g_stop_mutex);
    if (g_stopping) return;                 // the first reason is the one that counts
    g_stop_ok = ok;
    g_stop_what = what;
    g_stopping = true;
    SetEvent(g_stop_event);
}

void* guest_stop_event() { return g_stop_event; }

void guest_freeze(bool on) {
    if (on == g_frozen) return;
    if (on) {
        ResetEvent(g_thaw_event);
        g_frozen_at = ticks();
        g_frozen = true;
    } else {
        g_frozen_for += ticks() - g_frozen_at;          // (before anybody else of the game can look)
        g_frozen = false;
        SetEvent(g_thaw_event);
    }
}
bool guest_frozen() { return g_frozen; }
int64_t guest_ticks() { return (g_frozen ? g_frozen_at.load() : ticks()) - g_frozen_for; }

void guest_check_stop() {
    for (GuestThread* t = t_thread; t; ) {
        if (t->changed) ResetEvent(t->changed);         // (before looking: a change after it sets it again)
        if (g_stopping) break;
        if (t->ended) throw GuestThreadKilled{t->end_code};
        bool frozen = g_frozen && t->handle;            // (the first, which has none, shows the menu)
        if (t->suspended <= 0 && !frozen) return;
        HANDLE any[3] = {t->changed, g_stop_event, g_thaw_event};
        WaitForMultipleObjects(frozen ? 3 : 2, any, FALSE, INFINITE);
    }
    if (!g_stopping) return;
    std::lock_guard<std::mutex> lock(g_stop_mutex);
    throw GuestStop(g_stop_ok, g_stop_what);
}

uint32_t guest_wait(void* const* handles, uint32_t n, uint32_t ms, uint32_t messages) {
    HANDLE h[MAXIMUM_WAIT_OBJECTS];
    std::copy(handles, handles + n, h);
    uint32_t all = n;
    h[all++] = g_stop_event;
    if (t_thread && t_thread->changed) h[all++] = t_thread->changed;
    ULONGLONG until = GetTickCount64() + ms;
    for (;;) {
        DWORD r = messages ? MsgWaitForMultipleObjectsEx(all, h, ms, messages, MWMO_INPUTAVAILABLE)
                           : WaitForMultipleObjects(all, h, FALSE, ms);
        if (messages && r == WAIT_OBJECT_0 + all) return WAIT_OBJECT_0 + n;
        if (r < WAIT_OBJECT_0 + n || r >= WAIT_OBJECT_0 + all) {
            if (g_frozen) guest_check_stop();
            return r;
        }
        guest_check_stop();                 // returns when it was only suspended for a while
        if (ms != INFINITE) ms = (uint32_t)std::max<int64_t>(0, (int64_t)(until - GetTickCount64()));
    }
}

// ---- calls into the guest -------------------------------------------------------------
uint32_t guest_call(Ctx* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    uint32_t esp = c->esp;
    c->esp -= 4u * (uint32_t)args.size();
    uint32_t at = c->esp;
    for (uint32_t a : args) {
        WR32(at, a);
        at += 4;
    }
    rt_call(c, fn, RETURN_SENTINEL);
    c->esp = esp;                           // whoever removes the arguments, cdecl or stdcall
    return c->eax;
}

namespace {
uint32_t callback_guarded(uint32_t fn, std::initializer_list<uint32_t> args) {
    try {
        // the function of ours the thread is in still has its registers to return to
        Ctx before = t_thread->ctx;
        uint32_t r = guest_call(&t_thread->ctx, fn, args);
        t_thread->ctx = before;
        return r;
    } catch (const GuestStop& s) {
        guest_stop(s.ok, s.what());
    } catch (const GuestThreadExit&) {
        guest_stop(false, "a thread ended inside a window procedure");
    } catch (const GuestThreadKilled&) {}   // (its flag stays: the next check throws it again)
    return 0;
}
}  // namespace

uint32_t guest_callback(uint32_t fn, std::initializer_list<uint32_t> args) {
    if (!t_thread || g_stopping) return 0;
#if defined(_MSC_VER)
    static thread_local char fault[200];
    __try {
        return callback_guarded(fn, args);
    } __except (fault_filter(GetExceptionInformation(), fault, sizeof fault)) {
        stop_at_fault(fault);
        return 0;
    }
#else
    return callback_guarded(fn, args);
#endif
}

// ---- set-up ---------------------------------------------------------------------
bool guest_init(std::string* err) {
    g_guest = (uint8_t*)VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_NOACCESS);
    if (!g_guest) {
        if (err) *err = "could not reserve the guest's 4 GB of address space";
        return false;
    }
    g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_thaw_event = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    g_reserved[STACK_BASE] = STACK_SIZE;
    uint32_t tebs = TEB_TOP - 0x1000u * (MAX_THREADS - 1);
    g_reserved[tebs & ~0xffffu] = (TEB_TOP | 0xffffu) + 1 - (tebs & ~0xffffu);
    winapi_kernel32_register();
    winapi_files_register();
    winapi_threads_register();
    winapi_user32_register();
    winapi_window_register();
    winapi_misc_register();
    winapi_msvcrt_register();
    winapi_ddraw_register();
    winapi_dinput_register();
    winapi_dsound_register();
    return true;
}

// ---- running ------------------------------------------------------------------------
GuestStop guest_run(uint32_t entry, uint32_t stop_at) {
    static GuestThread first;               // the calling thread is the game's first one
    first.start = entry;
    first.stack = STACK_BASE;
    first.stack_size = STACK_SIZE;
    std::string err;
    if (!thread_set_up(&first, &err)) return GuestStop(false, err);
    g_stop_at = stop_at;
    run_thread(&first);
    // The others stop at their next call out of the translated code. Waited for: one still at it
    // while the program ended used what was already destroyed (a crash in 1 run of 600 of the threads' test)
    for (int i = 0; i < 2000; i++) {
        {
            std::lock_guard<std::mutex> lock(g_threads_mutex);
            if (g_threads.empty()) break;
        }
        Sleep(1);
    }
    std::lock_guard<std::mutex> lock(g_stop_mutex);
    return GuestStop(g_stop_ok, g_stop_what);
}

}  // namespace spb

// ---- what the translated code calls (x86_rt.h) ----------------------------------------
extern "C" void rt_call(Ctx* c, uint32_t target, uint32_t ret) {
    using namespace spb;
    if (target == g_stop_at && g_stop_at) throw GuestStop(true, "reached " + hex(target));
    if (RecompFn f = translated(target)) {
        c->esp -= 4;
        WR32(c->esp, ret);
        f(c);
        return;
    }
    call_out(c, target, ret);
}

extern "C" void rt_jump(Ctx* c, uint32_t target) {
    using namespace spb;
    if (RecompFn f = translated(target)) {      // a tail call: the return address is already there
        f(c);
        return;
    }
    uint32_t ret = RD32(c->esp);                // an import reached by a jump: it returns for us
    c->esp += 4;
    call_out(c, target, ret);
    c->eip = ret;
}

extern "C" void rt_bad_jump(Ctx* c, uint32_t target, uint32_t where) {
    (void)c;
    throw spb::GuestStop(false, "the switch at " + spb::hex(where) + " went to " + spb::hex(target) +
                                    ", which its table does not list");
}
