// USER32's window and messages, over the real one (src/video/window.h).
//
// The game makes one window (class "Fenetre Speed Busters", 0x482d40) and keeps
// its messages in its first thread (the loop at 0x483290); the engine, in
// another, sends it a few. It sees a window exactly as big as its picture, at
// 0,0 of a screen of that size, so nothing it does with places and sizes
// reaches the real one. Messages come through the real queue: each one the game
// takes is kept as it was, and dispatching it goes through the real window
// procedure (on_message here), which hands the game's own (0x483860) what that
// one has an answer for, and nothing else.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_files.h"
#include "menu_host.h"
#include "window.h"
#include "winapi.h"

namespace spb {
namespace {

constexpr uint32_t GAME_WINDOW = GUEST_WINDOW;
constexpr uint32_t GUEST_MSG = 28;                  // MSG in 32 bits

struct {
    std::string name;
    uint32_t proc;
} g_class;
std::atomic<bool> g_made;
std::atomic<int> g_cursor_count;

// The keys and buttons as the window's messages have them, by VK_ and by DIK_ code
std::atomic<bool> g_down[256], g_dik[256];

LPARAM key_message(WPARAM w, LPARAM l, bool down) {
    if (w < 256) g_down[w] = down;
    // DirectInput's codes are the keyboard's, the second set from 80 on; these two the other way round
    unsigned code = (unsigned)(l >> 16) & 0x1ff;
    if (code == 0x45 || code == 0x145) code ^= 0x100;
    g_dik[(code & 0x7f) | (code >> 1 & 0x80)] = down;
    return l;
}

// A key of window_press that the menus have their own way for (menu_key), or else a key as any
constexpr UINT PAD_KEY = WM_APP + 1;
constexpr UINT POINT_AT = WM_APP + 3;               // window_point (+ 2: menu_host.cpp's)

// What the real window got, for the game's procedure
bool on_message(UINT m, WPARAM w, LPARAM l, LRESULT* result) {
    if (!g_made) return false;
    if (m == PAD_KEY) {
        *result = 0;
        if (menus_up() && !car_driven()) {
            menus_do([w, l] {
                if (!menu_key((int)w)) PostMessageW(window_handle(), WM_KEYDOWN, w, l);
                return true;
            });
            return true;
        }
        m = WM_KEYDOWN;
    }
    switch (m) {
    case POINT_AT: m = WM_MOUSEMOVE; break;         // (already the picture's)
    case WM_KEYDOWN: case WM_SYSKEYDOWN: l = key_message(w, l, true); break;
    case WM_KEYUP: case WM_SYSKEYUP: l = key_message(w, l, false); break;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: g_down[VK_LBUTTON] = true; l = window_mouse_message(l); break;
    case WM_LBUTTONUP: g_down[VK_LBUTTON] = false; l = window_mouse_message(l); break;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: g_down[VK_RBUTTON] = true; l = window_mouse_message(l); break;
    case WM_RBUTTONUP: g_down[VK_RBUTTON] = false; l = window_mouse_message(l); break;
    case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP: case WM_MOUSEMOVE: l = window_mouse_message(l); break;
    case WM_CHAR: {                                 // the window is Unicode's, the game is not
        std::string s = to_1252(std::wstring(1, (wchar_t)w));
        if (s.empty()) return true;
        w = (uint8_t)s[0];
        break;
    }
    case WM_KILLFOCUS:
        for (int i = 0; i < 256; i++) g_down[i] = g_dik[i] = false;     // who lets go of them is not told to us
        if (window_keep_active()) return false;
        break;
    case WM_ACTIVATE:
        if (window_keep_active()) return false;
        break;
    case WM_SYSCOMMAND:
        // The game refuses most of these itself (0x4836d0), as a full-screen one must; a real
        // window's work as any other's. But Alt alone does not stop it in an empty menu, and
        // the screen saver (which would minimise it, there) does not come while it is in front
        switch (w & 0xfff0) {
        case SC_KEYMENU: case SC_SCREENSAVE: case SC_MONITORPOWER: *result = 0; return true;
        }
        return false;
    case WM_SETFOCUS: case WM_CLOSE: case WM_TIMER: case WM_COMMAND: case WM_DESTROY: break;
    default:
        if (m < WM_USER || (m >= 0x8000 && m < 0xc000)) return false;
        break;                                      // its own (WM_USER + 0x38 to 0x3e) and the registered ones
    }
    *result = (LRESULT)(int32_t)guest_callback(g_class.proc, {GAME_WINDOW, m, (uint32_t)w, (uint32_t)l});
    return true;
}

HWND real_window(uint32_t h) { return g_made && h == GAME_WINDOW ? window_handle() : nullptr; }

// ---- making it ----------------------------------------------------------------------
void LoadIconA_(Ctx* c) { c->eax = 0x00030010; }        // (nothing of ours looks at either)
void LoadCursorA_(Ctx* c) { c->eax = 0x00030020; }
void GetStockObject_(Ctx* c) { c->eax = 0x00030030 + ARG(0); }
void CreatePopupMenu_(Ctx* c) { c->eax = 0x00030100; }

void RegisterClassA_(Ctx* c) {
    // WNDCLASS: style, procedure, ..., the class's name in the last of its 10 words
    g_class = {guest_str(RD32(ARG(0) + 36)), RD32(ARG(0) + 4)};
    c->eax = 1;
}
void CreateWindowExA_(Ctx* c) {
    // (ex style, class, title, style, x, y, width, height, parent, menu, instance, param)
    std::string name = guest_str(ARG(1));
    if (g_made || name != g_class.name) throw GuestStop(false, "a window of class " + name + " is not implemented");
    if (!window_create(from_1252(guest_str(ARG(2))).c_str(), on_message)) throw GuestStop(false, "could not make the window");
    g_made = true;
    c->eax = GAME_WINDOW;
}
void ShowWindow_(Ctx* c) {
    // Only the first time: later ones are the game minimising itself, or coming back
    static bool shown;
    if (real_window(ARG(0)) && !shown) {
        shown = true;
        // told that it is in front when nothing else will: in test runs, or when our menu
        // had the same window there already
        bool told = window_keep_active() || window_in_front();
        window_show(true);
        if (told) {
            guest_callback(g_class.proc, {GAME_WINDOW, WM_ACTIVATE, WA_ACTIVE, 0});
            guest_callback(g_class.proc, {GAME_WINDOW, WM_SETFOCUS, 0, 0});
        }
    }
    c->eax = 0;
}
void UpdateWindow_(Ctx* c) { c->eax = 1; }
void DestroyWindow_(Ctx* c) {
    // Hidden, and the game told; the real one lasts as long as the program, since the engine's
    // thread may be drawing in it
    c->eax = 0;
    if (!real_window(ARG(0))) return;
    window_show(false);
    guest_callback(g_class.proc, {GAME_WINDOW, WM_DESTROY, 0, 0});
    c->eax = 1;
}
void IsIconic_(Ctx* c) { c->eax = 0; }

// ---- messages -------------------------------------------------------------------------
// The last message each thread took, as it came
thread_local MSG t_message;

// The next one for the game, those of any other window of the process dealt with
bool next_message(MSG* m, uint32_t window, uint32_t first, uint32_t last, UINT how) {
    HWND only = real_window(window);
    for (;;) {
        menu_poll();
        if (!PeekMessageW(m, only, first, last, how)) return false;
        if (!m->hwnd || m->hwnd == window_handle()) return true;
        MSG other;                                  // (an input method's, say)
        if (how & PM_REMOVE) other = *m;
        else if (!PeekMessageW(&other, m->hwnd, m->message, m->message, PM_REMOVE)) return false;
        TranslateMessage(&other);
        DispatchMessageW(&other);
    }
}

void put_message(uint32_t at, const MSG& m) {
    t_message = m;
    LPARAM l = m.message >= WM_MOUSEFIRST && m.message <= WM_MBUTTONDBLCLK ? window_mouse_message(m.lParam) : m.lParam;
    POINT p = window_mouse();
    WR32(at, m.hwnd ? GAME_WINDOW : 0);
    WR32(at + 4, m.message);
    WR32(at + 8, (uint32_t)m.wParam);
    WR32(at + 12, (uint32_t)l);
    WR32(at + 16, m.time);
    WR32(at + 20, (uint32_t)p.x);
    WR32(at + 24, (uint32_t)p.y);
}

void PeekMessageA_(Ctx* c) {
    // (message, window, first, last, whether to remove it)
    MSG m;
    c->eax = next_message(&m, ARG(1), ARG(2), ARG(3), ARG(4)) ? 1 : 0;
    guest_check_stop();                     // a window procedure may have ended the run
    if (c->eax) put_message(ARG(0), m);
}
void GetMessageA_(Ctx* c) {
    MSG m;
    while (!next_message(&m, ARG(1), ARG(2), ARG(3), PM_REMOVE)) guest_wait(nullptr, 0, INFINITE, QS_ALLINPUT);
    guest_check_stop();
    put_message(ARG(0), m);
    c->eax = m.message != WM_QUIT;
}
void WaitMessage_(Ctx* c) {
    guest_wait(nullptr, 0, INFINITE, QS_ALLINPUT);
    c->eax = 1;
}
void MsgWaitForMultipleObjects_(Ctx* c) {
    // (count, handles, all of them, time, which messages)
    HANDLE h[60];
    uint32_t n = ARG(0);
    if (n > 60 || (ARG(2) && n > 1)) throw GuestStop(false, "MsgWaitForMultipleObjects: not like this");
    for (uint32_t i = 0; i < n; i++) {
        HostObject* o = handle_get(RD32(ARG(1) + 4 * i));
        if (!o || !o->h) {
            set_error(c, ERROR_INVALID_HANDLE);
            c->eax = WAIT_FAILED;
            return;
        }
        h[i] = o->h;
    }
    c->eax = guest_wait(h, n, ARG(3), ARG(4));
}

// The message in the guest's memory is the one this thread took last
bool same_message(uint32_t at) { return RD32(at) && t_message.hwnd && RD32(at + 4) == t_message.message; }

void TranslateMessage_(Ctx* c) { c->eax = same_message(ARG(0)) && TranslateMessage(&t_message) ? 1 : 0; }
void TranslateAcceleratorA_(Ctx* c) { c->eax = 0; }         // the game has no table of them (0x7880e0 stays 0)
void DispatchMessageA_(Ctx* c) {
    uint32_t at = ARG(0);
    c->eax = 0;
    if (same_message(at)) {
        c->eax = (uint32_t)DispatchMessageW(&t_message);
        menu_poll();
    }
    else if (RD32(at) == GAME_WINDOW)
        c->eax = guest_call(c, g_class.proc, {GAME_WINDOW, RD32(at + 4), RD32(at + 8), RD32(at + 12)});
    guest_check_stop();
}
void PostQuitMessage_(Ctx* c) { PostQuitMessage((int)ARG(0)); }
void PostMessageA_(Ctx* c) {
    HWND h = real_window(ARG(0));
    c->eax = h && PostMessageW(h, ARG(1), ARG(2), (LPARAM)ARG(3)) ? 1 : 0;
}
void PostThreadMessageA_(Ctx* c) {
    // (how WAVx2BVR.dll ends its own thread, 0x1000e884)
    uint32_t id = guest_thread_host_id(ARG(0));
    c->eax = id && PostThreadMessageW(id, ARG(1), ARG(2), (LPARAM)ARG(3)) ? 1 : 0;
    if (!c->eax) set_error(c, id ? GetLastError() : ERROR_INVALID_THREAD_ID);
}
void SendMessageA_(Ctx* c) {
    // Through the real window, so that it waits for the window's thread when it comes from
    // another. WM_DESTROY is how the game ends after an error; its sizes are not the real one's
    HWND h = real_window(ARG(0));
    uint32_t m = ARG(1);
    c->eax = 0;
    if (h && m != WM_SYSCOMMAND) {
        DWORD_PTR r = 0;
        int tries = 0;
        // (the window's thread may be gone already when the run is being stopped)
        while (!SendMessageTimeoutW(h, m, ARG(2), (LPARAM)ARG(3), SMTO_NORMAL, 200, &r)) {
            if (GetLastError() != ERROR_TIMEOUT) break;
            guest_check_stop();
            if (++tries < 50) continue;     // (our menu may be opening, or the window being moved)
            throw GuestStop(false, "the game's window did not answer message " + std::to_string(m));
        }
        c->eax = (uint32_t)r;
    }
    guest_check_stop();
}
void SendMessageCallbackA_(Ctx* c) {
    // (window, message, wparam, lparam, callback, data): sent without waiting for the answer. The
    // engine's thread ends with it (0x482c80: WM_CLOSE, no callback), after the game's own EXIT
    if (ARG(4)) throw GuestStop(false, "SendMessageCallbackA with a callback is not implemented");
    HWND h = real_window(ARG(0));
    c->eax = h && PostMessageW(h, ARG(1), ARG(2), (LPARAM)ARG(3)) ? 1 : 0;
}
void DefWindowProcA_(Ctx* c) {
    // Only for what the game's procedure had no answer to
    uint32_t m = ARG(1);
    c->eax = 0;
    if (m == WM_SYSKEYDOWN || m == WM_SYSKEYUP || m == WM_KEYUP)        // Alt+F4, F10
        c->eax = (uint32_t)DefWindowProcW(window_handle(), m, ARG(2), (LPARAM)ARG(3));
}

void SetTimer_(Ctx* c) {
    // (window, id, time, procedure)
    HWND h = real_window(ARG(0));
    if (!h || ARG(3)) throw GuestStop(false, "SetTimer without the game's window, or with a procedure, is not implemented");
    c->eax = (uint32_t)SetTimer(h, ARG(1), ARG(2), nullptr);
}
void KillTimer_(Ctx* c) {
    HWND h = real_window(ARG(0));
    c->eax = h && KillTimer(h, ARG(1)) ? 1 : 0;
}

// ---- places and sizes ---------------------------------------------------------------------
void GetClientRect_(Ctx* c) {
    SIZE s = window_picture();
    *ptr<RECT>(ARG(1)) = {0, 0, s.cx, s.cy};
    c->eax = 1;
}
void AdjustWindowRectEx_(Ctx* c) { c->eax = 1; }            // no frame
void same_point(Ctx* c) { c->eax = 1; }                     // the window is at 0,0

void SetRect_(Ctx* c) {
    *ptr<RECT>(ARG(0)) = {(LONG)ARG(1), (LONG)ARG(2), (LONG)ARG(3), (LONG)ARG(4)};
    c->eax = 1;
}
void PtInRect_(Ctx* c) { c->eax = PtInRect(ptr<RECT>(ARG(0)), {(LONG)ARG(1), (LONG)ARG(2)}) ? 1 : 0; }
void IntersectRect_(Ctx* c) { c->eax = IntersectRect(ptr<RECT>(ARG(0)), ptr<RECT>(ARG(1)), ptr<RECT>(ARG(2))) ? 1 : 0; }

// ---- the mouse and the keys -------------------------------------------------------------------
void GetCursorPos_(Ctx* c) {
    *ptr<POINT>(ARG(0)) = window_mouse();
    c->eax = 1;
}
void SetCursorPos_(Ctx* c) {
    window_set_mouse({(LONG)ARG(0), (LONG)ARG(1)});
    c->eax = 1;
}
void ShowCursor_(Ctx* c) {
    int n = ARG(0) ? ++g_cursor_count : --g_cursor_count;
    window_show_cursor(n >= 0);
    c->eax = (uint32_t)n;
}
void ClipCursor_(Ctx* c) { c->eax = 1; }                    // the game asks for its whole screen; the mouse stays free
void GetAsyncKeyState_(Ctx* c) {
    uint32_t k = ARG(0) & 0xff;
    HWND h = window_handle();
    if (h && window_in_front()) c->eax = (uint16_t)GetAsyncKeyState((int)k);
    else c->eax = window_keep_active() && g_down[k] ? 0x8000 : 0;
}

const ApiDef WINDOW[] = {
    {"USER32", "LoadIconA", 2, LoadIconA_},
    {"USER32", "LoadCursorA", 2, LoadCursorA_},
    {"GDI32", "GetStockObject", 1, GetStockObject_},
    {"USER32", "CreatePopupMenu", 0, CreatePopupMenu_},
    {"USER32", "RegisterClassA", 1, RegisterClassA_},
    {"USER32", "CreateWindowExA", 12, CreateWindowExA_},
    {"USER32", "ShowWindow", 2, ShowWindow_},
    {"USER32", "UpdateWindow", 1, UpdateWindow_},
    {"USER32", "DestroyWindow", 1, DestroyWindow_},
    {"USER32", "IsIconic", 1, IsIconic_},
    {"USER32", "PeekMessageA", 5, PeekMessageA_},
    {"USER32", "GetMessageA", 4, GetMessageA_},
    {"USER32", "WaitMessage", 0, WaitMessage_},
    {"USER32", "MsgWaitForMultipleObjects", 5, MsgWaitForMultipleObjects_},
    {"USER32", "TranslateMessage", 1, TranslateMessage_},
    {"USER32", "TranslateAcceleratorA", 3, TranslateAcceleratorA_},
    {"USER32", "DispatchMessageA", 1, DispatchMessageA_},
    {"USER32", "PostQuitMessage", 1, PostQuitMessage_},
    {"USER32", "PostMessageA", 4, PostMessageA_},
    {"USER32", "PostThreadMessageA", 4, PostThreadMessageA_},
    {"USER32", "SendMessageA", 4, SendMessageA_},
    {"USER32", "SendMessageCallbackA", 6, SendMessageCallbackA_},
    {"USER32", "DefWindowProcA", 4, DefWindowProcA_},
    {"USER32", "SetTimer", 4, SetTimer_},
    {"USER32", "KillTimer", 2, KillTimer_},
    {"USER32", "GetClientRect", 2, GetClientRect_},
    {"USER32", "AdjustWindowRectEx", 4, AdjustWindowRectEx_},
    {"USER32", "ClientToScreen", 2, same_point},
    {"USER32", "ScreenToClient", 2, same_point},
    {"USER32", "SetRect", 5, SetRect_},
    {"USER32", "PtInRect", 3, PtInRect_},
    {"USER32", "IntersectRect", 3, IntersectRect_},
    {"USER32", "GetCursorPos", 1, GetCursorPos_},
    {"USER32", "SetCursorPos", 2, SetCursorPos_},
    {"USER32", "ShowCursor", 1, ShowCursor_},
    {"USER32", "ClipCursor", 1, ClipCursor_},
    {"USER32", "GetAsyncKeyState", 1, GetAsyncKeyState_},
};

}  // namespace

bool window_key(uint8_t dik) { return g_dik[dik]; }
bool window_button(int vk) { return g_down[vk & 0xff]; }
void window_press(int vk, bool down) {
    if (!g_made) return;
    LPARAM l = 1 | (LPARAM)MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC) << 16;
    bool arrow = vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT;
    if (arrow) l |= 0x1000000;
    UINT pressed = arrow || vk == VK_RETURN || vk == VK_ESCAPE ? PAD_KEY : WM_KEYDOWN;
    PostMessageW(window_handle(), down ? pressed : WM_KEYUP, (WPARAM)vk, down ? l : l | (LPARAM)0xc0000000);
}
void window_release_keys() {
    for (int i = 0; i < 256; i++) {
        g_dik[i] = false;
        if (!g_down[i].exchange(false) || i <= VK_XBUTTON2) continue;
        LPARAM l = (LPARAM)(0xc0000001 | MapVirtualKeyW((UINT)i, MAPVK_VK_TO_VSC) << 16);
        guest_callback(g_class.proc, {GAME_WINDOW, WM_KEYUP, (uint32_t)i, (uint32_t)l});
    }
}
void window_point(int x, int y) {
    window_set_mouse({x, y});
    PostMessageW(window_handle(), POINT_AT, 0, MAKELPARAM(x, y));
}

void winapi_window_register() { api_register(WINDOW, (int)(sizeof WINDOW / sizeof WINDOW[0])); }

}  // namespace spb
