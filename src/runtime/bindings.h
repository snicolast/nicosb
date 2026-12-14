// The gamepads' buttons for the car, kept in save/controls.ini as Sega Rally 2
// Native keeps them (its [gamepad] part; the keyboard's keys are the game's own,
// OPTIONS > CONTROLS there). The menus keep theirs (the d-pad, the stick, A and
// B), and so does the pause (START), so nobody can lose the way back. Steering
// wheels have their own file (wheel.h).
//
// Each action takes up to two inputs. An input belongs to one action: given to
// another, it leaves the first, and an action left with nothing gets the one it
// took from (they swap).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "wheel.h"   // WheelRow, WheelPrompt: the rows and the window are drawn as the WHEEL tab's

enum BindAct { ACT_STEER_LEFT, ACT_STEER_RIGHT, ACT_GAS, ACT_BRAKE, ACT_SHIFT_UP, ACT_SHIFT_DOWN, ACT_HANDBRAKE,
               ACT_VIEW, ACT_NITRO, ACT_HORN, ACT_REVERSE, ACT_COUNT };
constexpr int BIND_SLOTS = 2;
// A gamepad's input: an SDL_GamepadButton, or one of the triggers (-1 = none)
constexpr int PAD_LT = 100, PAD_RT = 101;

// Reads the file, or writes it with the defaults when there is none
void bind_init(const std::string& ini);
// The inputs of an action (BIND_SLOTS of them, -1 = none)
const int* bind_pad(int act);
// The gamepad inputs held now on any pad (gamepad.cpp, every poll): the
// CONTROLS rows light up with them. Bit b: button b (0..31), 32: LT, 33: RT
void bind_pad_held(uint64_t mask);
constexpr uint64_t pad_bit(int input) { return input == PAD_LT ? 1ull << 32 : input == PAD_RT ? 1ull << 33 : 1ull << input; }

// OPTIONS > CONTROLS: one row per action, then RESET TO DEFAULTS. Choosing an
// action listens for the next button (the window over the tab: bind_prompt),
// which becomes it
std::vector<WheelRow> bind_rows();
void bind_row_input(int row);
void bind_row_clear(int row);             // Delete / the pad's Y: the action has nothing
bool bind_listening();                    // waiting for a button
void bind_listen_cancel();                // Esc, START, or the time out
void bind_take_pad(int input);            // a button or a trigger while it listens
WheelPrompt bind_prompt();                // the window (also a moment after one is taken)
// The buttons named as on a PlayStation pad (CROSS, CIRCLE, L1, R2...) in the
// rows, the hints and the window, else as on an Xbox pad. controls.ini keeps
// SDL's names either way
void bind_set_playstation(bool on);
