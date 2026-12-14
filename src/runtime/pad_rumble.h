// The gamepads' rumble (vibration and Xbox trigger motors), as Sega Rally 2 Native's:
// worked out from what the player's car does. Here most of it is what the game itself
// asks of a wheel (force_effects.h), and the slides are from the car's position.
#pragma once

struct Forces;

// The game, once a frame while the player drives: where the car is and where it points
// (metres, a flat unit vector), and its speed (metres a second)
void pad_rumble_car(double x, double y, float ahead_x, float ahead_y, float speed);

// What each wheel is on, the same call or near it. SOFT is sand and mud; ROUGH is hard with
// a noise of its own: kerbs, planks, grids
enum class Ground { ROAD, WORN_ROAD, ROUGH, DIRT, GRAVEL, GRASS, SOFT, SNOW, AIR, COUNT };
void pad_rumble_ground(const Ground (&wheels)[4]);

struct PadMotors {
    float low = 0, high = 0;        // 0..1, the pad's heavy motor and its buzz one
    float left = 0, right = 0;      // ... and the triggers' (brake, accelerator)
};
// Each time they are sent to the pad that drives
PadMotors pad_rumble(const Forces& forces, float gas, float brake);
