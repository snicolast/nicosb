// See window.h.
#include "window.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")   // (window_refresh_period)

namespace spb {
namespace {

HWND g_hwnd;
WindowHook g_hook, g_menu_hook;
std::atomic<int> g_w{640}, g_h{480};            // the game's thread sets them, the window's reads them
std::atomic<bool> g_cursor{true};
std::atomic<int> g_menu_cursor{-1};
std::atomic<long> g_mouse_x, g_mouse_y;         // the last place known, in the picture
bool g_sized, g_fullscreen;
bool g_drawn;                                   // window_drawn's
int g_want_w, g_want_h;                         // window_mode's, before it is shown
float g_shape = 4.0f / 3.0f;                    // window_shape's

// (Sega Rally 2 Native's shapes)
bool usual_shape(double w, double h) {
    static const double SHAPES[] = {4.0 / 3, 5.0 / 4, 16.0 / 10, 16.0 / 9, 64.0 / 27, 43.0 / 18, 12.0 / 5, 32.0 / 9};
    for (double s : SHAPES)
        if (std::abs(w / h / s - 1) < 0.002) return true;
    return false;
}
WINDOWPLACEMENT g_placement = {sizeof g_placement};

// The picture's rectangle in the window's inside, as vk_present.c fits it
RECT fitted() {
    RECT c = {};
    GetClientRect(g_hwnd, &c);
    LONG W = std::max<LONG>(c.right, 1), H = std::max<LONG>(c.bottom, 1), w = g_w, h = g_h;
    LONG dw = W, dh = (LONG)((long long)W * h / w);
    if (dh > H) dh = H, dw = (LONG)((long long)H * w / h);
    dw = std::max<LONG>(dw, 1);
    dh = std::max<LONG>(dh, 1);
    LONG x = (W - dw) / 2, y = (H - dh) / 2;
    return {x, y, x + dw, y + dh};
}

POINT to_picture(POINT p) {
    RECT r = fitted();
    LONG w = g_w, h = g_h;
    long long x = (long long)(p.x - r.left) * w / (r.right - r.left), y = (long long)(p.y - r.top) * h / (r.bottom - r.top);
    POINT q = {(LONG)std::clamp<long long>(x, 0, w - 1), (LONG)std::clamp<long long>(y, 0, h - 1)};
    g_mouse_x = q.x;
    g_mouse_y = q.y;
    return q;
}

MONITORINFOEXW monitor() {
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    return mi;
}

// A window in the middle, with this inside; smaller, the same shape, where it does not fit
void place(int w, int h) {
    MONITORINFOEXW mi = monitor();
    RECT r = {0, 0, 0, 0};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    int bw = r.right - r.left, bh = r.bottom - r.top;           // its frame
    int ww = mi.rcWork.right - mi.rcWork.left, wh = mi.rcWork.bottom - mi.rcWork.top;
    double k = std::min({1.0, (double)(ww - bw) / w, (double)(wh - bh) / h});
    int cw = std::max(320, (int)(w * k + 0.5)), ch = std::max(200, (int)(h * k + 0.5));
    SetWindowPos(g_hwnd, nullptr, mi.rcWork.left + (ww - cw - bw) / 2, mi.rcWork.top + (wh - ch - bh) / 2, cw + bw, ch + bh,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

void give_size() {
    int ch = g_h * 2, cw = (int)(ch * g_shape + 0.5f), w = 0, h = 0;
    if (const char* env = std::getenv("SPB_WINDOW"))
        if (std::sscanf(env, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) return place(w, h);
    if (g_want_w > 0) return place(g_want_w, g_want_h);
    MONITORINFOEXW mi = monitor();
    int ww = mi.rcWork.right - mi.rcWork.left, wh = mi.rcWork.bottom - mi.rcWork.top;
    while ((cw > ww * 9 / 10 || ch > wh * 9 / 10) && cw > g_w) cw = cw * 3 / 4, ch = ch * 3 / 4;
    place(cw, ch);
}

LRESULT CALLBACK wndproc(HWND hwnd, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_SETCURSOR && LOWORD(l) == HTCLIENT) {
        int menu = g_menu_cursor;
        SetCursor((menu < 0 ? g_cursor.load() : menu != 0) ? LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW) : nullptr);
        return TRUE;
    }
    // Alt+Enter, and F11 as in Sega Rally 2 Native: the whole screen or the window
    if ((m == WM_SYSKEYDOWN && w == VK_RETURN) || ((m == WM_KEYDOWN || m == WM_SYSKEYDOWN) && w == VK_F11)) {
        if (!(l & 0x40000000)) window_toggle_fullscreen();      // (held down: once)
        return 0;
    }
    // Every frame covers all of it; before the first, black (as Sega Rally 2 Native's, not the
    // white or the desktop Windows would show while Vulkan starts)
    if (m == WM_ERASEBKGND) {
        RECT r;
        if (!g_drawn && GetClientRect(hwnd, &r)) FillRect((HDC)w, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
        return 1;
    }
    LRESULT r = 0;
    if (g_hwnd && g_menu_hook && g_menu_hook(m, w, l, &r)) return r;
    if (g_hwnd && g_hook && g_hook(m, w, l, &r)) return r;
    return DefWindowProcW(hwnd, m, w, l);
}

}  // namespace

HWND window_create(const wchar_t* title, WindowHook hook) {
    g_hook = hook;
    if (g_hwnd) {
        SetWindowTextW(g_hwnd, title);
        return g_hwnd;
    }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    // the screen's real pixels: scaled up by Windows the picture would be blurred
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc = {};
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));   // res/app.rc's, in the title bar and the taskbar
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"SpeedBustersNative";
    RegisterClassW(&wc);
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 640, 480,
                             nullptr, nullptr, inst, nullptr);
    return g_hwnd;
}

