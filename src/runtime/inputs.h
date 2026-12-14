// The controls of the car as whoever drives gives them, apart from the game that
// takes them: the gamepads (gamepad.h) and the steering wheel (wheel.h), read by a
// thread of their own and merged here. The keyboard is the game's own. What the
// game does with them is winapi_dinput.cpp's.
#pragma once
#include <functional>
#include <mutex>
#include <string>
#include <vector>

enum class PadKey;   // gamepad.h

struct Inputs {
    bool connected = false;         // a gamepad or a wheel is plugged in
    float steer = 0;                // -1 (left) .. 1 (right)
    float gas = 0, brake = 0;       // 0..1
    bool shift_up = false, shift_down = false, handbrake = false, nitro = false, horn = false,
         reverse = false;           // held
    int gear = -1;                  // an H shifter: where it is, 1..6 (0 in neutral, -1 none)
};

// What the thread asks of the game's side
struct InputsHost {
    bool (*active)();                   // the game is in front: else nobody touches its controls
    bool (*driving)();                  // a car is being driven: else the controls are the menus'
    void (*key)(int vk, bool down);     // a key of the keyboard, for what the game only has there
    bool (*menu)();                     // one of our menus has the controls, or LOADING is shown
    void (*menu_key)(PadKey key);       // ... and what the pads and the wheel send it
    bool (*pause)();                    // START: our pause; false when it is the game's own key
};

// save: the folder of controls.ini and wheel.ini
void inputs_start(const std::string& save, const InputsHost& host);
void inputs_stop();
Inputs inputs_now();
// VIBRATION, 0 off to 3 high, and TRIGGER RUMBLE, 0..1 of it
void inputs_rumble(int vibration, float trigger_share);

// For our menus. What is read of wheel.h and bindings.h (their rows, their windows) needs the
// lock, and what changes anything there is done by the thread itself, which is SDL's
std::unique_lock<std::recursive_mutex> inputs_lock();
void inputs_do(std::function<void()> f);
struct InputsPads {
    std::vector<std::string> names;     // the pads connected
    bool playstation = false;           // the one that drives the menus has a PlayStation's buttons
};
InputsPads inputs_pads();

// SpeedBusters --wheel-setup: the wheel's controls set one by one in the console,
// without the game. Returns the program's exit code
int wheel_setup_console(const std::string& save);
