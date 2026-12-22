// Our menus (src/ui/frontend.h) in the game's window: the main menu at launch and
// whenever the game goes back to its own, which is never seen; LOADING until the
// game shows the page chosen; and the pause over the frozen game.
//
// The menus live on the window's thread, which is the game's first one too. While
// one is up that thread is in our loop (from where the game takes its messages,
// never from inside the window's procedure) and the rest of the game stands still
// (guest_freeze). Without menu_init (the tests, SPB_MENU=0) nothing here does anything.
#pragma once
#include <string>

enum class PadKey;   // gamepad.h

namespace spb {

// save: the folder of settings.ini. root: the one with res/ and third_party/, "" none found.
// Makes the window. wait: the game's logo in it while the program starts (a launch, not the
// restart of QUIT TO MAIN MENU), unless EXPERIENCE is 1998 ORIGINAL
bool menu_init(const std::string& save, const std::string& root, bool wait);
// The main menu (after the logo, unless told not to), until a mode of PLAY: false to leave instead.
// With EXPERIENCE 1998 ORIGINAL there is none, and it returns at once
bool menu_launch(bool logo);

// From PLAY until the game's first picture, LOADING is drawn by a thread of its own
bool menu_loading();
void menu_loading_end();
// The game has a picture, which is its main page or another: whether it is not to be seen
bool menu_hides(bool main_page);

// Where the window's thread takes the game's messages: the pause, if it was asked for, and our main
// menu when the game is at its own
void menu_poll();

// The game is about to show a picture (d3d_present, with the video's lock): the notice of a new
// achievement over it
void menu_notice();

// The controllers' thread (InputsHost)
bool menu_on();                     // the menus have the controls, or LOADING is shown
void menu_pad_key(PadKey key);
bool menu_pause();                  // START: false when it is the game's (LOADING)

// then() once the menus' first picture is on the screen (the program before can go)
void menu_shown(void (*then)());

// After the run, before the program ends. True when it is to start again: RESTART NOW,
// QUIT TO MAIN MENU
bool menu_end();

}  // namespace spb
