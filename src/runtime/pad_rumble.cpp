// The parts of it, with the weights of Sega Rally 2 Native's pad_rumble.cpp:
//   ground  what each wheel is on, with its texture: how hard, how fine and how grainy (random
//           from one time to the next). Not the game's force for it: a slow wave that turns a
//           wheel, 2 to 4 a second, much the same on all of them and none on the road
//   hit     bumps, knocks, landings and collisions, then fading: the game's are pushes of
//           a tenth of a second, which is what a motor takes to start turning
//   scrape  along a wall, slide, gear, nitro
// The triggers: the brake trembles while it slows the car, and both carry the ground, the
// slides and the hits whatever the pedals do (more with the pedal pressed).
//
// SPB_RUMBLE_LOG=1 prints them as they are sent.
#include "pad_rumble.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>

#include "force_effects.h"

namespace {

double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Car {
    double seen = -1;               // when the game last told of it
    double from = -1, x = 0, y = 0; // where it was a moment before
    float speed = 0, slide = 0;     // slide: 0..1
    float before = 0, slowing = 0;  // the speed then, and how fast it goes down (m/s2)
};
std::mutex g_lock;
Car g_car;
Ground g_wheels[4] = {Ground::AIR, Ground::AIR, Ground::AIR, Ground::AIR};

// Sega Rally 2 Native's, heavy motor and buzz one, for the grounds that both have
struct Texture { const char* name; float heavy, buzz, grain; };
constexpr Texture TEXTURE[(int)Ground::COUNT] = {
    {"road", 0.00f, 0.06f, 0.2f},           // almost still
    {"worn road", 0.05f, 0.12f, 0.4f},
    {"rough", 0.12f, 0.15f, 0.3f},          // (and its knocks, below)
    {"dirt", 0.30f, 0.35f, 0.6f},           // the roads of Louisiana, Mexico
    {"gravel", 0.55f, 0.65f, 0.8f},
    {"grass", 0.45f, 0.25f, 0.7f},
    {"soft", 0.75f, 0.30f, 0.9f},           // it holds the car: deep, with little buzz
    {"snow", 0.45f, 0.40f, 0.7f},           // heavy, with a crunch
    {"air", 0, 0, 0},
};

constexpr double MOMENT = 0.05;     // between two places: the frames are too close for a direction

}  // namespace

void pad_rumble_car(double x, double y, float ahead_x, float ahead_y, float speed) {
    std::lock_guard<std::mutex> l(g_lock);
    Car& c = g_car;
    double t = now_s();
    if (t - c.seen > 0.25) c = Car{};       // another race, or the pause in between
    c.seen = t;
    c.speed = std::fabs(speed);
    if (c.from >= 0 && t - c.from < MOMENT) return;
    if (c.from >= 0) {
        // Where it points against where it goes: the sine of the angle between them
        double dx = x - c.x, dy = y - c.y, way = std::hypot(dx, dy);
        float side = way > 0.2 ? float(std::fabs(dx * ahead_y - dy * ahead_x) / way) : 0.0f;
        c.slide = c.speed > 6 ? std::clamp((side - 0.25f) / 0.4f, 0.0f, 1.0f) * std::min(1.0f, c.speed / 20) : 0.0f;
        c.slowing += 0.5f * (std::clamp((c.before - c.speed) / float(t - c.from), -40.0f, 40.0f) - c.slowing);
    }
    c.before = c.speed;
    c.from = t, c.x = x, c.y = y;
}

void pad_rumble_ground(const Ground (&wheels)[4]) {
    std::lock_guard<std::mutex> l(g_lock);
    std::copy(wheels, wheels + 4, g_wheels);
}

PadMotors pad_rumble(const Forces& forces, float gas, float brake) {
    static const bool log = getenv("SPB_RUMBLE_LOG") != nullptr;
    static double last;
    static float hit;
    static unsigned seed = 12345;
    double t = now_s();
    Car car;
    Ground wheels[4];
    { std::lock_guard<std::mutex> l(g_lock); car = g_car; std::copy(g_wheels, g_wheels + 4, wheels); }
    if (t - car.seen > 0.25) car = Car{};

    auto level = [&](Force f) { return forces.level[(int)f]; };
    float now = std::max({level(Force::SHOCK), level(Force::LANDING), level(Force::CRASH_LANDING), level(Force::COLLISION)});
    hit = std::max(std::min(1.0f, 2.2f * now), hit * float(std::exp(-std::min(t - last, 1.0) / 0.15)));   // (a bump is 0.1 to 0.2)
    last = t;

    seed = seed * 1664525u + 1013904223u;
    const float rnd = float(seed >> 8) / float(1 << 24);
    const float pace = std::min(1.0f, car.speed / 20);      // nothing standing, all of it from 72 km/h
    Texture g{"", 0, 0, 0};
    float rough = 0;                                        // how much of the car
    for (Ground w : wheels) {
        const Texture& of = TEXTURE[(int)w];
        g.heavy += 0.25f * of.heavy, g.buzz += 0.25f * of.buzz, g.grain += 0.25f * of.grain;
        if (w == Ground::ROUGH) rough += 0.25f;
    }
    // Its knocks, as the planks of Sega Rally 2 Native's bridge: 2 of each 5 times, 12 a second (at
    // racing speed they pass faster than a motor can follow), softer because here they can be long
    static int plank;
    const float knock = rough > 0 && plank++ % 5 < 2 ? 0.45f * rough : 0;
    const float ground_heavy = pace * std::max(knock, g.heavy * (1 - g.grain * rnd));
    const float ground_buzz = pace * std::max(0.6f * knock, g.buzz * (1 - 0.5f * g.grain * rnd));
    const float scrape = level(Force::SCRAPE) * (1 - 0.5f * rnd);
    const float gear = level(Force::GEAR), nitro = level(Force::TURBO), slide = car.slide;

    PadMotors m;
    m.low = std::max({hit, 0.3f * slide, 0.6f * scrape, 0.3f * gear, 0.5f * nitro, ground_heavy});
    m.high = std::max({hit, 0.15f * slide, 0.8f * scrape, 0.6f * gear, 0.8f * nitro, ground_buzz});

    if (brake > 0.05f && car.speed > 3)
        m.left = brake * std::min(1.0f, car.speed / 25) * (0.2f + 0.8f * std::clamp(car.slowing / 15, 0.0f, 1.0f));
    const float shared = std::max({0.3f * slide, hit, 0.6f * scrape, 0.9f * std::max(ground_heavy, ground_buzz)});
    m.left = std::max(m.left, shared * (0.45f + 0.55f * brake));
    m.right = std::max(shared * (0.45f + 0.55f * gas), 0.5f * nitro);

    if (log && (m.low > 0.05f || m.high > 0.05f || m.left > 0.05f || m.right > 0.05f))
        printf("[rumble] speed %5.1f  ground %s, %s, %s, %s: %.2f/%.2f  hit %.2f  slide %.2f  scrape %.2f  gear %.2f  nitro %.2f  -> pad %.2f/%.2f  triggers %.2f/%.2f\n",
               car.speed, TEXTURE[(int)wheels[0]].name, TEXTURE[(int)wheels[1]].name, TEXTURE[(int)wheels[2]].name,
               TEXTURE[(int)wheels[3]].name, ground_heavy, ground_buzz, hit, slide, scrape, gear, nitro, m.low, m.high, m.left, m.right);
    return m;
}
