#include "inputs.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <conio.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#include "ffb_model.h"
#include "force_effects.h"
#include "gamepad.h"
#include "pad_rumble.h"
#include "wheel.h"

namespace {

std::thread g_thread;
std::atomic<bool> g_stop;
std::mutex g_lock;
Inputs g_inputs;
InputsHost g_host;
std::recursive_mutex g_devices;         // wheel.cpp, bindings.cpp and what is below
std::vector<std::function<void()>> g_todo;
InputsPads g_pads;
std::atomic<int> g_pad_rumble{2};
std::atomic<float> g_trigger_share{1.0f};

// SDL's drivers for wheels and pads use windows of their own on this thread
void pump_messages() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

double now_s() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) / double(f.QuadPart);
}

// Keys the game is given a press at a time, down long enough for it to see them: it
// looks at the keyboard once a frame
struct Presses {
    struct Press { int vk; double until; };
    std::vector<Press> down;
    void press(int vk) {
        for (Press& p : down)
            if (p.vk == vk) { g_host.key(vk, false); p.until = 0; }
        g_host.key(vk, true);
        down.push_back({vk, now_s() + 0.07});
    }
    void update() {
        for (size_t i = 0; i < down.size();) {
            if (down[i].until > now_s()) { i++; continue; }
            if (down[i].until > 0) g_host.key(down[i].vk, false);
            down.erase(down.begin() + (long long)i);
        }
    }
};

int menu_key(PadKey k) {
    switch (k) {
    case PadKey::Up: return VK_UP;
    case PadKey::Down: return VK_DOWN;
    case PadKey::Left: return VK_LEFT;
    case PadKey::Right: return VK_RIGHT;
    case PadKey::Accept: case PadKey::Start: return VK_RETURN;
    case PadKey::Back: return VK_ESCAPE;
    default: break;
    }
    return 0;
}

// SPB_FFB_LOG=1: what the wheel is asked for, ten times a second, with the strongest since the last
void log_forces(const Forces& f) {
    static const bool on = getenv("SPB_FFB_LOG") != nullptr;
    static double next;
    static float left, right, shake;
    if (!on) return;
    left = std::fmax(left, f.force);
    right = std::fmin(right, f.force);
    shake = std::fmax(shake, f.shake);
    if (now_s() < next) return;
    next = now_s() + 0.1;
    if (left > 0 || right < 0 || f.spring > 0)
        printf("[ffb] force %+.2f to %+.2f, shake %.2f, spring %.2f\n", right, left, shake, f.spring);
    left = right = shake = 0;
}

void run(std::string save) {
    Gamepads pads;
    if (!pads.init(save)) return;
    Presses presses;
    bool view_was = false;
    double next_rumble = 0;
    FfbBuzz buzz;                       // ENHANCED's loose ground
    int gear = -1;                      // (the wheel gives it when the stick moves)
    while (!g_stop) {
        pump_messages();
        std::unique_lock<std::recursive_mutex> devices(g_devices);
        for (auto& f : g_todo) f();
        g_todo.clear();
        bool ours = g_host.menu(), menu = ours || !g_host.driving();
        Forces f = forces_at(now_s());
        // FFB MODE ENHANCED: the model's force while it runs (a race being driven), for the
        // wheel (one that only rumbles keeps half of the game's own shake, as SR2); the game's
        // effects still go to the pads (pad_rumble.cpp, from forces_at)
        if (FfbOut m; wheel_ffb_enhanced() && ffb_model_latest(m)) {
            f.force = -buzz.add(m, now_s()), f.shake = std::fmax(0.5f * f.shake, m.shake), f.spring = 0;     // (wheel_set_force's + is to the left)
            wheel_set_damper_load(m.load);
        } else
            wheel_set_damper_load(1.0f);
        wheel_set_force(f.force, f.shake);
        wheel_set_spring(f.spring);
        log_forces(f);
        pads.poll(g_pad_rumble, g_host.active(), menu);
        g_pads.names.clear();
        for (int i = 0; i < Gamepads::MAX; i++)
            if (pads.pad(i).connected) g_pads.names.push_back(pads.pad(i).name);
        g_pads.playstation = pads.menu_pad_playstation();
        Inputs in;
        bool view = false, pause = false;
        // The wheel and the first pad connected drive, the stronger of the two
        if (const WheelState& w = wheel_state(); w.connected) {
            in = {true, w.steer, w.gas, w.brake, w.shift_up, w.shift_down, w.handbrake, w.nitro, w.horn, w.reverse};
            if (w.gear >= 0) gear = w.gear;
            in.gear = gear;
            view = w.view;
            pause = w.start;
        }
        for (int i = 0, drivers = 0; i < Gamepads::MAX; i++) {
            const PadState& p = pads.pad(i);
            if (!p.connected) continue;
            pause |= p.start;           // on any pad
            if (drivers++) continue;
            in.connected = true;
            if (std::fabs(p.steer) > std::fabs(in.steer)) in.steer = p.steer;
            in.gas = std::fmax(in.gas, p.gas);
            in.brake = std::fmax(in.brake, p.brake);
            in.shift_up |= p.shift_up;
            in.shift_down |= p.shift_down;
            in.handbrake |= p.handbrake;
            in.nitro |= p.nitro;
            in.horn |= p.horn;
            in.reverse |= p.reverse;
            view |= p.view;
            // A new one 60 times a second, as Sega Rally 2 Native's; each lasts a little longer
            if (g_host.active() && !menu && now_s() >= next_rumble) {
                next_rumble = now_s() + 1 / 60.0;
                PadMotors m = pad_rumble(f, p.gas, p.brake);
                float share = g_trigger_share;
                if (m.low > 0.08f || m.high > 0.08f) pads.rumble(i, m.low, m.high, 60);
                if (m.left * share > 0.05f || m.right * share > 0.05f) pads.rumble_triggers(i, m.left * share, m.right * share, 60);
            }
        }
        std::vector<PadKey> keys = pads.take_keys();
        devices.unlock();
        { std::lock_guard<std::mutex> l(g_lock); g_inputs = in; }
        if (ours) {                     // the game, which stands still, is told of nothing
            for (PadKey k : keys) g_host.menu_key(k);
            Sleep(4);
            continue;
        }
        // The view and the pause are keys in the game and nothing else (F2, Esc)
        if (view != view_was) g_host.key(VK_F2, view);
        view_was = view;
        if (pause && !g_host.pause()) presses.press(VK_ESCAPE);
        // Where the car is not driven (GAME OVER, the race's own menus, the game's pages) the pads
        // are the menus' and START would be Enter in the game: it asks for our pause first
        for (PadKey k : keys)
            if (k == PadKey::Start && g_host.pause()) continue;
            else if (int vk = menu_key(k)) presses.press(vk);
        presses.update();
        Sleep(4);
    }
    pads.shutdown();
}

