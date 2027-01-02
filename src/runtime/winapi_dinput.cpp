// What the game's CPA\DLL\DXinput5.dll gives it, ours instead of that DLL: the
// keyboard and the mouse as the window's messages have them, and the gamepads and
// the wheel as inputs.h has them.
//
// The game is told that there are no joysticks. What a joystick is for in its
// options only says which of its axes and buttons each command of the car is tied
// to (0x41bd60), and that is ours here: the commands are tied to controls of our own
// as long as a gamepad or a wheel is plugged in (drive_with_inputs, below), next to
// the keys they have, and the game then drives with them as it did with a wheel.
// So there is nothing to set up in its menus, and they can come and go at any time.
//
// A device is 11 words the game reads by itself (0x465170 binds its controls to them):
//   0   1                     1c  axes
//   4   1 while it is read    20  buttons
//   c   1 keyboard, 2 mouse   24  keyboard: keys in use, which the game counts
//   10  its name              28  its objects, 5 words each: the axes, the buttons and the keys
//   14  the DLL's own; the keyboard's starts with its 256 keys (80: down)
//   18  how many objects there is room for
// An object: 0 the device, 4 its value, 8 its name, 10 what else there is of it (a key:
// its value again and its DIK_ code; a button: its value at 8; an axis: its value at 2c).
// Addresses are DXinput5.dll's at its own base, 0x10000000, except the game's.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "ffb_model.h"
#include "force_effects.h"
#include "inputs.h"
#include "pad_rumble.h"
#include "window.h"
#include "winapi_ddraw.h"
#include "wheel.h"

