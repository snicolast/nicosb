// Our implementations of the Windows functions the game imports
// (docs/api_inventory.md says which it calls, and how often).
//
// Each is a function over the guest's Ctx. When it runs, c->esp points at its
// first argument, as if the return address had been popped: ARG(0) is the
// first argument. It leaves its result in c->eax; the dispatcher removes the
// arguments (stdcall) by the count the table gives.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "guest.h"

namespace spb {

using ApiFn = void (*)(Ctx* c);
struct ApiDef {
    const char* dll;    // upper case, without ".DLL"
    const char* name;
    int nargs;          // stack words the function removes (stdcall); 0 for cdecl;
                        // API_DATA: not a function but a variable of the DLL, 4 bytes of zeroes
    ApiFn fn;
};

constexpr int API_DATA = -1;

// Adds functions to the table the loader binds imports against
void api_register(const ApiDef* defs, int n);
// The implementation of DLL!name, or null
const ApiDef* api_find(const std::string& dll, const std::string& name);
// True when the table has anything of that DLL (it is one of Windows' that we stand for)
bool api_has_dll(const std::string& dll);

// The address the guest calls to run DLL!name, whether we implement it or not
// (then the call stops the run and names it)
uint32_t api_thunk(const std::string& dll, const std::string& name);
// The same for a function of ours with no name in any DLL: COM methods, callbacks
uint32_t host_thunk(const char* what, int nargs, ApiFn fn);

// Each file of implementations adds its own (called by guest_init: a static
// initialiser in a library's object file would be dropped by the linker)
void winapi_kernel32_register();
void winapi_files_register();
void winapi_threads_register();
void winapi_user32_register();
void winapi_window_register();
void winapi_misc_register();
void winapi_msvcrt_register();
void winapi_ddraw_register();
void winapi_dinput_register();
void winapi_dsound_register();

#define ARG(n) RD32(c->esp + 4u * (n))

// A guest pointer as ours (null stays null)
template <class T = void>
T* ptr(uint32_t a) { return a ? (T*)(g_guest + a) : nullptr; }

// What GetLastError returns: each thread's own, in its TEB where Windows NT keeps it
inline uint32_t last_error(const Ctx* c) { return RD32(c->fs_base + 0x34); }
inline void set_error(const Ctx* c, uint32_t e) { WR32(c->fs_base + 0x34, e); }

// The game's window, as the game knows it (winapi_window.cpp)
constexpr uint32_t GUEST_WINDOW = 0x00010020;
// A key by its DIK_ code, and a button of the mouse by its VK_ one, as the window's messages have them
bool window_key(uint8_t dik);
bool window_button(int vk);
// A key for the game alone, as if its window had got it (the gamepads' for the menus)
void window_press(int vk, bool down);
// The game is told that every key it knows as down is not any more: our menu takes the keyboard
void window_release_keys();
// What is to be done in the game's menus (winapi_menu.cpp). They are the engine's thread's: the window's
// only leaves there the keys and the mouse (0x418320, 0x418400), so what is ours waits until that one has
// shown a picture, too. In order; one that is not done yet (false) is tried again after the next
void menus_do(std::function<bool()> work);
void menus_work();                      // the engine's thread, between two pictures
bool menus_up();                        // they have a page that can be used (any thread)
// An arrow, Enter or Esc from a pad. False when it is to be a key as any other. Within menus_do, as
// all of the following but the two that only look at the page, and game_saved
bool menu_key(int vk);
// The game's main page, which our main menu takes the place of
bool game_main_page();                  // it is the page up, with nothing asked over it
bool game_main_ready();                 // ... and can be used
void game_main_go();                    // to it, from another page
enum class GameMode { Arcade, Championship, Load };
bool game_mode(GameMode mode, const std::string& saved);    // its button pressed; saved: the championship to load
std::vector<std::string> game_saved();  // those there are, the latest first (files_init is enough for it)
// What the game's own options keep: the player's name, manual gears, miles; the volumes, 0 to 255
struct GameSettings {
    std::string name;
    bool manual, miles;
    int music, effects, engine;
};
void game_settings(const GameSettings& s);
// 1 MANUAL, 0 AUTOMATIC as game_settings last had it; -1 when it never ran (1998 ORIGINAL)
int game_manual_told();
// DEBUG's TRACKS ALL: in ARCADE every track (and what else the player's progress keeps locked, but
// the cars) can be chosen; the progress itself is not changed (winapi_menu.cpp, any thread)
void game_all_tracks(bool on);
// menu.dll's progress (0x10012780) as the game asked it: what it is to answer instead (guest_modules.cpp)
uint32_t game_progress(uint32_t menu, uint32_t progress);
// The mouse moved to this point of the game's picture, for the game alone
void window_point(int x, int y);
// The player is driving: not in a menu, nor in the pause (winapi_dinput.cpp)
bool car_driven();
// A race is on: also after GAME OVER, when the car is not driven any more, and with any of the
// race's own menus (its pause) over it (winapi_dinput.cpp)
bool race_on();
bool race_menu_up();                    // ... that menu is up
uint32_t players_car(), players_gearbox();      // where the game has them, 0 none (winapi_dinput.cpp)

// ---- handles (winapi_threads.cpp) ----
// A host handle or an object of ours behind a number the guest holds
struct HostObject {
    enum Kind { FILE_, FIND, EVENT, THREAD, MUTEX, SEMAPHORE } kind;
    void* h = nullptr;                              // the host's HANDLE, closed with it
    virtual ~HostObject();
    HostObject(Kind k, void* handle) : kind(k), h(handle) {}
};
uint32_t handle_new(HostObject* o);                 // takes it
HostObject* handle_get(uint32_t h);                 // null for anything else
HostObject* handle_get(uint32_t h, HostObject::Kind kind);
bool handle_close(uint32_t h);

// A module's addresses are about to go: no timer's callback in them runs any more
void timers_forget(uint32_t from, uint32_t to);

}  // namespace spb
