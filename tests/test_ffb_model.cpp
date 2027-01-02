// FFB MODE ENHANCED (ffb_model.cpp): the model driven by made-up cars, checking which way the
// wheel is pushed (+ to the right) and that nothing depends on how many steps a second the game
// does. As Sega Rally 2 Native's, with this game's axes: z up, and steering right turns the angle
// of the axis ahead down.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "ffb_model.h"

static int g_failed;
#define CHECK(cond)                                              \
    do {                                                         \
        if (!(cond)) {                                           \
            std::printf("FAILED line %d: %s\n", __LINE__, #cond); \
            g_failed++;                                          \
        }                                                        \
    } while (0)

// A car going at `speed` with the body slip `beta` (its path minus its heading, + to the right),
// turning at `yaw` rad/s; `rate` steps a second. ev is given to the first step only
struct Drive {
    explicit Drive(int hz = 60) : rate(hz) { c.dt = 1.0f / float(hz); }
    int rate;
    FfbModel m;
    FfbTuning t;
    FfbCar c;
    FfbEvents ev;
    FfbOut out;
    float heading = 0.3f;
    float mean = 0;                 // the force's, over the last half
    float speed = 0, beta = 0, yaw = 0;
    void step() {
        heading += yaw * c.dt;
        c.ahead_x = std::cos(-heading), c.ahead_y = std::sin(-heading);
        c.x += double(speed * c.dt) * std::cos(-(heading + beta));
        c.y += double(speed * c.dt) * std::sin(-(heading + beta));
        c.speed = speed;
        out = m.step(c, ev, t);
        ev = FfbEvents{};
    }
    void run(float v, float slip, float turn, float steer, float seconds) {
        speed = v, beta = slip, yaw = turn, c.steer = steer;
        const int steps = int(std::lround(seconds * float(rate)));
        double sum = 0;
        for (int i = 0; i < steps; i++) {
            step();
            if (i >= steps / 2) sum += out.force;
        }
        mean = float(sum / (steps - steps / 2));
    }
    void ground(FfbGround g, float grip) {
        for (int i = 0; i < 4; i++) c.ground[i] = g, c.grip[i] = grip;
    }
    // How long a part of the force stays over a level, s, from now on
    template <class F> float lasts(F part, float over) {
        float last = 0;
        for (int i = 0; i < 6 * rate; i++) {
            step();
            if (std::fabs(part(m.parts)) > over) last = float(i + 1) * c.dt;
        }
        return last;
    }
};

static float impact(const FfbModel::Parts& p) { return p.impact; }
static float nitro(const FfbModel::Parts& p) { return p.nitro; }
static float gear(const FfbModel::Parts& p) { return p.gear; }

int main() {
    const int RATES[] = {30, 60, 120};
    {   // A right-hander: the wheel is pushed back left, harder in a tighter one; a left one the other way
        Drive a, b, l;
        a.run(25, 0, 0.25f, 0.4f, 1);
        b.run(25, 0, 0.5f, 0.5f, 1);
        l.run(25, 0, -0.25f, -0.4f, 1);
        std::printf("bend to the right %.3f, tighter %.3f, to the left %.3f\n", a.mean, b.mean, l.mean);
        CHECK(a.mean < -0.05f && b.mean < a.mean);
        CHECK(std::fabs(a.mean + l.mean) < 0.06f);
    }
    {   // A slide with the nose to the right, hands off: into the counter-steer; and held in it, little
        Drive off, held;
        off.run(20, -0.3f, 0.3f, 0, 1);
        held.run(20, -0.3f, 0.3f, -0.8f, 1);
        std::printf("slide: hands off %.3f, counter-steered %.3f\n", off.mean, held.mean);
        CHECK(off.mean < -0.1f && std::fabs(held.mean) < 0.5f * std::fabs(off.mean));
    }
    for (int hz : RATES) {   // Stopped, the wheel turned: pulled back to the centre
        Drive d(hz);
        d.run(0, 0, 0, 1, 1);
        std::printf("%d a second: stopped, full lock %.3f\n", hz, d.mean);
        CHECK(std::fabs(d.mean + 0.225f) < 0.01f);
    }
    for (int hz : RATES) {   // The steering's force in a bend: the same at any rate; none in the air
        Drive d(hz);
        d.run(25, 0, 0.5f, 0.5f, 1.5f);
        const float bend = d.mean;
        d.ground(FfbGround::AIR, 0);
        d.run(25, 0, 0.5f, 0.5f, 1);
        std::printf("%d a second: bend %.3f, in the air %.3f\n", hz, bend, d.mean);
        CHECK(std::fabs(bend + 0.454f) < 0.03f);
        CHECK(std::fabs(d.mean) < 0.02f && d.out.load < 0.01f);
        d.ground(FfbGround::ROAD, 1);
        d.ev.landing = 0.5f;
        const float s = d.lasts(impact, 0.1f);
        std::printf("%d a second: landing felt for %.3f s\n", hz, s);
        CHECK(s > 0.2f && s < 0.35f);
    }
    {   // The events last as long at any rate
        float knock[3], buzz[3], shift[3];
        for (int i = 0; i < 3; i++) {
            Drive a(RATES[i]), b(RATES[i]), c(RATES[i]);
            a.run(25, 0, 0, 0, 0.5f), b.run(25, 0, 0, 0, 0.5f), c.run(25, 0, 0, 0, 0.5f);
            a.ev.knock = 0.4f, a.ev.knock_side = 1;
            a.step();
            CHECK(a.m.parts.impact < -0.3f);        // hit from the right: to the left
            knock[i] = a.lasts(impact, 0.05f);
            b.ev.nitro = true;
            buzz[i] = b.lasts(nitro, 0.001f);
            c.ev.gear = true;
            shift[i] = c.lasts(gear, 0.001f);
            std::printf("%d a second: knock %.3f s, nitro %.3f s, gear %.3f s\n", RATES[i], knock[i], buzz[i], shift[i]);
        }
        for (int i : {0, 2}) {
            CHECK(std::fabs(knock[i] - knock[1]) < 0.05f);
            CHECK(std::fabs(buzz[i] - buzz[1]) < 0.05f);
            CHECK(std::fabs(shift[i] - shift[1]) < 0.04f);
        }
        CHECK(buzz[1] > 3.1f && buzz[1] < 3.3f);
    }
    {   // A drift's end, the wheel still counter-steered: the pull comes no quicker at a higher rate
        float after[3];
        for (int i = 0; i < 3; i++) {
            Drive d(RATES[i]);
            d.run(25, -0.3f, 0, -0.9f, 1);
            d.run(25, 0, 0, -0.9f, 0.1f);
            after[i] = d.out.force;
            std::printf("%d a second: 0.1 s after a drift %.3f\n", RATES[i], after[i]);
        }
        CHECK(std::fabs(after[0] - after[1]) < 0.12f && std::fabs(after[2] - after[1]) < 0.12f);
    }
    for (int hz : RATES) {   // Going up a kerb: a bump of the height, felt alike
        Drive d(hz);
        d.run(20, 0, 0, 0, 0.5f);
        double sum = 0;
        for (int i = 0; i < hz / 4; i++) {
            d.c.z = std::min(0.05f, d.c.z + 1.0f * d.c.dt);
            d.step();
            sum += std::fabs(d.m.parts.bump) * d.c.dt;
        }
        std::printf("%d a second: kerb %.4f\n", hz, sum);
        CHECK(sum > 0.002 && sum < 0.012);
    }
    {   // The game's clock counts whole milliseconds, 16, 17, 17 at 60 a second: a small kerb is as
        // strong on whichever of those steps it comes
        float least = 1, most = 0;
        for (int first = 0; first < 6; first++) {
            const float MS[] = {0.016f, 0.017f, 0.017f};
            Drive d;
            d.speed = 20;
            float peak = 0;
            for (int i = 0; i < 60; i++) {
                d.c.dt = MS[i % 3];
                if (i == 30 + first) d.c.z += 0.005f;
                d.step();
                if (i >= 30) peak = std::max(peak, std::fabs(d.m.parts.bump));
            }
            std::printf("whole ms, kerb on step %d: %.4f\n", first, peak);
            least = std::min(least, peak), most = std::max(most, peak);
        }
        CHECK(least > 0.001f && most < 1.3f * least);
    }
    for (int hz : RATES) {   // A front wheel knocked up: one kick to its side, as long at any rate
        Drive r(hz), l(hz), road(hz);
        r.run(20, 0, 0, 0, 0.5f), l.run(20, 0, 0, 0, 0.5f), road.run(20, 0, 0, 0, 0.5f);
        r.c.susp[1] = l.c.susp[0] = 4, road.c.susp[0] = 0.9f;
        r.step(), l.step(), road.step();
        CHECK(r.m.parts.kerb > 0.15f && std::fabs(r.m.parts.kerb + l.m.parts.kerb) < 0.001f && road.m.parts.kerb == 0);
        r.c.susp[1] = 0;
        float s = r.c.dt, back = 0;
        for (int i = 0; i < hz; i++) {
            r.step();
            if (r.m.parts.kerb > 0.1f) s += r.c.dt;
            back = std::min(back, r.m.parts.kerb);
        }
        std::printf("%d a second: a kerb's kick %.3f s\n", hz, s);
        CHECK(s > 0.05f && s < 0.11f && back == 0 && r.m.parts.kerb == 0);
    }
    for (int hz : RATES) {   // Sand against a road: a buzz on it only, as strong at any rate, none in the air
        Drive d(hz);
        d.run(20, 0, 0, 0, 1);
        CHECK(d.out.buzz == 0 && d.m.parts.edge == 0);
        d.ground(FfbGround::SOFT, 0.5f);
        d.run(20, 0, 0, 0, 1);
        std::printf("%d a second: sand's buzz %.3f at %.0f Hz\n", hz, d.out.buzz, d.out.buzz_hz);
        CHECK(d.out.buzz > 0.12f && d.out.buzz < 0.2f && std::fabs(d.m.parts.edge) < 0.001f);
        d.c.ground[1] = d.c.ground[3] = FfbGround::ROAD;    // (the left wheels on it: pulled left)
        d.run(20, 0, 0, 0, 1);
        CHECK(d.m.parts.edge < -0.05f && d.out.buzz > 0.05f && d.out.buzz < 0.1f);
        d.ground(FfbGround::AIR, 0);
        d.run(20, 0, 0, 0, 1);
        CHECK(d.out.buzz < 0.001f);
    }
    {   // The buzz as the wheel gets it, every 4 ms: both ways about the force, and room kept for it
        FfbBuzz b;
        FfbOut o;
        o.force = 1, o.buzz = 0.2f, o.buzz_hz = 25;
        float low = 2, high = -2, last = 0;
        int rises = 0;
        for (int i = 0; i < 1000; i++) {
            const float f = b.add(o, i * 0.004) - 0.8f;
            rises += last <= 0 && f > 0, last = f;
            low = std::min(low, f), high = std::max(high, f);
        }
        std::printf("buzz %.2f to %.2f, %d in 4 s\n", low, high, rises);
        CHECK(low < -0.18f && high > 0.18f && high < 0.201f && rises >= 99 && rises <= 101);
    }
    {   // A scrape along the wall on the right: to the left until its end; one that ends as
        // another begins goes on
        Drive d;
        d.run(25, 0, 0, 0, 0.5f);
        d.ev.scrape_on = true, d.ev.scrape = 0.5f, d.ev.scrape_side = 1;
        d.run(25, 0, 0, 0, 1);
        const float one = d.m.parts.impact;
        d.ev.scrape_off = d.ev.scrape_on = true, d.ev.scrape = 0.5f, d.ev.scrape_side = 1;
        d.run(25, 0, 0, 0, 1);
        const float next = d.m.parts.impact;
        d.ev.scrape_off = true;
        d.run(25, 0, 0, 0, 1);
        std::printf("scrape %.3f, the next %.3f, over %.3f\n", one, next, d.m.parts.impact);
        CHECK(one < -0.02f && next < -0.02f && d.m.parts.impact == 0);
    }
    if (g_failed) std::printf("%d FAILED\n", g_failed);
    else std::printf("ffb_model: all passed\n");
    return g_failed ? 1 : 0;
}