namespace spb {
namespace {

constexpr int KEYS = 256, AXES = 3, BUTTONS = 3;
uint32_t g_keyboard, g_mouse;

uint32_t new_device(uint32_t kind, const char* name, uint32_t own_size, uint32_t objects) {
    uint32_t d = guest_malloc(0x2c, true);
    WR32(d, 1);
    WR32(d + 0x0c, kind);
    WR32(d + 0x10, guest_strdup(name));
    WR32(d + 0x14, guest_malloc(own_size, true));
    WR32(d + 0x18, objects);
    WR32(d + 0x28, guest_malloc(objects * 20, true));
    return d;
}

void Init_(Ctx* c) {
    // (the game's instance) 0x10001270
    if (!g_keyboard) {
        g_keyboard = new_device(1, "Keyboard", 0x1a8, KEYS);
        g_mouse = new_device(2, "Mouse", 4, AXES + BUTTONS);
        WR32(g_mouse + 0x1c, AXES);
        WR32(g_mouse + 0x20, BUTTONS);
        static const char* const NAMES[] = {"X", "Y", "Z", "Button 0", "Button 1", "Button 2"};
        for (uint32_t i = 0; i < AXES + BUTTONS; i++) {
            uint32_t o = RD32(g_mouse + 0x28) + 20 * i;
            WR32(o, g_mouse);
            WR32(o + 8, guest_strdup(NAMES[i]));
            WR32(o + 0x10, guest_malloc(0x30, true));
        }
    }
    c->eax = 0;
}
void Reset_(Ctx* c) { c->eax = 0; }                 // kept: Init makes them once
void nothing(Ctx* c) { c->eax = 0; }

// ---- the car's commands ---------------------------------------------------------------
// The player's controls (0x7897e8): what drives (1 a joystick, 2 the keyboard, 3 a wheel) and
// at 10 the 10 commands, 9 words each (0x465550 reads them, 0x465450 ties them):
//   0   what it was read from: 0 the axis, 1 the button, 2 the key, -1 none of them
//   4   its bit for the car         c, 10   its axis' state and object
//   8   what it is tied to: 1 an    14, 18  its button's
//       axis, 2 a button, 4 a key,  1c, 20  its key's
//       8 the axis the other way round, 10 all of the axis, from one end to the other
constexpr uint32_t PLAYER = 0x007897e8, WHEEL = 3;
enum Command { LEFT, RIGHT, GAS, BRAKE, SHIFT_UP, SHIFT_DOWN, REVERSE, NITRO, HANDBRAKE, HORN, COMMANDS };
enum { AXIS = 1, BUTTON = 2, OTHER_WAY = 8, WHOLE = 0x10 };
uint32_t command(int i) { return RD32(PLAYER + 0x10) + 0x24u * (uint32_t)i; }

// What our commands are tied to: the steering, the two pedals, and the buttons. The car's own
// reading of an axis (0x496560, 0x496720 and 0x496a00) drops the lowest 8 bits of its values
constexpr int STEER_FULL = 0x10000, PEDAL_FULL = 0x100000;
constexpr Command BUTTON_OF[] = {SHIFT_UP, SHIFT_DOWN, NITRO, HANDBRAKE, HORN, REVERSE};
constexpr int OUR_BUTTONS = 6;
struct {
    uint32_t steer, gas, brake, buttons[OUR_BUTTONS];         // objects of a device the game never sees
} g_ours;
uint32_t g_our_device;
std::atomic<uint32_t> g_driven;                     // GetTickCount when the car last asked for its commands
}  // namespace
bool car_driven() { return g_driven && GetTickCount() - g_driven < 250; }

// The engine's state (0x59f6f8, the table of 0x418150): 3 and 6 its menus, 4 and 7 a race (0x412df0).
// That alone says a race is on: after GAME OVER the car no longer reads its commands, and the race's
// own menus (0x606f20, 0x471050 from 0x471090: its PAUSE, CONTINUE RESTART END RACE REPLAY) stop it
// (0x606f1c, 0x470420), but our pause is over all of them. Those menus only know up, down and
// choose (0x470ee0, 0x470fd0), and Esc does nothing while one is up (0x471090 looks at it only
// without one)
bool race_on() {
    uint8_t state = (uint8_t)RD8(0x0059f6f8);
    return state == 4 || state == 7;
}
bool race_menu_up() { return race_on() && RD32(0x00606f20); }
namespace {

void make_ours() {
    uint32_t d = new_device(3, "Speed Busters Native", 0x2c, 3 + OUR_BUTTONS), o = RD32(d + 0x28);
    WR32(d + 4, 1);                                 // always read
    g_our_device = d;
    WR32(RD32(d + 0x14) + 4, 1);                    // force feedback by DINPUT_InitFF (not by Iforce2.dll)...
    WR32(RD32(d + 0x14) + 8, 1);                    // ... which it has
    WR32(RD32(d + 0x14), WHEEL);
    WR32(RD32(d + 0x14) + 0x14, 1);                 // its pedals are axes (0x495810, 0x495880)
    for (uint32_t i = 0; i < 3 + OUR_BUTTONS; i++) {
        uint32_t at = o + 20 * i, info = guest_malloc(0x3c, true);
        WR32(at, d);
        WR32(at + 0x0c, i < 3 ? 0 : 1);
        WR32(at + 0x10, info);
        if (i < 3) {
            uint32_t full = i ? PEDAL_FULL : STEER_FULL;
            WR32(info + 0x0c, full / 2);
            WR32(info + 0x1c, full);
            WR32(info + 0x2c, i ? 0 : full / 2);
        }
        (i == 0 ? g_ours.steer : i == 1 ? g_ours.gas : i == 2 ? g_ours.brake : g_ours.buttons[i - 3]) = at;
    }
}

// The player's car (0x638440: 168 a car), and its gearbox (0x491de0): 20 1 when it is automatic,
// 21 the gear (0 neutral, 1 to 7, 8 reverse), 70 how many it has
uint32_t players_car() {
    uint32_t who = (RD32(0x004f9a24) - 0x004f9a28) / 0x250;
    return who < 8 ? RD32(0x00638440 + 0x168 * who) : 0;
}
uint32_t gearbox() {
    uint32_t car = players_car(), at = car ? RD32(car + 0x3e4) : 0;
    return at ? RD32(at) : 0;
}
int gear_of(uint32_t box) { return RD8(box + 0x21) == 8 ? -1 : RD8(box + 0x21); }

// SPB_INPUT_LOG=1: what the player's car made of its commands, five times a second
void log_car() {
    static const bool on = std::getenv("SPB_INPUT_LOG") != nullptr;
    static DWORD last;
    if (!on || GetTickCount() - last < 200) return;
    last = GetTickCount();
    uint32_t car = players_car(), box = gearbox();
    if (!car || !box || !car_driven()) return;
    auto f = [&](uint32_t at) { return (int32_t)RD32(car + at) / 65536.0; };
    std::printf("[car] steer %.3f of %.3f (%.3f %.3f), gas %.2f, brake %.2f, commands %03x, speed %.1f, gear %d of %d%s\n", f(0x20), f(0x0c),
                f(0x18), f(0x1c), f(0x2c), f(0x38), RD32(car + 8), f(0x474), gear_of(box), RD8(box + 0x70),
                RD8(box + 0x20) == 1 ? " (automatic)" : "");
}

// An H shifter: the game only knows one gear up and one down, so they are given until the car is
// in the stick's (with the automatic gearbox, only out of reverse). Any other way to change gear
// leaves it there
void follow_stick(Inputs& in) {
    static int last = -1, wanted;
    if (in.gear != last) wanted = in.gear;
    last = in.gear;
    uint32_t box = car_driven() ? gearbox() : 0;
    if (wanted <= 0 || !box) return;
    const int now = gear_of(box);
    const bool automatic = RD8(box + 0x20) == 1;
    if (wanted == now || (automatic && now >= 0) || wanted > RD8(box + 0x70) || in.shift_up || in.shift_down) wanted = 0;
    else if (GetTickCount() / 60 % 2) (wanted > now ? in.shift_up : in.shift_down) = true;      // pressed, let go...
}

// ---- force feedback --------------------------------------------------------------------
// The exe works out what the player's car does to its steering all the time it has somewhere to
// leave it (0x45f990 to 0x460f40, as long as PLAYER + 4, the device, is not 0), and a thread of
// the DLL took it from there for the wheel (0x10003750, 0x10003810). Here it is taken when the
// controls are read and played by force_effects.cpp, for the wheel and the gamepads' rumble. What the effects are like is in the
// IFR files next to the game's DLLs (whl.ifr, a wheel's), and what each one has from the car is in the
// block at PLAYER + c, always with a word of flags first: 4 it has changed, 1 it is to stop.
//
// The block is made when a race starts, by 0x41b940: only with the option, a joystick of the
// game's, and one with force feedback. It has none (above), so it is shown ours for as long as
// that takes, whatever is plugged in, so that any can be during the race. Start and stop are the game's own calls, 0x7897c0 and 0x7897c4, made ours
constexpr uint32_t JOYSTICKS = 0x007897d8, JOYSTICK_LIST = 0x007897e4;      // how many, and where they are
constexpr uint32_t START = 0x007897c0, STOP = 0x007897c4;
constexpr uint32_t DEVICE = PLAYER + 4, BLOCK = PLAYER + 0x0c;
constexpr uint32_t MAKE_BLOCK = 0x0041b940, CARS = 0x00638440;
bool g_forces;                                      // the car's are being taken
bool g_racing, g_raced;                             // the player's race is on (with forces or without); but for the pause

bool ffb_log() {
    static const bool on = std::getenv("SPB_FFB_LOG") != nullptr;
    return on;
}

// The race is about to start (0x47b340), or goes on after the pause (0x4704b0)
void start_forces(Ctx* c) {
    c->eax = 0;
    const uint32_t from = RD32(c->esp - 4);
    if (from >= 0x004704b0 && from < 0x00470500) {
        g_forces = RD32(DEVICE) != 0;
        g_racing = g_raced;
        return;
    }
    WR32(DEVICE, 0);                                // (what it had was the last race's)
    g_forces = g_racing = g_raced = false;
    // The game keeps TRANSMISSION (menu.dll's 0x682f2, the options' 0x7492) in the player's flags
    // when the race is set up (0x4735d0), but the car's gearbox is made automatic all the same
    // (0x490b10) and nothing makes it manual after: our menu's MANUAL is done here
    if (uint32_t box = game_manual_told() == 1 ? gearbox() : 0) g_guest[box + 0x20] = 0;
    uint32_t who = (RD32(0x004f9a24) - 0x004f9a28) / 0x250, options = RD32(0x005affc4);
    if (who >= 8 || RD32(CARS + 0x168 * who + 4) != PLAYER) return;
    g_racing = g_raced = true;
    if (!options) return;
    if (!g_ours.steer) make_ours();
    static const uint32_t list = guest_malloc(4, true);
    WR32(list, g_our_device);
    // The options are in pages the game no longer has for us: the force feedback on and its five
    // strengths at 100, as menu.dll leaves them when there is a wheel that has it (GAIN is ours)
    constexpr uint32_t OPTION = 0x749c, WORDS = 6;
    uint32_t kept[WORDS];
    for (uint32_t i = 0; i < WORDS; i++) {
        kept[i] = RD32(options + OPTION + 4 * i);
        WR32(options + OPTION + 4 * i, i ? 100 : 1);
    }
    const uint32_t start = RD32(START);
    static const uint32_t no_start = host_thunk("no_start", 0, nothing);
    WR32(START, no_start);                          // (0x41b940 calls it too)
    WR32(JOYSTICK_LIST, list);
    WR32(JOYSTICKS, 1);
    guest_callback(MAKE_BLOCK, {CARS + 0x168 * who});
    WR32(JOYSTICKS, 0);
    WR32(JOYSTICK_LIST, 0);
    WR32(START, start);
    for (uint32_t i = 0; i < WORDS; i++) WR32(options + OPTION + 4 * i, kept[i]);
    g_forces = RD32(DEVICE) != 0;
    std::printf("[ffb] %s\n", g_forces ? "the car's forces are taken" : "this car or this track has no forces");
}

void stop_forces(Ctx* c) {
    c->eax = 0;
    force_stop_all();
    g_forces = g_racing = false;
    const uint32_t from = RD32(c->esp - 4);
    if (from < 0x00470420 || from >= 0x004704b0) WR32(DEVICE, 0);     // not the pause: the race is over
}

void InitFF_(Ctx* c) {
    // (device, PLAYER) 0x10002f00
    WR32(ARG(1) + 4, ARG(0));
    c->eax = 0;
}

// What a kind of ground is (0x460910 gives them: 4 bits of the polygon a wheel is on, 0xb in the
// air). They are numbers of the track's own table, its Terrain.Bin, that 0x407370 leaves at
// 0x64ed88, so a 2 is sand in California and the road in Louisiana: told by what the table says
// of each, checked against those of the seven tracks
Ground ground_of(uint32_t kind) {
    if (kind >= 10) return Ground::AIR;
    const uint32_t t = 0x0064ed88 + 100 * kind;
    const uint32_t grip = RD32(t), hold = RD32(t + 4), drag = RD32(t + 8);              // 16.16: 1 is a road's grip
    const uint32_t colour = RD32(t + 0xc), r = colour & 0xff, g = colour >> 8 & 0xff, b = colour >> 16 & 0xff;
    const bool loose = RD32(t + 0x10) & 2, noise = RD8(t + 0x18) != 0;                  // (what the wheels throw; a sound rolling on it)
    if (hold >= 0x3333) return Ground::SOFT;                // 0.2: beaches, dunes, mud, and the water
    if (loose) {                                            // ... and the colour is of what they throw
        const uint32_t least = std::min({r, g, b});
        if (g > r && g > b) return Ground::GRASS;
        if (least >= 0xe0 || (least >= 0xc0 && !drag)) return Ground::SNOW;             // (Mexico's gravel is c0 too)
        return grip >= 0xe666 ? Ground::DIRT : Ground::GRAVEL;                          // 0.9: the roads are over it
    }
    if (noise) return Ground::ROUGH;
    if (grip < 0xf000) return Ground::SNOW;                 // only Colorado: snow trodden down, ice
    return drag >= 0xf00 ? Ground::WORN_ROAD : Ground::ROAD;
}

// FFB MODE ENHANCED (ffb_model.h): the model, and the game's events of this step for it
FfbModel g_model;
FfbEvents g_events;

// A kind of ground's grip, from the same table (16.16: 1 a road's)
float grip_of(uint32_t kind) { return kind >= 10 ? 0.0f : (float)(int32_t)RD32(0x0064ed88 + 100 * kind) / 65536.0f; }

// (the same kinds in the same order)
static_assert((int)Ground::AIR == (int)FfbGround::AIR && (int)Ground::SNOW == (int)FfbGround::SNOW);
FfbGround ffb_ground(Ground g) { return (FfbGround)(int)g; }

// FFB MODE ENHANCED: a step of the model for each of the car's, its force for the wheel. The pause
// and the menus read the controls without one: the car has then neither moved nor asked for its
// commands (driven). b: the force block, 0 when this car or this track has none (no hits, a road)
void step_model(uint32_t b, bool driven) {
    static double last_x = 1e30, last_y = 1e30;
    static uint32_t last_dt;
    const uint32_t car = g_racing ? players_car() : 0;
    // The step the car's last move was made with: the game's own frame time, 1/65536 s
    constexpr uint32_t FRAME_DT = 0x0066c87c;
    const uint32_t dt = std::exchange(last_dt, RD32(FRAME_DT));
    if (!car || !wheel_ffb_enhanced()) {
        g_model.reset(), g_events = FfbEvents{};
        return;
    }
    auto f = [&](uint32_t at) { return (int32_t)RD32(car + at) / 65536.0; };
    FfbCar c;
    c.x = f(0x3f0), c.y = f(0x3f4), c.z = (float)f(0x3f8);
    const bool moved = c.x != last_x || c.y != last_y;
    last_x = c.x, last_y = c.y;
    if (!driven && (!moved || !b)) {
        if (!car_driven()) g_events = FfbEvents{};      // (nothing kept for after a pause)
        return;
    }
    if (dt) c.dt = (float)dt / 65536.0f;
    c.ahead_x = (float)f(0x3fc), c.ahead_y = (float)f(0x400), c.ahead_z = (float)f(0x404);
    c.left_z = (float)f(0x410);
    c.speed = (float)f(0x474);
    // The front wheels in the body, left and right (ffb_model.cpp)
    constexpr uint32_t WHEELS = 0x364, FRONT[2] = {2, 0}, WHEEL_SIZE = 0x128, UP = 0x48;
    if (const uint32_t body = RD32(0x00638448 + 0x168 * ((RD32(0x004f9a24) - 0x004f9a28) / 0x250)))
        for (int i = 0; i < 2; i++) c.susp[i] = (int32_t)RD32(body + WHEELS + FRONT[i] * WHEEL_SIZE + UP) / 65536.0f;
    c.lock = f(0x0c) > 0.05 ? (float)f(0x0c) : 0.349f;
    const WheelLive& w = wheel_live();
    c.steer = w.steer, c.gas = w.gas, c.brake = w.brake;
    for (int i = 0; b && i < 4; i++) {
        const uint32_t kind = RD32(b + 0x50 + 0x14 * i);
        c.ground[i] = ffb_ground(ground_of(kind));
        c.grip[i] = grip_of(kind);
    }
    ffb_model_publish(g_model.step(c, g_events, wheel_ffb_tuning()));
    g_events = FfbEvents{};
}

// driven: the car has asked for its commands since the last time
void take_forces(bool driven) {
    if (!g_forces || !RD32(DEVICE)) {
        step_model(0, driven);
        return;
    }
    const uint32_t b = RD32(BLOCK);
    auto taken = [&](uint32_t at, uint32_t flag) {
        uint32_t flags = RD32(b + at);
        WR32(b + at, flags & ~flag);
        return (flags & flag) != 0;
    };
    auto of10000 = [&](uint32_t at) { return (float)(int32_t)RD32(b + at) / 10000.0f; };
    auto play = [](const char* name, Force which, ForceEffect e, float gain, float direction) {
        e.magnitude *= gain, e.attack_level *= gain, e.fade_level *= gain;
        force_start(which, e, direction);
        if (ffb_log()) std::printf("[ffb] %s, %.2f %s\n", name, e.magnitude, direction < 0 ? "from the left" : "from the right");
    };
    using E = ForceEffect;
    float own = 0;                                  // a strength of the options (1.0), for those with no other
    std::memcpy(&own, g_guest + b + 0x10, 4);

    if (taken(0x154, 4)) force_spring((of10000(0x158) + of10000(0x15c)) / 2);          // Stiffness_FX
    // (New York has rubbish for a table of these, with strengths over 10000: DirectInput refuses them)
    if (taken(0x144, 4) && RD32(b + 0x14c) <= 10000)                                    // Surface_FX
        force_change(Force::SURFACE, {E::SINE, of10000(0x14c), RD32(b + 0x150) / 1e6}, 1);
    else if (RD32(b + 0x144) & 1) force_stop(Force::SURFACE);
    if (taken(0x178, 4)) {
        play("bump", Force::SHOCK, {E::CONSTANT, 1.0f, 0, 0.1}, of10000(0x17c), 1);
        g_events.bump = std::max(g_events.bump, of10000(0x17c));
    }
    if (taken(0x180, 4)) {
        if (RD32(b + 0x184) == 5)                                                       // CrashLanding_FX
            play("hard landing", Force::CRASH_LANDING, {E::SQUARE, 1.0f, 0.25, 2.0, 0, 0.567}, of10000(0x188), 1);
        else                                                                            // SmallLanding_FX
            play("landing", Force::LANDING, {E::SINE, 0.8f, 0.166666, 0.8, 0.1, 0.7, 1.0f, 0}, of10000(0x188), 1);
        g_events.landing = std::max(g_events.landing, of10000(0x188)), g_events.crash_landing |= RD32(b + 0x184) == 5;
    }
    if (taken(0x168, 1)) force_stop(Force::SCRAPE), g_events.scrape_off = true, g_events.scrape_on = false;
    if (taken(0x168, 4)) {
        // For a wheel only its side counts (0x10003aa0)
        float side = std::sin((float)(int32_t)RD32(b + 0x170) * 0.01745329f) < 0 ? -1.0f : 1.0f, gain = of10000(0x174);
        uint32_t kind = RD32(b + 0x16c);
        if (kind == 1) play("knock", Force::SHOCK, {E::CONSTANT, 1.0f, 0, 0.1}, gain, side);
        if (kind == 1 || kind == 2) play("scrape", Force::SCRAPE, {E::CONSTANT, 1.0f}, gain, side);   // CollisionFriction_FX
        if (kind == 1) g_events.knock = gain, g_events.knock_side = side;
        if (kind == 1 || kind == 2) g_events.scrape_on = true, g_events.scrape = gain, g_events.scrape_side = side;
        if (kind == 3) g_events.collision = gain, g_events.collision_side = side;
        if (kind == 3)                                                                  // HighCollision_FX
            play("collision", Force::COLLISION, {E::SQUARE, 0.3125f, 0.15, 1.0, 0.257, 0.318, 1.0f, 0.0875f}, gain, side);
    }
    if (taken(0x160, 4) && (RD32(b + 0x164) == 2 || RD32(b + 0x164) == 3)) {            // GearPass_FX
        play("gear", Force::GEAR, {E::SINE, 0.6f, 0.1, 0.1}, own, 1);
        g_events.gear = true;
    }
    if (taken(0x18c, 4) && RD32(b + 0x190) == 1) {                                      // Turbo_FX
        play("nitro", Force::TURBO, {E::SINE, 0.5f, 0.02, 3.25, 0.4, 2.85}, own, 1);
        g_events.nitro = true;
    }
    // Where the car is, and the first axis of its own (it points that way): 16.16
    if (uint32_t car = players_car()) {
        auto f = [&](uint32_t at) { return (int32_t)RD32(car + at) / 65536.0; };
        pad_rumble_ground({ground_of(RD32(b + 0x50)), ground_of(RD32(b + 0x64)), ground_of(RD32(b + 0x78)), ground_of(RD32(b + 0x8c))});
        pad_rumble_car(f(0x3f0), f(0x3f4), (float)f(0x3fc), (float)f(0x400), (float)f(0x474));
    }
    step_model(b, driven);
    // Not taken: SkyAndIce_FX (b + 194), a damper below 0, which Sega Rally 2 Native's wheel
    // does not have, and Acceleration_FX (b + 19c), only for joysticks
}

// Each time the game reads its controls (once a frame, 0x496f90), before the car does
void drive_with_inputs() {
    static bool tied, by_keys, other_way;
    static uint32_t kind;
    if (!RD32(PLAYER + 0x10)) return;
    // The car reads its commands only when it is driven: not in the menus, nor in the pause. Seen
    // in what 0x465550 leaves in one of them that nothing else looks at
    constexpr uint32_t ASKED = 0x5b;
    uint32_t mark = command(REVERSE);
    const bool driven = RD32(mark) != ASKED;
    if (driven) g_driven = GetTickCount();
    WR32(mark, ASKED);

    log_car();
    take_forces(driven);
    Inputs in = inputs_now();
    uint32_t left = command(LEFT), right = command(RIGHT);
    if (!in.connected) {
        if (tied) {
            for (int i = 0; i < COMMANDS; i++) WR32(command(i) + 8, RD32(command(i) + 8) & ~(uint32_t)(AXIS | BUTTON));
            if (RD32(PLAYER) == WHEEL) WR32(PLAYER, kind);
        }
        tied = by_keys = false;
        return;
    }
    if (RD32(PLAYER) != WHEEL || !tied) kind = RD32(PLAYER);        // (a race starting sets its own, 0x41bc40)
    if (!g_ours.steer) make_ours();
    follow_stick(in);

    // Left and right change places for the car (0x4142b0): their bits with the keys, the way the
    // axis goes with a wheel. Kept in the bits, which serve both
    if (tied && !by_keys && RD32(left + 8) & AXIS && ((RD32(left + 8) & OTHER_WAY) != 0) != other_way) {
        uint32_t bit = RD32(left + 4);
        WR32(left + 4, RD32(right + 4));
        WR32(right + 4, bit);
    }
    other_way = RD32(left + 4) > RD32(right + 4);                   // (4 and 8)

    auto value = [](uint32_t object, int full, float v) {
        WR32(RD32(object + 0x10) + 0x2c, (uint32_t)(int)std::lround(v * (float)full));
    };
    value(g_ours.steer, STEER_FULL, 0.5f + 0.5f * in.steer);
    value(g_ours.gas, PEDAL_FULL, in.gas);
    value(g_ours.brake, PEDAL_FULL, in.brake);
    const bool held[] = {in.shift_up, in.shift_down, in.nitro, in.handbrake, in.horn, in.reverse};

    // With an axis to steer, the car does not look at the keys (0x495770): they have it while they
    // are used, until the wheel or the stick moves
    auto key = [](uint32_t c) { return RD32(c + 0x20) && RD32(RD32(c + 0x20) + 4); };
    if (key(left) || key(right)) by_keys = true;
    else if (std::fabs(in.steer) > 0.02f) by_keys = false;

    auto tie = [](int i, uint32_t object, uint32_t how) {
        uint32_t c = command(i);
        uint32_t flags = RD32(c + 8) & ~(uint32_t)(AXIS | BUTTON | OTHER_WAY | WHOLE);
        if (how & BUTTON) WR32(c + 0x18, object);
        if (how & AXIS) {
            WR32(c + 0x0c, 0);
            WR32(c + 0x10, object);
        }
        WR32(c + 8, flags | how);
    };
    uint32_t steer = (by_keys ? 0 : AXIS) | (other_way ? OTHER_WAY : 0);
    tie(LEFT, g_ours.steer, steer);
    tie(RIGHT, g_ours.steer, steer);
    tie(GAS, g_ours.gas, AXIS | WHOLE | OTHER_WAY);                 // (that way round: 0 is the pedal let go)
    tie(BRAKE, g_ours.brake, AXIS | WHOLE | OTHER_WAY);
    for (int i = 0; i < OUR_BUTTONS; i++) {
        WR32(g_ours.buttons[i] + 4, held[i]);
        WR32(RD32(g_ours.buttons[i] + 0x10) + 8, held[i]);
        tie(BUTTON_OF[i], g_ours.buttons[i], BUTTON);
    }
    WR32(PLAYER, WHEEL);
    tied = true;
}

void ReadKeyboardState_(Ctx* c) {
    // 0x10001660
    drive_with_inputs();
    uint32_t d = g_keyboard, keys = RD32(d + 0x14);
    bool active = window_active();
    WR32(d + 4, active ? 1 : 0);
    if (!active) { c->eax = 0x8007000c; return; }    // DIERR_NOTACQUIRED, and what it had stays
    for (uint32_t k = 0; k < KEYS; k++) WR8(keys + k, window_key((uint8_t)k) ? 0x80 : 0);
    for (uint32_t i = 0; i < RD32(d + 0x24); i++) {
        uint32_t o = RD32(d + 0x28) + 20 * i, key = RD32(o + 0x10), down = RD8(keys + (RD32(key + 4) & 0xff)) >> 7;
        WR32(o + 4, down);
        WR32(key, down);
    }
    c->eax = 0;
}
void ReadMouse_(Ctx* c) {
    // 0x100018b0. Its axes stay at 0: the game's pointer is GetCursorPos (winapi_window.cpp)
    static const int VK[BUTTONS] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
    uint32_t d = g_mouse;
    bool active = window_active();
    WR32(d + 4, active ? 1 : 0);
    if (!active) { c->eax = 0x8007000c; return; }
    for (int i = 0; i < BUTTONS; i++) {
        uint32_t o = RD32(d + 0x28) + 20 * (AXES + i), down = window_button(VK[i]) ? 1 : 0;
        if (down) WR32(o + 4, 1);                   // (only ever set there, as in the DLL)
        WR32(RD32(o + 0x10) + 8, down);
    }
    c->eax = 0;
}

void GetKeyboardDev_(Ctx* c) {
    WR32(ARG(0), g_keyboard);
    c->eax = g_keyboard ? 0 : 1;
}
void GetMouseDev_(Ctx* c) {
    WR32(ARG(0), g_mouse);
    c->eax = g_mouse ? 0 : 1;
}
void GetJoysticksDev_(Ctx* c) {
    // (where how many goes, where their list goes)
    WR32(ARG(0), 0);
    WR32(ARG(1), 0);
    static const uint32_t start = host_thunk("start_forces", 0, start_forces), stop = host_thunk("stop_forces", 0, stop_forces);
    WR32(START, start);                             // (0x496d30 had put the game's own there)
    WR32(STOP, stop);
    c->eax = 1;
}
void AddKeyObj_(Ctx* c) {
    // (DIK_ code, the object) 0x10001a60
    uint32_t o = ARG(1), key = guest_malloc(8, true);
    WR32(key + 4, ARG(0));
    WR32(o + 8, guest_strdup("Key"));
    WR32(o + 0x10, key);
    c->eax = 0;
}

void DirectInputCreateA_(Ctx* c) {
    // (instance, version, where it goes, 0): made only to see that it is there (0x4971d0,
    // 0x497210 and RenderD3D5.dll's 0x10011250)
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, nullptr}, {"AddRef", 1, com_AddRef}, {"Release", 1, com_Release},
        {"CreateDevice", 4, nullptr}, {"EnumDevices", 5, nullptr}, {"GetDeviceStatus", 2, nullptr},
        {"RunControlPanel", 3, nullptr}, {"Initialize", 3, nullptr},
    };
    WR32(ARG(2), new_object("IDirectInput", METHODS, &table));
    c->eax = DD_OK_;
}

