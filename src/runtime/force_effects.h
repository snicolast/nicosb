// The force feedback effects of a 1998 game, played by us: DirectInput had the wheel do
// them, and Sega Rally 2 Native's wheel (wheel.h) only takes one force, a shake and its
// spring. The game starts and changes them (winapi_dinput.cpp), and the controllers'
// thread asks for their sum each time it looks at the wheel (inputs.cpp).
#pragma once

struct ForceEffect {
    enum Wave { CONSTANT, SINE, SQUARE } wave = CONSTANT;
    float magnitude = 0;            // 0..1
    double period = 0.1;            // seconds (not for CONSTANT)
    double length = -1;             // seconds; below 0 it has no end
    double attack = 0, fade = 0;    // seconds, at its start and at its end, going from and to...
    float attack_level = 0, fade_level = 0;     // ... 0..1
};

// The wheel can have one of each at a time: starting one again begins it again
enum class Force { SURFACE, GEAR, TURBO, SHOCK, LANDING, CRASH_LANDING, SCRAPE, COLLISION, COUNT };

// direction: + from the right, which turns the wheel to the left (DirectInput's 90 degrees)
void force_start(Force which, const ForceEffect& effect, float direction);
// The same without beginning it again when it is being played: only its strength and period
void force_change(Force which, const ForceEffect& effect, float direction);
void force_stop(Force which);
void force_spring(float strength);  // 0..1, the pull to the centre
void force_stop_all();

struct Forces {
    float force = 0;                // -1..1, + to the left
    float shake = 0;                // 0..1, how strong what comes and goes is
    float spring = 0;               // 0..1
    float level[(int)Force::COUNT] = {};        // how strong each one is, whatever its wave (pad_rumble.cpp)
};
Forces forces_at(double seconds);   // any clock that goes forward, the same each time
