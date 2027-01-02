// The 1999 program's address space inside ours, and the calls out of its
// translated code (docs/phase5_plan.md, milestone 2).
//
// The guest's 32-bit addresses are offsets into one reserved 4 GB region
// (g_guest, SPB_GUEST_BASE in src/recomp/x86_rt.h). SpeedBusters.exe's image
// is loaded into it at its own base, and the DLLs it asks for beside it; every
// import slot is given an address in a range nothing else uses, and a call to
// one of those runs our own implementation of that Windows function
// (winapi.h). A call to anything that is neither a translated function nor an
// import stops the guest with the address: there is no native guest code in
// this program.
//
// Each of the game's threads is one of ours with its own registers (Ctx),
// stack and TEB in the guest's memory.
#pragma once
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" {
#include "x86_rt.h"
}

struct _EXCEPTION_POINTERS;     // <windows.h>'s EXCEPTION_POINTERS

namespace spb {

// Why the guest stopped: reached the address asked for (ok), or an import
// we do not implement yet, a call to nowhere, a fault
struct GuestStop : std::runtime_error {
    bool ok;
    GuestStop(bool ok_, const std::string& what) : std::runtime_error(what), ok(ok_) {}
};

// Reserves the region, the first thread's stack and TEB. False with why.
bool guest_init(std::string* err);

// SpeedBusters.exe from the install (game_files.h) at its address, its imports
// bound to our thunks. Returns the entry point, 0 with why.
uint32_t guest_load_exe(std::string* err);

// Runs the translated function at `entry` on the first thread until it
// returns, the game ends or any of its threads stops the run, or until
// something calls `stop_at` (0: never). Returns why it stopped; ok is true for
// a return, for stop_at and for the game ending by itself.
GuestStop guest_run(uint32_t entry, uint32_t stop_at);

// ---- threads ----
// A thread of the game: its handle for the host (void*: a HANDLE) and its id,
// null when there is no room. It starts at the translated (or host) function
// `start` with `param` as its argument
void* guest_thread(uint32_t start, uint32_t param, uint32_t stack_size, bool suspended, uint32_t* id);
uint32_t guest_thread_id();
// The host's id of the running thread with that id of the game's, 0 when there is none
uint32_t guest_thread_host_id(uint32_t id);                 // the calling one's: 1 for the first
// Ends every thread of the game at its next call out of the translated code
void guest_stop(bool ok, const std::string& what);
// Signalled once the game is being stopped (a HANDLE)
void* guest_stop_event();
// A crash in a sentence, for the log: a guest address the game's code could not
// reach, or the module and offset of ours (or a driver's) that faulted
void guest_describe_fault(_EXCEPTION_POINTERS* ep, char* out, size_t cap);
// Throws when the game is being stopped or another of its threads ended this
// one (TerminateThread); waits while one has it suspended. Every call out of
// the translated code does it
void guest_check_stop();
// The game stands still while our menu is up: its threads wait at their next call out of the
// translated code, all but the first, which is the window's and shows the menu; and its clock
// (guest_ticks, QueryPerformanceCounter's without the time it was frozen) stops
void guest_freeze(bool on);
bool guest_frozen();
int64_t guest_ticks();
// Our own waits for the game: WaitForMultipleObjects (any of up to 60 HANDLEs) that
// the end of the run, or of this thread, interrupts with guest_check_stop's throw.
// With `messages` (QS_*) also for one of those in the thread's queue: then it returns n
uint32_t guest_wait(void* const* handles, uint32_t n, uint32_t ms, uint32_t messages = 0);
// SuspendThread, ResumeThread and TerminateThread, by a thread's handle. They
// act at its next call out of the translated code: stopped anywhere, ours could
// be left holding a lock of the host's. What Windows' return; -1 for no such thread
int guest_thread_suspend(void* thread);
int guest_thread_resume(void* thread);
bool guest_thread_terminate(void* thread, uint32_t code);
// What ExitThread throws, up to where the thread began
struct GuestThreadExit { uint32_t code; };

// ---- calls into the guest ----
// Calls a function of the guest from ours (a callback, a window or dialog
// procedure, a DllMain) with these arguments, on c's stack. What it returned
uint32_t guest_call(Ctx* c, uint32_t fn, std::initializer_list<uint32_t> args);
// The same from a callback of the host's Windows (a window procedure), through
// which nothing may be thrown: whatever ends the run ends it at the thread's
// next guest_check_stop. On the calling thread's own stack; 0 when it has none
uint32_t guest_callback(uint32_t fn, std::initializer_list<uint32_t> args);

// ---- the picture (winapi_d3d.cpp) ----
// The run ends well once the game shows a picture with a page of its own (the main
// menu's is its first), and badly if what it shows stays black: for the tests
void d3d_test_picture();
// The game's own 16:9 (SPB.ini's USE_16x9): 1 on, 0 off, -1 as its SPB.ini says (1998 ORIGINAL).
// From the next frame; whichever it is, a frame drawn so is shown 16:9
void d3d_wide(int on);
// How wide it may be (ASPECT: width over height; a narrower window's shape, down to 16:9), and
// the HUD in a 4:3 picture's place in the middle (HUD POSITION 4:3) or at the picture's sides,
// and how many times as large as the game's it is (HUD SIZE)
void d3d_shape(float widest, bool hud_43, bool hud_square, float hud_size);
// MAX FPS: pictures a second at most (0: no limit of ours)
void d3d_frame_rate(int max_fps);
// F9: the next frame drawn goes to out\snaps, its polygons and its picture
void d3d_snap();
// The menus' mouse pointer, as menu.dll drew it into its 640x480 page this time (0xAARRGGBB, alpha 0
// where it is not; null: the page has none), at x, y of the page (guest_modules.cpp's cursor_drawn)
void d3d_page_cursor(const unsigned* argb, int x, int y, int w, int h);
// ... and whether it goes over the page's 3D too (the car and the track in the selection screens),
// which in 1998 hid it: not in 1998 ORIGINAL
void d3d_cursor_on_top(bool on);

// ---- the sound (winapi_dsound.cpp) ----
// How loud all of it is, 0..1 (silent while the game is frozen, and nothing moves on)
void sound_volume(float volume);
// The menus' music (menu_music.h): the first of these files there is, read in the background
void sound_menu_music_open(const std::vector<std::filesystem::path>& files);
// Whether it is wanted (MENU MUSIC, in our menus and the game's own: not in a race, which it
// knows), and MUSIC as the game has it, 0..255. Wanted, the sound starts before the game's
void sound_menu_music(bool want, int music_255);
// Ends what plays it, if it ever started: once the game stopped, before the program does
void sound_end();

// ---- modules (guest_modules.cpp) ----
// The exe, the game's DLLs that are translated, and Windows' own, which are
// only a handle and the functions we implement of them. All by file name, any
// folder before it aside; 0 when we do not have it
uint32_t module_load(Ctx* c, const std::string& path);      // LoadLibrary: runs its DllMain
bool module_free(Ctx* c, uint32_t module);
uint32_t module_handle(const std::string& name);            // loaded already
std::string module_file(uint32_t module);                   // its path as the guest knows it
uint32_t module_proc(uint32_t module, const std::string& name);
void modules_thread(Ctx* c, uint32_t reason);               // DLL_THREAD_ATTACH 2, DETACH 3
// SYNC TO MONITOR: each game frame a whole number of the monitor's refreshes (of refresh seconds),
// at least every (0: the game's own clock)
void modules_sync_monitor(int every, double refresh);
// The championship's opponents start each race with all their wheels (not in 1998 ORIGINAL)
void modules_wheels_back(bool on);
// The cars are drawn with their tyres on the road (not in 1998 ORIGINAL, where they are a little over it)
void modules_cars_on_road(bool on);
// After GAME OVER the race's menu opens by itself (not in 1998 ORIGINAL, which waits for Esc)
void modules_game_over_menu(bool on);
// A view drawn since the last call was the game's 16:9, letterboxed in its 4:3 frame: the shape it
// was given (16:9, or wider with modules_view_shape); 0 if none (and forgets it)
float modules_view_wide();
// How wide the game's 16:9 views are made, width over height: 16:9 and up; and the HUD in a 4:3
// picture's place in the middle, or its corners at the sides; and HUD SIZE, 1 the game's
void modules_view_shape(float aspect, bool hud_43, bool hud_square, float hud_size);
// SUN SHADOWS on: the track casts from our copy of it (guest_modules.cpp)
void modules_sun_shadows(bool on);
// Append the pending sector's shadow geometry after deferred materials, or forget it on clear.
void modules_track_finish(bool present);
// ... and the polygon it draws now is the track's: it casts nothing, our copy of the track does
bool modules_polygon_track();
bool modules_polygon_car();         // the one the renderer draws is a car's body's (its paint, tl.frag)
// ... and the states it was drawn with (tl_frame.h's) and its texture's picture (texture_pack.h's
// hash, 0 none), for our copy's faces of its material
void modules_polygon_states(unsigned key, unsigned flags, float aref, uint64_t tex);
// The picture of a texture (its handle; texture_pack.h's hash, 0 none), put in the renderer if it is
// not, and whether it has alpha
uint64_t d3d_texture_picture(uint32_t handle, bool* alpha);
// Triangles (D3DTLVERTEX, three by three) only for the shadow map, drawn with those states and that
// picture (winapi_d3d.cpp; nothing if the picture is not in the renderer)
void d3d_world_cast(const void* verts, unsigned n, unsigned key, unsigned flags, float aref, uint64_t tex);
// The frame's HUD to its place, once the frame is all drawn (before it is shown)
void modules_hud_place();
// ... and forgotten (the frame's polygons were dropped)
void modules_hud_forget();

// ---- the guest's memory, for our implementations of its Windows ----
// Address space: `size` bytes at `at` (0: anywhere), rounded to 64 KB; 0 when taken
uint32_t guest_reserve(uint32_t at, uint32_t size);
// Makes [addr, addr + size) readable and writable (zeroed the first time)
bool guest_commit(uint32_t addr, uint32_t size);
void guest_decommit(uint32_t addr, uint32_t size);
// The reservation an address belongs to: its start and size, false if none
bool guest_reservation(uint32_t addr, uint32_t* start, uint32_t* size);
void guest_release(uint32_t start);

// A heap in the guest (HeapAlloc, and what our own code hands the guest)
uint32_t guest_malloc(uint32_t size, bool zero);
void guest_free(uint32_t p);
uint32_t guest_msize(uint32_t p);
// A copy of a host string in the guest's heap
uint32_t guest_strdup(const std::string& s);
// The guest's 0-terminated text at `a` ("" for 0)
std::string guest_str(uint32_t a);

// The exe's image (GetModuleHandle(NULL))
extern uint32_t g_image_base;

}  // namespace spb