const ApiDef DINPUT[] = {
    {"DINPUT", "DirectInputCreateA", 4, DirectInputCreateA_},
    {"DXINPUT5", "DINPUT_Init", 1, Init_},
    {"DXINPUT5", "DINPUT_Reset", 0, Reset_},
    {"DXINPUT5", "DINPUT_ReadKeyboardState", 0, ReadKeyboardState_},
    {"DXINPUT5", "DINPUT_ReadKeyboardBuffer", 0, nullptr},
    {"DXINPUT5", "DINPUT_ReadJoysticks", 0, nothing},
    {"DXINPUT5", "DINPUT_ReadMouse", 0, ReadMouse_},
    {"DXINPUT5", "DINPUT_GetKeyboardDev", 1, GetKeyboardDev_},
    {"DXINPUT5", "DINPUT_GetMouseDev", 1, GetMouseDev_},
    {"DXINPUT5", "DINPUT_GetJoysticksDev", 2, GetJoysticksDev_},
    {"DXINPUT5", "DINPUT_AddKeyObj", 2, AddKeyObj_},
    {"DXINPUT5", "DINPUT_StartReadJoysticks", 0, nothing},
    {"DXINPUT5", "DINPUT_StopReadJoysticks", 0, nothing},
    {"DXINPUT5", "DINPUT_DetectJoysticks", 0, nothing},
    {"DXINPUT5", "DINPUT_InitFF", 2, InitFF_},
    {"DXINPUT5", "DINPUT_ResetFF", 1, nullptr},
    {"DXINPUT5", "DINPUT_StopFF", 1, nullptr},
    {"DXINPUT5", "DINPUT_StartFF", 1, nullptr},
};

}  // namespace

void winapi_dinput_register() { api_register(DINPUT, (int)(sizeof DINPUT / sizeof DINPUT[0])); }

}  // namespace spb
