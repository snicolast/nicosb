// USER32's graphic options dialog, and what is left of it beside the window
// (winapi_window.cpp).
//
// The dialog is never on screen: its procedure is the game's own (0x46ad40),
// which fills the controls from SPB.ini when it opens and reads them back when
// OK is pressed, so ours are only what a control remembers, and we press OK.
// The options are the player's, as the original program left them or as
// save/SPB.ini has them.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_files.h"
#include "window.h"
#include "winapi.h"

namespace spb {
namespace {

constexpr uint32_t DESKTOP = 0x00010000, DIALOG = 0x00010010;
constexpr uint32_t CONTROL = 0x00020000;        // + the control's id (16 bits)

struct Control {
    std::string text;
    std::vector<std::string> items;             // a list's
    int selected = -1;
    int pos = 0, low = 0, high = 100;           // a slider's
    bool checked = false, enabled = true;
};
std::map<uint32_t, Control> g_controls;         // by id: there is one dialog, in one thread
bool g_open;
uint32_t g_result;
RECT g_dialog_rect;

Control& control(uint32_t dialog, uint32_t id) {
    if (!g_open || dialog != DIALOG) throw GuestStop(false, "a dialog's control where there is no dialog");
    return g_controls[id & 0xffff];
}

void DialogBoxParamA_(Ctx* c) {
    // (instance, template, parent, procedure, its argument)
    uint32_t proc = ARG(3), param = ARG(4);
    if (g_open) throw GuestStop(false, "a dialog inside a dialog");
    g_controls.clear();
    g_open = true;
    g_dialog_rect = {0, 0, 444, 328};
    guest_call(c, proc, {DIALOG, WM_INITDIALOG, CONTROL + IDOK, param});
    if (g_open) guest_call(c, proc, {DIALOG, WM_COMMAND, IDOK, CONTROL + IDOK});
    if (g_open) throw GuestStop(false, "the graphic options dialog did not close with OK");
    // what was chosen, for the log and the test
    for (auto& k : g_controls) {
        const Control& o = k.second;
        if (o.selected >= 0 && o.selected < (int)o.items.size())
            std::printf("graphic options: %s\n", o.items[(size_t)o.selected].c_str());
    }
    c->eax = g_result;
}
void EndDialog_(Ctx* c) {
    g_open = false;
    g_result = ARG(1);
    c->eax = 1;
}

void SendDlgItemMessageA_(Ctx* c) {
    // (dialog, control, message, wparam, lparam)
    Control& k = control(ARG(0), ARG(1));
    uint32_t w = ARG(3), l = ARG(4);
    c->eax = 0;
    switch (ARG(2)) {
    case CB_ADDSTRING:
        k.items.push_back(guest_str(l));
        c->eax = (uint32_t)k.items.size() - 1;
        break;
    case CB_SETCURSEL:
        k.selected = w < k.items.size() ? (int)w : -1;
        c->eax = (uint32_t)k.selected;
        break;
    case CB_GETCURSEL: c->eax = (uint32_t)k.selected; break;
    case WM_USER: c->eax = (uint32_t)k.pos; break;                      // TBM_GETPOS
    case WM_USER + 5: k.pos = std::clamp((int)l, k.low, k.high); break; // TBM_SETPOS
    case WM_USER + 7: k.low = (int)l; break;                            // TBM_SETRANGEMIN
    case WM_USER + 8: k.high = (int)l; break;                           // TBM_SETRANGEMAX
    default: throw GuestStop(false, "SendDlgItemMessageA: message " + std::to_string(ARG(2)) + " is not implemented");
    }
}
void CheckDlgButton_(Ctx* c) {
    control(ARG(0), ARG(1)).checked = ARG(2) != 0;
    c->eax = 1;
}
void IsDlgButtonChecked_(Ctx* c) { c->eax = control(ARG(0), ARG(1)).checked ? 1 : 0; }
void SetDlgItemTextA_(Ctx* c) {
    control(ARG(0), ARG(1)).text = guest_str(ARG(2));
    c->eax = 1;
}
void GetDlgItem_(Ctx* c) {
    control(ARG(0), ARG(1));
    c->eax = CONTROL + (ARG(1) & 0xffff);
}
void GetDlgCtrlID_(Ctx* c) { c->eax = ARG(0) >= CONTROL && ARG(0) < CONTROL + 0x10000 ? ARG(0) - CONTROL : 0; }
void EnableWindow_(Ctx* c) {
    Control& k = control(DIALOG, ARG(0) - CONTROL);
    c->eax = k.enabled ? 0 : 1;                 // whether it was disabled before
    k.enabled = ARG(1) != 0;
}
void SetWindowTextA_(Ctx* c) {
    if (ARG(0) >= CONTROL) control(DIALOG, ARG(0) - CONTROL).text = guest_str(ARG(1));
    c->eax = 1;
}

void GetDesktopWindow_(Ctx* c) { c->eax = DESKTOP; }
void GetWindowRect_(Ctx* c) {
    SIZE s = window_picture();              // the screen's and the game's window's
    *ptr<RECT>(ARG(1)) = ARG(0) == DIALOG ? g_dialog_rect : RECT{0, 0, s.cx, s.cy};
    c->eax = 1;
}
void MoveWindow_(Ctx* c) {
    // (window, x, y, width, height, repaint)
    if (ARG(0) == DIALOG) g_dialog_rect = {(LONG)ARG(1), (LONG)ARG(2), (LONG)(ARG(1) + ARG(3)), (LONG)(ARG(2) + ARG(4))};
    c->eax = 1;
}
void SetWindowPos_(Ctx* c) {
    // (window, after, x, y, width, height, flags): the dialog's centring. The renderer also
    // gives the game's window its picture's size (0x10008a10): it always has it
    c->eax = 1;
    if (ARG(0) != DIALOG) return;
    LONG w = g_dialog_rect.right - g_dialog_rect.left, h = g_dialog_rect.bottom - g_dialog_rect.top;
    uint32_t flags = ARG(6);
    if (!(flags & SWP_NOSIZE)) w = (LONG)ARG(4), h = (LONG)ARG(5);
    if (!(flags & SWP_NOMOVE)) g_dialog_rect.left = (LONG)ARG(2), g_dialog_rect.top = (LONG)ARG(3);
    g_dialog_rect.right = g_dialog_rect.left + w;
    g_dialog_rect.bottom = g_dialog_rect.top + h;
}

void RegisterWindowMessageA_(Ctx* c) {
    c->eax = RegisterWindowMessageW(from_1252(guest_str(ARG(0))).c_str());
}

// The GOG exe's layout check at 0x455f30 asks about scan code 0x10 on both
// startup threads. Its AZERTY branch leads to "cpa\dll*SND_CPA.INI" (#16).
// Give just that probe the US key name. Menus still get the player's key
// names and DirectInput still reads the original scan codes.
constexpr wchar_t layout_key(uint32_t return_address, uint32_t key, wchar_t name) {
    return return_address == 0x00455f49 && key == 0x00100001 && name == L'A' ? L'Q' : name;
}
static_assert(layout_key(0x00455f49, 0x00100001, L'A') == L'Q');
static_assert(layout_key(0x00455f49, 0x00100001, L'Q') == L'Q');
static_assert(layout_key(0x00455f49, 0x00150001, L'Z') == L'Z');
static_assert(layout_key(0x10001000, 0x00100001, L'A') == L'A');

void GetKeyNameTextA_(Ctx* c) {
    wchar_t w[64];
    const uint32_t key = ARG(0);
    int n = GetKeyNameTextW((LONG)key, w, 64);
    if (n == 1) w[0] = layout_key(c->eip, key, w[0]);
    std::string s = to_1252(std::wstring(w, (size_t)std::max(n, 0)));
    uint32_t size = ARG(2);
    c->eax = 0;
    if (!size) return;
    if (s.size() > size - 1) s.resize(size - 1);
    std::memcpy(ptr(ARG(1)), s.c_str(), s.size() + 1);
    c->eax = (uint32_t)s.size();
}

void MessageBoxA_(Ctx* c) {
    // Each is an error the game cannot go past (it ends itself after it)
    throw GuestStop(false, "the game says: " + guest_str(ARG(2)) + ": " + guest_str(ARG(1)));
}
void MessageBoxW_(Ctx* c) {
    throw GuestStop(false, "the game says: " + to_1252(ptr<wchar_t>(ARG(2))) + ": " + to_1252(ptr<wchar_t>(ARG(1))));
}

const ApiDef USER32[] = {
    {"USER32", "DialogBoxParamA", 5, DialogBoxParamA_},
    {"USER32", "EndDialog", 2, EndDialog_},
    {"USER32", "SendDlgItemMessageA", 5, SendDlgItemMessageA_},
    {"USER32", "CheckDlgButton", 3, CheckDlgButton_},
    {"USER32", "IsDlgButtonChecked", 2, IsDlgButtonChecked_},
    {"USER32", "SetDlgItemTextA", 3, SetDlgItemTextA_},
    {"USER32", "GetDlgItem", 2, GetDlgItem_},
    {"USER32", "GetDlgCtrlID", 1, GetDlgCtrlID_},
    {"USER32", "EnableWindow", 2, EnableWindow_},
    {"USER32", "SetWindowTextA", 2, SetWindowTextA_},
    {"USER32", "GetDesktopWindow", 0, GetDesktopWindow_},
    {"USER32", "GetWindowRect", 2, GetWindowRect_},
    {"USER32", "MoveWindow", 6, MoveWindow_},
    {"USER32", "SetWindowPos", 7, SetWindowPos_},
    {"USER32", "RegisterWindowMessageA", 1, RegisterWindowMessageA_},
    {"USER32", "GetKeyNameTextA", 3, GetKeyNameTextA_},
    {"USER32", "MessageBoxA", 4, MessageBoxA_},
    {"USER32", "MessageBoxW", 4, MessageBoxW_},
};

}  // namespace

void winapi_user32_register() { api_register(USER32, (int)(sizeof USER32 / sizeof USER32[0])); }

}  // namespace spb
