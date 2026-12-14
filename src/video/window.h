// The game's window: a normal Win32 one, resizable, the picture in it scaled to
// fit with its shape kept (vk_present.c draws it there).
//
// The game never learns of it. It believes in a window exactly as big as its
// picture, at 0,0: the mouse is given to it in the picture's pixels, whatever
// the real window's size and place are.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <utility>
#include <vector>

namespace spb {

// What the window does with a message before Windows' own answer: true when
// it was for the game, with the answer in *result
using WindowHook = bool (*)(UINT message, WPARAM w, LPARAM l, LRESULT* result);

// Made hidden, on the calling thread (its messages arrive there): by our menu at launch, and
// the game's later is the same one, with its own title and hook. Null when it could not be
HWND window_create(const wchar_t* title, WindowHook hook);
// Our menu's, asked before the game's (menu_host.cpp)
void window_menu_hook(WindowHook hook);
HWND window_handle();               // null before
// Something was drawn in the window (by Vulkan): until then Windows' erasing paints it black
void window_drawn();
// The first time also gives it its size: about twice the picture's, as the screen allows
// (window_mode and SPB_WINDOW=WxH say otherwise)
void window_show(bool show);
// Alt+Enter: the whole monitor, without a frame, and back
void window_toggle_fullscreen();
bool window_fullscreen();
// OPTIONS > DISPLAY: the whole monitor or a window, with this inside (0: as it is), smaller
// where it does not fit
void window_mode(bool fullscreen, int w, int h);
// The shape the window is first given, width over height (ASPECT): 4:3 until told
void window_shape(float aspect);
// The monitor's modes of the usual shapes (4:3, 5:4, 16:10, 16:9, the 21:9 ones, 32:9), smallest first,
// and its size now
std::vector<std::pair<int, int>> window_modes();
SIZE window_desktop();
// The refresh rate of the monitor the window is on, Hz (60 when Windows does not say)
int window_refresh();
// How long a refresh is, seconds: as Windows' compositor (DWM) has it, as exact as it knows it
double window_refresh_period();

// The picture's size, which everything below is measured in. 640x480 until told
void window_picture(int w, int h);
SIZE window_picture();

// The mouse in the picture: where it is, kept inside, and moving it there. Moving does
// nothing while the window is not the one in front
POINT window_mouse();
void window_set_mouse(POINT p);
// A mouse message's place in the window's inside (its lparam), in the picture
LPARAM window_mouse_message(LPARAM l);
// Over the picture; the frame always has its own
void window_show_cursor(bool show);
// Our menu's own, while it is up: 1 shown, 0 hidden (a gamepad drives it), -1 the game's again
void window_menu_cursor(int show);

// True while the game should believe it is in front: it is, or SPB_KEEP_ACTIVE is set (test
// runs on a PC somebody is using; the game stops when its window is not in front)
bool window_active();
// The window is the one in front, with the user's mouse and keys (never with SPB_HIDDEN: a
// hidden test window can still be given the front, and must not read the real mouse)
bool window_in_front();
bool window_keep_active();

}  // namespace spb
