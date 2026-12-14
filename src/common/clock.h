// Seconds from a fixed origin (QueryPerformanceCounter): one clock for the
// game thread, the window and the presenter, so their times can be compared
// (the frame log mixes them)
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>

inline double qpc_seconds() {
    static const LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return double(now.QuadPart) / double(freq.QuadPart);
}

// A [boot] line (the launch's timing log, as Sega Rally 2 Native's): what was done, the time it
// took since the line before and since the program started (its first line)
inline void boot_log(const char* what) {
    static const double from = qpc_seconds();
    static double last = from;
    double now = qpc_seconds();
    std::printf("[boot] %-26s %6.0f ms  (%.0f ms since the start)\n", what, (now - last) * 1000, (now - from) * 1000);
    last = now;
}