void window_menu_hook(WindowHook hook) { g_menu_hook = hook; }
HWND window_handle() { return g_hwnd; }
void window_drawn() { g_drawn = true; }

void window_show(bool show) {
    if (!g_hwnd) return;
    if (show && !g_sized) give_size();
    g_sized = g_sized || show;
    // SPB_HIDDEN=1 (the tests): the window is there and drawn, and never on the screen
    static const bool hidden = std::getenv("SPB_HIDDEN") != nullptr;
    if (hidden && show) return;
    ShowWindow(g_hwnd, !show ? SW_HIDE : window_keep_active() ? SW_SHOWNOACTIVATE : SW_SHOW);
}

void window_toggle_fullscreen() {
    DWORD style = (DWORD)GetWindowLongW(g_hwnd, GWL_STYLE);
    if (!g_fullscreen) {
        GetWindowPlacement(g_hwnd, &g_placement);
        MONITORINFOEXW mi = monitor();
        SetWindowLongW(g_hwnd, GWL_STYLE, (LONG)(style & ~WS_OVERLAPPEDWINDOW));
        SetWindowPos(g_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(g_hwnd, GWL_STYLE, (LONG)(style | WS_OVERLAPPEDWINDOW));
        SetWindowPlacement(g_hwnd, &g_placement);
        SetWindowPos(g_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    g_fullscreen = !g_fullscreen;
}
bool window_fullscreen() { return g_fullscreen; }

void window_shape(float aspect) { g_shape = aspect > 0 ? aspect : 4.0f / 3.0f; }

void window_mode(bool fullscreen, int w, int h) {
    g_want_w = w;
    g_want_h = h;
    if (!g_hwnd) return;
    if (!g_sized) give_size();                  // what Alt+Enter goes back to
    g_sized = true;
    if (fullscreen != g_fullscreen) window_toggle_fullscreen();
    if (fullscreen || w <= 0 || h <= 0) return;
    if (IsZoomed(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    give_size();
}

std::vector<std::pair<int, int>> window_modes() {
    // Sega Rally 2 Native's list (VkPresenter::display_modes): the sizes of the monitor of its usual
    // shapes (within 0.2 %) that fit on the desktop
    std::vector<std::pair<int, int>> modes;
    SIZE desktop = window_desktop();
    MONITORINFOEXW mi = monitor();
    DEVMODEW dm = {};
    dm.dmSize = sizeof dm;
    for (DWORD i = 0; EnumDisplaySettingsW(mi.szDevice, i, &dm); i++)
        if (dm.dmBitsPerPel >= 24 && dm.dmPelsWidth >= 640 && dm.dmPelsHeight >= 480 && dm.dmPelsWidth % 2 == 0 &&
            (LONG)dm.dmPelsWidth <= desktop.cx && (LONG)dm.dmPelsHeight <= desktop.cy &&
            usual_shape(dm.dmPelsWidth, dm.dmPelsHeight))
            modes.push_back({(int)dm.dmPelsWidth, (int)dm.dmPelsHeight});
    std::sort(modes.begin(), modes.end());
    modes.erase(std::unique(modes.begin(), modes.end()), modes.end());
    return modes;
}
SIZE window_desktop() {
    MONITORINFOEXW mi = monitor();
    return {mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top};
}

void window_picture(int w, int h) {
    if (w > 0 && h > 0) g_w = w, g_h = h;
}
SIZE window_picture() { return {g_w, g_h}; }

POINT window_mouse() {
    POINT p;
    if (window_in_front() && GetCursorPos(&p) && ScreenToClient(g_hwnd, &p)) return to_picture(p);
    return {g_mouse_x, g_mouse_y};
}

void window_set_mouse(POINT p) {
    g_mouse_x = std::clamp<LONG>(p.x, 0, g_w - 1);
    g_mouse_y = std::clamp<LONG>(p.y, 0, g_h - 1);
    if (!window_in_front()) return;
    RECT r = fitted();
    LONG w = g_w, h = g_h;
    // the middle of the picture's pixel, so that reading it back gives the same one
    POINT q = {r.left + (LONG)(((long long)g_mouse_x * 2 + 1) * (r.right - r.left) / (2 * w)),
               r.top + (LONG)(((long long)g_mouse_y * 2 + 1) * (r.bottom - r.top) / (2 * h))};
    if (ClientToScreen(g_hwnd, &q)) SetCursorPos(q.x, q.y);
}

LPARAM window_mouse_message(LPARAM l) {
    POINT p = to_picture({(short)LOWORD(l), (short)HIWORD(l)});
    return MAKELPARAM(p.x, p.y);
}

// WM_SETCURSOR only comes when the mouse moves: asked for again now
static void cursor_again() {
    POINT p;
    if (window_in_front() && GetCursorPos(&p)) SetCursorPos(p.x, p.y);
}
void window_show_cursor(bool show) {
    if (g_cursor.exchange(show) != show) cursor_again();
}
void window_menu_cursor(int show) {
    if (g_menu_cursor.exchange(show) != show) cursor_again();
}

bool window_keep_active() {
    static const bool keep = std::getenv("SPB_KEEP_ACTIVE") != nullptr;
    return keep;
}
bool window_active() { return window_keep_active() || window_in_front(); }
bool window_in_front() {
    static const bool hidden = std::getenv("SPB_HIDDEN") != nullptr;
    return g_hwnd && !hidden && GetForegroundWindow() == g_hwnd;
}

int window_refresh() {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(window_handle(), MONITOR_DEFAULTTOPRIMARY), &mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    return EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1 ? (int)dm.dmDisplayFrequency : 60;
}

double window_refresh_period() {
    DWM_TIMING_INFO ti{};
    ti.cbSize = sizeof(ti);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &ti)) && ti.qpcRefreshPeriod)
        return (double)ti.qpcRefreshPeriod / (double)f.QuadPart;
    return 1.0 / window_refresh();
}

}  // namespace spb
