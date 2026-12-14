// Gamepads through SDL3's gamepad subsystem (no SDL window): Xbox,
// DualSense / DualShock 4, Switch Pro, Joy-Con and the rest SDL knows.
// The controllers' thread polls them (inputs.cpp). In a race a pad drives the
// car; in the menus it sends PadKeys. inputs.cpp decides which pad drives.
//
// Buttons (positions, so the same on every pad), the car's by default
// (save/controls.ini changes them, bindings.h):
//   steering  left stick, d-pad      accelerator / brake  RT / LT
//   shifter   RB up, LB down         nitro  A             hand brake  X
//   view      Y (the game's F2)      horn   B             START  the pause (Esc)
//   reverse   BACK, with the car stopped: the accelerator then drives
//             it backwards, until RB (the game's R key drives too)
//   menus     d-pad or left stick, A to accept and B to go back (on Nintendo
//             pads the A and B they print)
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct SDL_Gamepad;

// What the pads send to the menus (any pad). The last three only ours have a use for
// (Clear: Y, the action chosen in OPTIONS > CONTROLS has nothing)
enum class PadKey { Up, Down, Left, Right, Accept, Back, Start, TabPrev, TabNext, Clear };

struct PadState {
    bool connected = false;
    std::string name;
    bool start = false;                 // pressed since the last poll
    // The car: left stick x or the d-pad steers (-1..1), the pedals are 0..1 (a
    // trigger's own travel, a button all of it), the rest is held
    float steer = 0, gas = 0, brake = 0;
    bool shift_up = false, shift_down = false, view = false, handbrake = false, nitro = false, horn = false,
         reverse = false;
};

class Gamepads {
public:
    static constexpr int MAX = 4;

    // save: the folder of controls.ini and wheel.ini. False: no gamepads this run (the game works without them)
    bool init(const std::string& save);
    void shutdown();
    // Trigger rumble asks SDL to open Xbox pads through raw input (with
    // Windows.Gaming.Input, which drives the trigger motors) instead of
    // XInput, which cannot: init() reads it (--no-trigger-rumble: off)
    bool trigger_rumble = true;
    // Reads the pads. `rumble`: vibration strength, 0 off .. 3 high;
    // `focused`: the window is in front (otherwise the pads are idle);
    // `menu`: a menu has the controls, so the d-pad, the left stick and the
    // buttons become PadKeys
    void poll(int rumble, bool focused, bool menu);
    const PadState& pad(int i) const { return state_[i]; }
    std::vector<PadKey> take_keys();
    // The pad that last drove a menu has a PlayStation's buttons
    bool menu_pad_playstation() const;
    // Vibration, 0..1 per motor, scaled by the settings' strength
    void rumble(int i, float low, float high, int ms);
    // The motors in the triggers (Xbox One / Series pads), 0..1 each, scaled
    // the same; nothing on pads without them
    void rumble_triggers(int i, float left, float right, int ms);

private:
    struct Slot {
        SDL_Gamepad* pad = nullptr;
        uint32_t id = 0;
        bool nintendo = false;   // A on the right: accept and back swap
        bool playstation = false;   // cross, circle, square, triangle on its buttons
        bool trigger_motors = false;   // SDL can drive motors in its triggers
        bool buttons[32] = {}, left_trigger = false, right_trigger = false;
        bool menu_held[32] = {};
        // Menu direction held, for the key repeat
        int dir = -1;
        double next_repeat = 0;
        float button_steer = 0;   // the steering from its buttons (the d-pad), turned over time
        double steer_at = 0;      // ... last worked out (seconds)
    };
    void open(uint32_t id);
    void close(uint32_t id);
    int slot_of(uint32_t id) const;

    bool ok_ = false;
    Slot slot_[MAX];
    PadState state_[MAX];
    std::vector<PadKey> keys_;
    int rumble_ = 2;
    int menu_pad_ = -1;   // menu_pad_playstation()'s pad (a slot, -1: none yet)
};
