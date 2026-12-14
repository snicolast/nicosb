// The game's threads as threads of ours: what KERNEL32 and WINMM do for them,
// called as the game calls it (arguments on the guest's stack), from functions
// of ours that stand for the game's. No file of the game is needed
#include <atomic>
#include <cstdio>
#include <string>

#include "../src/runtime/guest.h"
#include "../src/runtime/winapi.h"

using namespace spb;

static std::atomic<int> failures;

static void expect(const char* what, uint32_t got, uint32_t want) {
    if (got == want) return;
    std::printf("FAIL: %s: %u, want %u\n", what, got, want);
    failures++;
}

// Windows' function, as a call of the game
static uint32_t win(Ctx* c, const char* name, std::initializer_list<uint32_t> args, const char* dll = "KERNEL32") {
    return guest_call(c, api_thunk(dll, name), args);
}

constexpr uint32_t FOREVER = 0xffffffffu;
static uint32_t g_cs, g_count, g_count2, g_tls, g_mutex, g_semaphore, g_event, g_ticks;

// Adds to a count that only the critical section protects, then to another that only the mutex does
static void worker(Ctx* c) {
    uint32_t n = ARG(0), id = win(c, "GetCurrentThreadId", {});
    win(c, "TlsSetValue", {g_tls, n});
    win(c, "SetLastError", {1000 + n});
    for (int i = 0; i < 20000; i++) {
        win(c, "EnterCriticalSection", {g_cs});
        win(c, "EnterCriticalSection", {g_cs});         // its own again
        WR32(g_count, RD32(g_count) + 1);
        win(c, "LeaveCriticalSection", {g_cs});
        win(c, "LeaveCriticalSection", {g_cs});
    }
    expect("its own last error", win(c, "GetLastError", {}), 1000 + n);
    expect("its own value", win(c, "TlsGetValue", {g_tls}), n);
    expect("its own id", win(c, "GetCurrentThreadId", {}), id);
    for (int i = 0; i < 2000; i++) {
        expect("the mutex", win(c, "WaitForSingleObject", {g_mutex, FOREVER}), 0);
        WR32(g_count2, RD32(g_count2) + 1);
        win(c, "ReleaseMutex", {g_mutex});
    }
    win(c, "ReleaseSemaphore", {g_semaphore, 1, 0});
    if (n == 3) win(c, "ExitThread", {33});
    c->eax = n;
}

static void tick(Ctx* c) {
    WR32(g_ticks, RD32(g_ticks) + 1);
    expect("the timer's argument", ARG(2), 77);
    if (RD32(g_ticks) == 10) win(c, "SetEvent", {g_event});
}

// Stops everything while the first thread waits for something nobody will signal
static void stopper(Ctx* c) {
    win(c, "Sleep", {50});
    win(c, "ExitProcess", {7});
}

static void first(Ctx* c) {
    g_cs = guest_malloc(24, true);
    g_count = guest_malloc(4, true);
    g_count2 = guest_malloc(4, true);
    g_ticks = guest_malloc(4, true);
    g_tls = win(c, "TlsAlloc", {});
    g_mutex = win(c, "CreateMutexA", {0, 0, 0});
    g_semaphore = win(c, "CreateSemaphoreA", {0, 0, 4, 0});
    g_event = win(c, "CreateEventA", {0, 0, 0, 0});
    win(c, "InitializeCriticalSection", {g_cs});

    constexpr uint32_t N = 4;
    uint32_t start = host_thunk("worker", 1, worker), threads = guest_malloc(4 * N, true), id = guest_malloc(4, true);
    for (uint32_t i = 0; i < N; i++) {
        WR32(threads + 4 * i, win(c, "CreateThread", {0, 0, start, i, 0, id}));
        expect("another id", RD32(id) != 1, 1);
    }
    expect("all of them end", win(c, "WaitForMultipleObjects", {N, threads, 1, 60000}), 0);
    expect("nothing lost to the critical section", RD32(g_count), N * 20000);
    expect("nothing lost to the mutex", RD32(g_count2), N * 2000);
    for (uint32_t i = 0; i < N; i++) expect("the semaphore", win(c, "WaitForSingleObject", {g_semaphore, 0}), 0);
    expect("the semaphore, empty", win(c, "WaitForSingleObject", {g_semaphore, 0}), 258);
    for (uint32_t i = 0; i < N; i++) expect("closed", win(c, "CloseHandle", {RD32(threads + 4 * i)}), 1);
    expect("closed twice", win(c, "CloseHandle", {RD32(threads)}), 0);

    // a timer of 5 ms, until the tenth time
    uint32_t t0 = win(c, "timeGetTime", {}, "WINMM");
    uint32_t timer = win(c, "timeSetEvent", {5, 0, host_thunk("tick", 5, tick), 77, 1}, "WINMM");
    expect("the timer", win(c, "WaitForSingleObject", {g_event, 5000}), 0);
    win(c, "timeKillEvent", {timer}, "WINMM");
    uint32_t took = win(c, "timeGetTime", {}, "WINMM") - t0;
    expect("the timer's time (50 ms or little more)", took >= 48 && took < 500, 1);

    // memory that is given back is used again, and comes zeroed
    uint32_t a = win(c, "VirtualAlloc", {0, 0x200000, 0x3000, 4});
    WR32(a, 5);
    win(c, "VirtualFree", {a, 0, 0x8000});
    uint32_t b = win(c, "VirtualAlloc", {0, 0x200000, 0x3000, 4});
    expect("the same place again", b, a);
    expect("zeroed", RD32(b), 0);

    win(c, "CreateThread", {0, 0, host_thunk("stopper", 1, stopper), 0, 0, id});
    win(c, "WaitForSingleObject", {g_event, FOREVER});
    std::printf("FAIL: the wait ended\n");
    failures++;
}

int main() {
    std::string err;
    if (!guest_init(&err)) {
        std::printf("FAIL: %s\n", err.c_str());
        return 1;
    }
    GuestStop stop = guest_run(host_thunk("first", 0, first), 0);
    if (!stop.ok || std::string(stop.what()) != "the game ended with code 7") {
        std::printf("FAIL: stopped: %s\n", stop.what());
        failures++;
    }
    if (!failures) std::printf("test_guest_threads: ok\n");
    return failures ? 1 : 0;
}
