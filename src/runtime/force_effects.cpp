#include "force_effects.h"

#include <algorithm>
#include <cmath>
#include <mutex>

namespace {

struct Playing {
    ForceEffect effect;
    float direction = 0;
    bool on = false, begins = false;    // begins: from the next time it is asked for
    double from = 0, last = 0, phase = 0;   // phase: of its wave, 0..1. It goes on by itself, so that a
                                            // surface whose period changes all the time does not jump
};
std::mutex g_lock;
Playing g_playing[(int)Force::COUNT];
float g_spring;

bool over(const ForceEffect& e, double t) { return e.length >= 0 && t >= e.length; }

// How strong it is at t, whatever its wave
float envelope(const ForceEffect& e, double t) {
    if (t < 0 || over(e, t)) return 0;
    if (t < e.attack) return e.attack_level + (e.magnitude - e.attack_level) * float(t / e.attack);
    double left = e.length - t;
    if (e.length >= 0 && left < e.fade) return e.fade_level + (e.magnitude - e.fade_level) * float(left / e.fade);
    return e.magnitude;
}

float wave(const ForceEffect& e, double phase) {
    if (e.wave == ForceEffect::CONSTANT) return 1;
    if (e.wave == ForceEffect::SQUARE) return phase < 0.5 ? 1.0f : -1.0f;
    return float(std::sin(phase * 6.283185307179586));
}

}  // namespace

void force_start(Force which, const ForceEffect& effect, float direction) {
    std::lock_guard<std::mutex> l(g_lock);
    g_playing[(int)which] = {effect, direction, true, true};
}

void force_change(Force which, const ForceEffect& effect, float direction) {
    std::lock_guard<std::mutex> l(g_lock);
    Playing& p = g_playing[(int)which];
    if (!p.on) p = {effect, direction, true, true};
    p.effect = effect;
    p.direction = direction;
}

void force_stop(Force which) {
    std::lock_guard<std::mutex> l(g_lock);
    g_playing[(int)which].on = false;
}

void force_spring(float strength) {
    std::lock_guard<std::mutex> l(g_lock);
    g_spring = std::clamp(strength, 0.0f, 1.0f);
}

void force_stop_all() {
    std::lock_guard<std::mutex> l(g_lock);
    for (Playing& p : g_playing) p.on = false;
    g_spring = 0;
}

Forces forces_at(double now) {
    std::lock_guard<std::mutex> l(g_lock);
    Forces sum;
    for (int i = 0; i < (int)Force::COUNT; i++) {
        Playing& p = g_playing[i];
        if (!p.on) continue;
        if (p.begins) p.from = p.last = now;
        p.begins = false;
        if (p.effect.period > 0) p.phase += (now - p.last) / p.effect.period;
        p.phase -= std::floor(p.phase);
        p.last = now;
        double t = now - p.from;
        if (over(p.effect, t)) { p.on = false; continue; }
        float level = sum.level[i] = envelope(p.effect, t);
        sum.force += p.direction * level * wave(p.effect, p.phase);
        sum.shake = std::max(sum.shake, level);
    }
    sum.force = std::clamp(sum.force, -1.0f, 1.0f);
    sum.shake = std::clamp(sum.shake, 0.0f, 1.0f);
    sum.spring = g_spring;
    return sum;
}
