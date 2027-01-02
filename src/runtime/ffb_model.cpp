// FFB MODE ENHANCED (ffb_model.h), Sega Rally 2 Native's model on Speed Busters' car.
//
// The player's car object (winapi_dinput.cpp, players_car; 16.16 words), measured in races
// recorded by the autopilot (tools/host_run.py) with every frame of the object written out:
//   +0x0c  the front wheels' angle at full lock, rad (0.349, 20 degrees)
//   +0x20  the front wheels' angle now, rad (- to the left: -0.349 holding left)
//   +0x3f0 x3  the position, m (z up). Its change over a physics step matches +0x474 to 1 %,
//              at 60 steps a second (a step is the game's frame: +dt, FfbCar)
//   +0x3fc x3  its axis ahead; +0x408 x3 its axis to the left (its z part: the roll)
//   +0x474 the speed, m/s (below 0 in reverse)
// The car's other object (0x638448), its wheels at +0x364, 0x128 each, in the order front right, rear
// right, front left, rear left (the front ones are those the opponents steer, +0x10):
//   +0 x3  where the wheel is in the body, m (ahead, left, up); up 0.10 hanging, 0.26 at the stop
//   +0x48  how quick it goes up in the body, m/s
// No velocity was found in the object, so the car's movement is its position's change over a
// step, which is smooth (the slip angle moves less than 0.1 degree a step in a race but at
// a hit). Every angle below is taken + to the right, as the steering's: the heading is minus
// the axis ahead's angle (steering left turns that angle up).
//
// The steering, as in SR2: the car is seen as a bicycle, its body slip angle beta (where it
// goes against where it points), its yaw r, the front axle A_FRONT ahead of the centre. The
// front axle goes in the direction beta + A_FRONT r / v; the front wheels point at the steering's
// angle, and the difference is the front slip angle, alpha: the tyres' aligning torque turns
// the wheel to close it, growing up to the tyre's peak (later on loose ground), then falling
// away to a part that stays, so in a slide the wheel still turns itself into the counter-steer.
// The bend's weight (the path's lateral g) stiffens that pull. r / v and the lateral g are
// taken over the distance of a step (r / v = the heading's change over it), so none of it
// depends on how long a step took.
//
// The hits are the game's own (its force block: walls, other cars, landings, with their side),
// shaped as SR2's: a sharp jolt, a pull away from what hit the car held and let go, a rattle,
// a judder while scraping along a wall, a thump on landing.
// SPB_FFB_LOG=1 prints the parts (inputs.cpp prints what the wheel gets).
#include "ffb_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>

#include "../common/clock.h"

