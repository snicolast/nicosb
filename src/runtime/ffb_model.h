// FFB MODE ENHANCED: the wheel's force worked out from what the player's car does,
// as Sega Rally 2 Native's (its src/runtime/ffb_model.cpp), instead of the 1998
// game's own effects (force_effects.cpp). Run once a physics step of the game
// (winapi_dinput.cpp, take_forces), read by the controllers' thread (inputs.cpp).
#pragma once

#include <cstdint>

// The strengths, 0..1 (wheel.ini's ffb_sat, ffb_road, ffb_impacts; the centring is ffb_spring)
struct FfbTuning {
    float sat = 0.7f;      // SELF ALIGNING (and the cornering weight)
    float road = 0.5f;     // ROAD FEEL: the ground under the wheels, bumps
    float impacts = 0.7f;  // IMPACTS: walls, other cars, landings
    float centre = 0.25f;  // the low speed centring (CENTRING SPRING)
};

// What a wheel is on, as pad_rumble.h's Ground (winapi_dinput.cpp, ground_of)
enum class FfbGround : uint8_t { ROAD, WORN_ROAD, ROUGH, DIRT, GRAVEL, GRASS, SOFT, SNOW, AIR };

// One physics step of the player's car, from the game's car object (winapi_dinput.cpp)
struct FfbCar {
    float dt = 1 / 60.0f;           // the step's length, s
    double x = 0, y = 0;            // position on the ground, m (z is up)
    float z = 0;                    // height, m
    float ahead_x = 0, ahead_y = 0, ahead_z = 0;   // the car's axis ahead (unit)
    float left_z = 0;               // the height part of its axis to the left: the roll
    float speed = 0;                // m/s, the game's own (+0x474)
    float steer = 0;                // the wheel as the game reads it, -1 (left) .. 1 (right)
    float lock = 0.349f;            // the front wheels' angle at full lock, rad (+0x0c)
    float gas = 0, brake = 0;       // 0..1
    FfbGround ground[4] = {};       // each wheel's (the force block's order: front left, front right,
                                    // rear left, rear right)
    float grip[4] = {1, 1, 1, 1};   // their grip, from the track's Terrain.Bin (1 a road's)
    float susp[2] = {};             // how quick the front wheels go up in the body, left and right, m/s
};

// The game's own events this step (the force block, winapi_dinput.cpp): their strengths
// 0..1 as the game gives them (a scrape both off and on: one ended, then another began), their side + from the right (the game's: it turns the wheel left)
struct FfbEvents {
    float bump = 0;                             // Shock_FX
    float landing = 0;                          // SmallLanding_FX / CrashLanding_FX
    bool crash_landing = false;
    float knock = 0, knock_side = 0;            // CollisionFriction_FX's start (kind 1)
    float collision = 0, collision_side = 0;    // HighCollision_FX
    bool scrape_on = false, scrape_off = false; // CollisionFriction_FX going on and off
    float scrape = 0, scrape_side = 0;
    bool gear = false;                          // GearPass_FX
    bool nitro = false;                         // Turbo_FX
};

struct FfbOut {
    float force = 0;   // -1..1, + turns the wheel to the right
    float shake = 0;   // 0..1 (wheels without a constant force get it as rumble)
    float load = 1;    // the front wheels' load, 0 in the air: the wheel's damper goes with it
    float buzz = 0;    // 0..1, loose ground under the front wheels, and how quick, Hz: quicker than the
    float buzz_hz = 20;   // game's steps can carry, so the controllers' thread makes it (FfbBuzz)
};

// The force with its buzz, at a time (any clock that goes forward, s), for one reader
class FfbBuzz {
public:
    float add(const FfbOut& out, double at);

private:
    double at_ = -1;
    float phase_ = 0;
};

class FfbModel {
public:
    FfbOut step(const FfbCar& car, const FfbEvents& ev, const FfbTuning& t);
    void reset() { *this = FfbModel(); }

    // What makes up the force, for SPB_FFB_LOG
    struct Parts {
        float beta = 0, yaw = 0, lat_g = 0, alpha = 0;   // rad, rad a metre, g, rad
        float sat = 0, corner = 0, centre = 0, surface = 0, bump = 0, impact = 0, gear = 0, nitro = 0, kerb = 0, edge = 0;
    } parts;

private:
    bool have_ = false;
    double x_ = 0, y_ = 0;
    float heading_ = 0, path_ = 0, z_ = 0, vz_ = 0, roll_ = 0, roll_rate_ = 0;
    unsigned beats_ = 0;            // 60ths of a second (the shakes' sides), and what is over
    float beat_ = 0;
    uint32_t seed_ = 12345;
    float load_ = 1, sat_ = 0, turn_ = 0, bend_ = 0;   // (turn_: the yaw a metre, rad)
    float wander_ = 0, wander_to_ = 0, wander_left_ = 0, phase_ = 0, bump_ = 0;
    // The jolts, looked at 60 times a second at most
    bool looked_ = false;
    float since_look_ = 0, bumped_ = 0, vertical_ = 0;
    // A front wheel knocked up (a kerb): its kick, left and right
    float kerb_ = 0, kerb_hit_ = 0, kerb_left_ = 0, kerb_gone_ = 1, kerb_cool_[2] = {};
    // Impacts: a jolt, a pull held then let go, a rattle, a scrape along a wall, a landing's thump
    float impact_ = 0, impact_target_ = 0, rattle_ = 0, scrape_ = 0, scrape_side_ = 0, thump_ = 0, gear_ = 0;
    float impact_hold_ = 0, cool_ = 0;                        // s left
    float jolt_ = -1, landed_ = -1, air_ = 0, nitro_ = -1;    // s since (-1: none)
    bool scraping_ = false;
    float buzz_ = 0, edge_ = 0;     // loose ground: the buzz, and the pull to the side that is on it
    float last_hit_ = 0;
};

// The model's latest force, from the game thread to the controllers' (inputs.cpp): fresh
// for a quarter of a second, so that the pause, the menus and the end of a race let it go
void ffb_model_publish(const FfbOut& out);
bool ffb_model_latest(FfbOut& out);
