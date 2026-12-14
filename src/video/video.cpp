// See video.h.
#include "video.h"

#include <cstdarg>
#include <cstdio>
#include <string>

#include "wait_picture.h"
#include "window.h"

namespace spb {
namespace {
void log_line(const char* format, ...) {
    va_list a;
    va_start(a, format);
    std::vfprintf(stdout, format, a);
    va_end(a);
    std::fputc('\n', stdout);
}
}  // namespace

std::recursive_mutex& video_lock() {
    static std::recursive_mutex m;
    return m;
}

bool video_start(const char* cache_file) {
    std::lock_guard<std::recursive_mutex> lock(video_lock());
    static bool tried, works;
    if (!tried && window_handle()) {
        tried = true;
        if (cache_file) vkp_set_pipeline_cache_file(cache_file);
        works = vkp_init(window_handle(), log_line) != 0;
    }
    return works;
}

namespace {
nico::WaitSpinner g_spinner;
bool g_waiting;                 // the logo is in the window
ULONGLONG g_prepare_from;       // when video_prepare began (ms)
bool g_bar;                     // "Compiling shaders" is shown

// The window's picture while there is none of the program's own: the logo, a line and a bar
// under it (nico::wait_picture), as it is: the window's size
void show_wait(const char* line, float done) {
    RECT r;
    HWND hwnd = window_handle();
    if (!hwnd || !GetClientRect(hwnd, &r) || r.right <= 0 || r.bottom <= 0) return;
    std::vector<uint32_t> px = nico::wait_picture(r.right, r.bottom, line, done);
    vkp_present(px.data(), r.right, r.bottom, r.right);
    window_drawn();
    g_waiting = true;
    // A look at the window's messages, taking none of them: Windows does not take it for hung
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    // No line: the spinner says the program is at work; with one, its bar says it
    g_spinner.show(hwnd, !line);
}

void prepared(int made, int of) {
    // The bar only when it takes long (a tenth of a second: the menus' own pipelines and the
    // first of the race's with nothing in the driver's cache)
    if (!g_waiting || of <= 0) return;
    if (!g_bar && GetTickCount64() - g_prepare_from < 100) return;
    g_bar = true;
    show_wait("Compiling shaders", (float)made / (float)of);
}
}  // namespace

void video_prepare(bool wait, const uint32_t* mark, int mark_w, int mark_h) {
    std::lock_guard<std::recursive_mutex> lock(video_lock());
    g_prepare_from = GetTickCount64();
    if (wait) {
        nico::wait_mark(mark, mark_w, mark_h);
        show_wait(nullptr, -1.0f);
    }
    vkp_prepare(prepared);
    if (g_bar) show_wait(nullptr, -1.0f);   // (compiled: the logo and its spinner until the first picture)
    g_bar = false;
}

void video_wait_over() {
    g_spinner.stop();
    g_waiting = false;
    window_drawn();
}

}  // namespace spb