namespace {

constexpr float G = 9.81f;
constexpr float PI = 3.14159265f;
constexpr float A_FRONT = 1.3f;   // centre of the car to the front axle, m (SR2's 1.25 for a rally car)

float wrap(float a) {
    while (a > PI) a -= 2 * PI;
    while (a < -PI) a += 2 * PI;
    return a;
}
float smooth(float lo, float hi, float x) {
    float t = std::clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
float sgn(float x) { return x < 0 ? -1.0f : 1.0f; }

// The game does one physics step a frame, 30 to 120 a second, so everything here goes by the
// step's length. Shares and fades are written as they are at 60 a second (SR2's rate); these are
// the same over n 60ths. A time left or gone by is in seconds, with a millisecond's allowance
float share(float at60, float n) { return 1.0f - std::pow(1.0f - at60, n); }
float fade(float at60, float n) { return std::pow(at60, n); }
constexpr float EPS = 0.001f;
void count_down(float& left, float dt) { left = left - dt > EPS ? left - dt : 0.0f; }

// How rough each kind of ground is to the wheel (gravel 1), as pad_rumble.cpp's textures
float rough(FfbGround g) {
    switch (g) {
    case FfbGround::ROAD: return 0.20f;
    case FfbGround::WORN_ROAD: return 0.35f;
    case FfbGround::ROUGH: return 0.55f;
    case FfbGround::DIRT: return 0.75f;
    case FfbGround::GRAVEL: return 1.00f;
    case FfbGround::GRASS: return 0.60f;
    case FfbGround::SOFT: return 0.50f;
    case FfbGround::SNOW: return 0.55f;
    default: return 0.0f;
    }
}

// How much each kind of loose ground buzzes in the wheel (ROAD FEEL 50 %): none on a road. Sand and a
// road were told apart by 0.05 of the force at ROAD FEEL 100 %, in nudges: they felt the same (a test
// drive, 2027-01-02)
float loose_buzz(FfbGround g) {
    switch (g) {
    case FfbGround::ROUGH: return 0.08f;
    case FfbGround::DIRT: return 0.09f;
    case FfbGround::GRAVEL: return 0.17f;
    case FfbGround::GRASS: return 0.13f;
    case FfbGround::SOFT: return 0.16f;
    case FfbGround::SNOW: return 0.04f;
    default: return 0.0f;
    }
}
// Ground that holds a wheel back
bool drags(FfbGround g) {
    return g == FfbGround::DIRT || g == FfbGround::GRAVEL || g == FfbGround::GRASS || g == FfbGround::SOFT;
}

const bool g_log = std::getenv("SPB_FFB_LOG") != nullptr;

std::mutex g_lock;
FfbOut g_out;
double g_at = -1;

}  // namespace

FfbOut FfbModel::step(const FfbCar& car, const FfbEvents& ev, const FfbTuning& t) {
    FfbOut out;
    parts = Parts{};
    const float heading = -std::atan2(car.ahead_y, car.ahead_x);
    const double dx = car.x - x_, dy = car.y - y_;
    const float moved = have_ ? float(std::hypot(dx, dy)) : 0.0f;
    const float dt = std::clamp(car.dt, 0.002f, 0.1f), n = dt * 60.0f;   // the step, s and 60ths
    const float roll = std::asin(std::clamp(car.left_z, -1.0f, 1.0f));
    // (a jump of the position, as when the car is put back on the road, is no step: 180 m/s)
    if (!have_ || moved > std::max(3.0f, 180.0f * dt)) {
        have_ = true, x_ = car.x, y_ = car.y, heading_ = heading, path_ = heading, z_ = car.z, vz_ = 0;
        roll_ = roll, roll_rate_ = 0, looked_ = 0, since_look_ = 0;
        out.load = load_;
        return out;
    }
    // Shakes change side with this, 60 times a second (every step, when those are fewer)
    beat_ += n;
    if (beat_ > 0.9f) beats_++, beat_ = std::max(0.0f, beat_ - std::floor(beat_ + 0.1f));
    const float speed = std::fabs(car.speed);
    const float path = moved > 0.005f ? -float(std::atan2(dy, dx)) : path_;
    // The yaw over the step's distance and the path's curvature (1/m), smoothed as SR2's rates
    // (the position's 1/65536 m steps jitter the path a little from step to step)
    if (moved > 1.2f * dt) {
        turn_ += share(0.5f, n) * (std::clamp(wrap(heading - heading_) / moved, -0.5f, 0.5f) - turn_);
        bend_ += share(0.3f, n) * (std::clamp(wrap(path - path_) / moved, -0.5f, 0.5f) - bend_);
    } else
        turn_ = bend_ = 0;
    const float turn = turn_, bend = bend_;
    x_ = car.x, y_ = car.y, heading_ = heading, path_ = path;
    // The jolts, up and in the roll, are the change of its rates over a 60th of a second, or a step
    // when that is longer: in shorter ones each would be weaker and gone sooner. (0.9: the
    // game's clock counts whole ms, and a step of 16 is a 60th too)
    since_look_ += dt, bumped_ = std::max(bumped_, ev.bump);
    float jolt_roll = 0;
    if (since_look_ > 0.9f / 60.0f) {
        const float vz = (car.z - z_) / since_look_, roll_rate = (roll - roll_) / since_look_;
        const float jolt_v = looked_ ? (vz - vz_) / std::max(1.0f, since_look_ * 60.0f) : 0.0f;
        if (looked_) jolt_roll = roll_rate - roll_rate_;
        vertical_ = std::min(1.0f, std::fabs(jolt_v) / 0.6f + bumped_);
        z_ = car.z, vz_ = vz, roll_ = roll, roll_rate_ = roll_rate;
        looked_ = true, since_look_ = 0, bumped_ = 0;
    }

    seed_ = seed_ * 1664525u + 1013904223u;
    const float rnd = float(seed_ >> 8) / float(1 << 24) * 2.0f - 1.0f;   // -1..1
    const float road = 2.0f * t.road;   // (ROAD FEEL's 50 % as the parts are written)
    const float pace = std::min(1.0f, speed / 20.0f);

    // The ground: the grip under the wheels (the steering's weight with it), how rough
    int in_air = 0, snowy = 0;
    float mu = 0, texture = 0;
    for (int w = 0; w < 4; w++) {
        in_air += car.ground[w] == FfbGround::AIR;
        snowy += car.ground[w] == FfbGround::SNOW;
        mu += 0.25f * std::clamp(car.grip[w], 0.25f, 1.0f);
        texture += 0.25f * rough(car.ground[w]);
    }
    const float snow_part = float(snowy) / 4.0f;
    // The tyres' peak slip angle, rad (later on loose ground): 7 degrees on a road, past SR2's 4.6.
    // Its 4.6 made a stiff spring around where the front wheels go (0.13 of force a degree), and
    // Speed Busters' cars straighten out of a drift in 0.15-0.25 s (SR2's take longer): the wheel,
    // still counter-steered, was yanked back to the centre (a test drive, 2026-12-12)
    const float peak = 0.12f + 0.14f * (1.0f - mu);
    // The front wheels' load: gone in the air, back over a few frames on landing
    if (in_air == 4) load_ *= fade(0.6f, n);
    else load_ += share(0.15f, n) * (1.0f - load_);

    float force = 0, sat_force = 0;
    {
        const float beta = speed > 3.0f && moved > 0.005f ? wrap(path - heading) : 0.0f;
        const float lat_g = std::clamp(speed * speed * bend / G, -4.0f, 4.0f);
        const float front_dir = std::clamp(beta + A_FRONT * turn, -1.2f, 1.2f);
        const float alpha = car.steer * car.lock - front_dir;
        parts.beta = beta, parts.yaw = turn, parts.lat_g = lat_g, parts.alpha = alpha;

        const float a = std::fabs(alpha);
        const float f = a < peak ? std::sin(0.5f * PI * a / peak) : 0.4f + 0.6f * std::exp(-(a - peak) / 0.25f);
        const float trail = a < peak ? 1.0f : 0.35f + 0.65f * std::exp(-(a - peak) / 0.15f);
        const float sat = -sgn(alpha) * f * 0.55f;
        // (all of it at 2.5 g: Speed Busters' cars corner at 1 g and more half the time, up to 2.5,
        // where SR2's 1.3 had it full in nearly every bend)
        const float corner = -sgn(alpha) * std::min(1.0f, std::fabs(lat_g) / 2.5f) * std::min(1.0f, a / peak) * trail * 0.45f;
        // None standing, growing with speed; lighter on loose ground, and gone with the car
        // sideways or going backwards
        const float sf = smooth(1.0f, 14.0f, speed) * (0.75f + 0.25f * std::min(1.0f, speed / 40.0f));
        const float spinning = 1.0f - smooth(1.2f, 1.6f, std::fabs(beta));
        const float scale = (0.3f + 0.7f * mu) * sf * load_ * spinning * t.sat;
        // Smoothed, and no quicker than 0.07 a 60th of a second: from one side's full pull to the other's in
        // about a quarter of a second (a drift's end flipped it in 0.1 s: a snap)
        sat_ += std::clamp(share(0.6f, n) * ((sat + corner) * scale - sat_), -0.07f * n, 0.07f * n);
        parts.sat = sat * scale, parts.corner = corner * scale;
        sat_force = sat_;
        force += sat_force;
    }

    // Centring at low speed, where the tyres align nothing
    parts.centre = -car.steer * t.centre * 0.9f * (1.0f - smooth(2.0f, 12.0f, speed)) * load_;
    force += parts.centre;

    // The ground under the wheels in two layers: a wander about 5 times a second (stones and
    // ruts nudging the wheel), and a vibration quicker with the speed (4 to 15 a second)
    if (wander_left_ <= 0) wander_to_ = rnd, wander_left_ = 0.1f;
    count_down(wander_left_, dt);
    wander_ += share(0.25f, n) * (wander_to_ - wander_);
    phase_ += std::clamp(speed * 0.4f, 4.0f, 15.0f) * dt;
    phase_ -= std::floor(phase_);
    const float vib = phase_ < 0.5f ? 1.0f : -1.0f;
    parts.surface = (0.12f * (1.0f + 0.3f * snow_part) * wander_ + 0.07f * (1.0f - 0.8f * snow_part) * vib) * texture * pace * road * load_;
    force += parts.surface;

    // Loose ground: a buzz of 20 to 32 a second with the speed, as strong as what the front wheels are
    // on, a little uneven; and with one of them on it, a pull to its side
    const float buzz_to = 0.5f * (loose_buzz(car.ground[0]) + loose_buzz(car.ground[1])) * road * std::min(1.0f, speed / 12.0f);
    buzz_ += share(0.3f, n) * (buzz_to - buzz_);
    const float edge_to = 0.07f * float(int(drags(car.ground[1])) - int(drags(car.ground[0]))) * road * pace;
    edge_ += share(0.2f, n) * (edge_to - edge_);
    parts.edge = edge_ * load_;
    force += parts.edge;

    // Bumps: the roll's jolts kick the wheel to their side, the vertical ones (and the game's
    // own bumps) shake it
    bump_ = fade(0.6f, n) * bump_ + std::clamp(-jolt_roll / 0.6f, -1.0f, 1.0f) * 0.5f;   // (the roll + lifts the left)
    const float alt = beats_ & 1 ? 1.0f : -1.0f, alt2 = (beats_ >> 1) & 1 ? 1.0f : -1.0f;
    parts.bump = (0.22f * bump_ + 0.12f * vertical_ * alt) * std::min(1.0f, 0.3f + speed / 15.0f) * road * load_;
    force += parts.bump;

    // A kerb, a stone, the road's edge: a front wheel knocked up in the body (under 1 m/s nine steps
    // in ten, 3 to 7 at such a hit) kicks the steering to its side, one way and long enough for a
    // wheel to follow (0.06 s, then let go; the shake above changes side every 60th of a second,
    // and was not felt). Both within 0.05 s: the harder one's side. Once in 0.12 s for each wheel
    kerb_gone_ += dt;
    for (int w = 0; w < 2; w++) {
        count_down(kerb_cool_[w], dt);
        const float up = car.susp[w];
        if (up < 1.2f || kerb_cool_[w] > 0 || in_air == 4) continue;
        kerb_cool_[w] = 0.12f;
        const float hard = std::min(1.0f, 0.4f + 0.6f * (up - 1.2f) / 3.0f);
        if (kerb_gone_ < 0.05f && hard <= std::fabs(kerb_hit_)) continue;
        kerb_hit_ = w ? hard : -hard, kerb_left_ = 0.06f, kerb_gone_ = 0;
    }
    if (kerb_left_ > 0) {
        kerb_ = kerb_hit_;
        force -= 0.7f * parts.bump, parts.bump *= 0.3f;   // (the shake would blur it)
        count_down(kerb_left_, dt);
    } else
        kerb_ = std::fabs(kerb_) > 0.02f ? kerb_ * fade(0.6f, n) : 0.0f;
    parts.kerb = 0.22f * kerb_ * std::min(1.0f, 0.3f + speed / 15.0f) * road;
    force += parts.kerb;

    // A gear change: a short knock in the wheel
    if (ev.gear) gear_ = 1.0f;
    parts.gear = 0.08f * gear_ * alt * road;
    force += parts.gear;
    gear_ = gear_ > 0.2f ? gear_ * fade(0.6f, n) : 0.0f;

    // The nitro: a buzz as long as the game's Turbo_FX (whl.ifr: up over 0.4 s, down over the
    // 2.85 s after), quicker than the gear's knock
    if (ev.nitro) nitro_ = 0;
    float nitro = 0;
    if (nitro_ >= 0) {
        nitro = nitro_ < 0.4f ? nitro_ / 0.4f : std::max(0.0f, 1.0f - (nitro_ - 0.4f) / 2.85f);
        nitro_ += dt;
        if (nitro_ > 3.25f) nitro_ = -1;
    }
    parts.nitro = 0.15f * nitro * alt * road;
    force += parts.nitro;

    // The hits, from the game's own: a wall (a knock), another car (a collision, half again
    // as strong: felt short of what it looked in SR2), each pulling the wheel away from its side
    float hit = 0, side = 0;
    bool car_hit = false;
    if (ev.knock > 0) hit = std::clamp(0.3f + ev.knock, 0.3f, 1.0f), side = ev.knock_side;
    if (ev.collision > 0 && std::clamp(0.3f + 1.5f * ev.collision, 0.3f, 1.0f) >= hit)
        hit = std::clamp(0.3f + 1.5f * ev.collision, 0.3f, 1.0f), side = ev.collision_side, car_hit = true;
    if (cool_ > 0) count_down(cool_, dt);
    else last_hit_ = 0;
    // (the game knocks again and again while the car scrapes along a wall: that is the scrape
    // below, not new hits; one crash is one pull for 1 s, unless it gets much harder)
    if (hit > 0 && ((cool_ == 0 && !(scraping_ && !car_hit)) || hit > last_hit_ + 0.25f)) {
        const float away = side != 0 ? -sgn(side) : alt;   // (from the right: to the left)
        impact_target_ = away * (0.45f + 0.85f * hit) * (car_hit ? 1.5f : 1.0f);
        impact_hold_ = 0.3f + 0.4f * hit;   // s
        jolt_ = 0;
        rattle_ = std::max(rattle_, hit);
        last_hit_ = hit;
        cool_ = 1.0f;
    }
    if (impact_hold_ > 0) {
        impact_ += share(0.5f, n) * (impact_target_ - impact_);
        count_down(impact_hold_, dt);
    } else
        impact_ *= fade(0.92f, n);
    // Scraping along a wall: from the game's start to its end, a pull away from the wall with a judder
    // (both in a step: one ended and another began, take_forces)
    if (ev.scrape_off) scraping_ = false;
    if (ev.scrape_on) scraping_ = true, scrape_side_ = ev.scrape_side != 0 ? -sgn(ev.scrape_side) : 0.0f;
    const float l_scrape = scraping_ ? std::clamp(0.35f + 0.6f * ev.scrape, 0.35f, 0.8f) * std::clamp(speed / 30.0f, 0.3f, 1.0f) : 0.0f;
    scrape_ = std::max(scrape_ * fade(0.85f, n), l_scrape);
    // A landing: a thump that rings down at about 10 Hz over a quarter of a second, as hard as
    // the game has it (a crash landing all of it), or as the flight was long when it has none
    if (in_air == 4) air_ += dt;
    else {
        if (air_ > 0.1f - EPS) thump_ = std::max(thump_, std::clamp(air_ / 0.417f, 0.5f, 1.0f)), landed_ = 0;
        air_ = 0;
    }
    if (ev.landing > 0) thump_ = std::max(thump_, ev.crash_landing ? 1.0f : std::clamp(0.4f + ev.landing, 0.4f, 0.9f)), landed_ = 0;
    float thump = 0;
    if (landed_ >= 0) {
        thump = thump_ * (int((landed_ + EPS) / 0.05f) & 1 ? -1.0f : 1.0f);
        thump_ *= fade(0.88f, n);
        landed_ += dt;
        if (landed_ > 0.3f + EPS || thump_ < 0.02f) landed_ = -1, thump_ = 0;
    }
    float jolt = 0;   // (0.05 s, the first 60th the hardest)
    if (jolt_ >= 0) {
        jolt = impact_target_ * (jolt_ < 1 / 60.0f - EPS ? 0.8f : 0.5f);
        jolt_ += dt;
        if (jolt_ > 0.05f - EPS) jolt_ = -1;
    }
    // (while it pulls, the steering's own force halved: the car shoved, its tyres scrubbing)
    if (impact_hold_ > 0) force -= 0.5f * sat_force;
    parts.impact = (jolt + impact_ + 0.25f * rattle_ * alt2 + scrape_ * (0.45f * scrape_side_ + 0.2f * alt2) + 1.6f * thump) * t.impacts;
    force += parts.impact;
    rattle_ *= fade(0.85f, n);
    if (std::fabs(impact_) < 0.01f && impact_hold_ == 0) impact_ = 0;
    if (rattle_ < 0.01f) rattle_ = 0;
    if (scrape_ < 0.01f) scrape_ = 0;

    out.force = std::clamp(force, -1.0f, 1.0f);
    out.load = load_;
    // (half of the buzz during a kerb's kick or a hit's pull: they are to be felt through it)
    const bool kicked = kerb_left_ > 0 || impact_hold_ > 0;
    out.buzz = std::min(0.45f, buzz_ * load_ * (0.85f + 0.3f * std::fabs(wander_)) * (kicked ? 0.5f : 1.0f));
    out.buzz_hz = 20.0f + 12.0f * std::min(1.0f, speed / 40.0f);
    out.shake = std::clamp(std::max({hit, rattle_, scrape_, thump_, texture * pace * t.road, 0.5f * nitro}), 0.0f, 1.0f);
    if (g_log)
        std::printf("[ffb model] %5.2f ms %.3f m v %5.1f beta %+.3f yaw %+.4f latg %+.2f alpha %+.3f | sat %+.2f corner %+.2f centre %+.2f "
                    "surface %+.2f edge %+.2f buzz %.2f bump %+.2f kerb %+.2f gear %+.2f nitro %+.2f impact %+.2f -> %+.2f load %.2f\n",
                    dt * 1000, moved, speed, parts.beta, parts.yaw, parts.lat_g, parts.alpha, parts.sat, parts.corner, parts.centre,
                    parts.surface, parts.edge, out.buzz, parts.bump, parts.kerb, parts.gear, parts.nitro, parts.impact, out.force, out.load);
    return out;
}

float FfbBuzz::add(const FfbOut& out, double at) {
    const float dt = at_ < 0 ? 0.0f : std::clamp(float(at - at_), 0.0f, 0.1f);
    at_ = at;
    phase_ += out.buzz_hz * dt, phase_ -= std::floor(phase_);
    const float room = 1.0f - out.buzz;     // (kept for it, or a hard bend would hide it)
    return std::clamp(out.force, -room, room) + out.buzz * std::sin(2 * PI * phase_);
}

void ffb_model_publish(const FfbOut& out) {
    std::lock_guard<std::mutex> l(g_lock);
    g_out = out;
    g_at = qpc_seconds();
}

bool ffb_model_latest(FfbOut& out) {
    std::lock_guard<std::mutex> l(g_lock);
    if (g_at < 0 || qpc_seconds() - g_at > 0.25) return false;
    out = g_out;
    return true;
}