void put(const char* s) { printf("%s\n", s); }

}  // namespace

void inputs_start(const std::string& save, const InputsHost& host) {
    g_host = host;
    g_stop = false;
    g_thread = std::thread(run, save);
}

void inputs_stop() {
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
}

Inputs inputs_now() {
    std::lock_guard<std::mutex> l(g_lock);
    return g_inputs;
}

void inputs_rumble(int vibration, float trigger_share) {
    g_pad_rumble = vibration;
    g_trigger_share = trigger_share;
}

std::unique_lock<std::recursive_mutex> inputs_lock() { return std::unique_lock<std::recursive_mutex>(g_devices); }
void inputs_do(std::function<void()> f) {
    auto l = inputs_lock();
    g_todo.push_back(std::move(f));
}
InputsPads inputs_pads() {
    auto l = inputs_lock();
    return g_pads;
}

int wheel_setup_console(const std::string& save) {
    Gamepads pads;
    if (!pads.init(save)) return 2;
    // the devices arrive in the first polls
    for (int i = 0; i < 100; i++) {
        pump_messages();
        pads.poll(0, true, true);
        Sleep(5);
    }
    wheel_setup_start(true);
    std::string shown;
    while (wheel_listening()) {
        pump_messages();
        pads.poll(0, true, true);
        pads.take_keys();
        WheelPrompt p = wheel_prompt();
        // each thing to say, once; what is moving changes all the time and is not said
        std::string now = p.title + p.action + p.done;
        for (const std::string& l : p.lines) now += l;
        if (p.on && now != shown) {
            shown = now;
            if (p.done_age >= 0) {
                printf("    %s\n", p.done.c_str());
                if (!p.note.empty()) printf("    (%s)\n", p.note.c_str());
            } else {
                put("");
                if (p.steps) printf("%d/%d  ", p.step, p.steps);
                printf("%s: %s\n", p.title.c_str(), p.action.c_str());
                if (!p.hint.empty()) printf("    %s\n", p.hint.c_str());
                for (const std::string& l : p.lines) printf("      %s\n", l.c_str());
                if (p.choices.size() == 1) printf("    [Enter] %s   [Esc] stop\n", p.choices[0].c_str());
                else
                    for (size_t i = 0; i < p.choices.size(); i++) printf("    [%d] %s\n", int(i) + 1, p.choices[i].c_str());
            }
            fflush(stdout);
        }
        if (_kbhit()) {
            int k = _getch();
            if (k == 27) wheel_listen_cancel();
            else if (k == 13 && p.choices.size() <= 1) wheel_prompt_choose(0);
            else if (k >= '1' && k < '1' + int(p.choices.size())) wheel_prompt_choose(k - '1');
        }
        Sleep(5);
    }
    pads.shutdown();
    return 0;
}
