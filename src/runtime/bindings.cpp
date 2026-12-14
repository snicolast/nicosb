#include "bindings.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#include <SDL3/SDL.h>

namespace {

constexpr double SETTLE = 0.3;      // the button that chose the row is let go first
constexpr double LISTEN_FOR = 8.0;  // then the window gives up
constexpr double SHOW_DONE = 1.1;   // a button taken: shown a moment

struct ActInfo {
    const char* key;     // in controls.ini
    const char* label;   // the row
    const char* glyph;   // the window's picture: GAS / BRAKE the pedal, HAND the hand brake, else on a button
};
const ActInfo ACT[ACT_COUNT] = {
    {"steer_left", "STEER LEFT", "<"}, {"steer_right", "STEER RIGHT", ">"}, {"accelerator", "ACCELERATOR", "GAS"},
    {"brake", "BRAKE", "BRAKE"}, {"shift_up", "SHIFT UP", "+"}, {"shift_down", "SHIFT DOWN", "-"},
    {"hand_brake", "HAND BRAKE", "HAND"}, {"view", "VIEW CHANGE", "VIEW"}, {"nitro", "NITRO", "NITRO"},
    {"horn", "HORN", "HORN"}, {"reverse", "REVERSE", "R"}};

const int PAD_DEFAULT[ACT_COUNT][BIND_SLOTS] = {
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, -1}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, -1}, {PAD_RT, -1}, {PAD_LT, -1},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, -1}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, -1},
    {SDL_GAMEPAD_BUTTON_WEST, -1}, {SDL_GAMEPAD_BUTTON_NORTH, -1},
    {SDL_GAMEPAD_BUTTON_SOUTH, -1}, {SDL_GAMEPAD_BUTTON_EAST, -1}, {SDL_GAMEPAD_BUTTON_BACK, -1}};
int g_pad[ACT_COUNT][BIND_SLOTS];
std::string g_ini;
uint64_t g_pad_held = 0;
bool g_playstation = false;   // the buttons' names as on a PlayStation pad (bind_set_playstation)

// The pause and the guide button are not given to an action
bool reserved_pad(int b) { return b == SDL_GAMEPAD_BUTTON_START || b == SDL_GAMEPAD_BUTTON_GUIDE; }

// The gamepad's: as on an Xbox pad, or as on a PlayStation pad (the buttons
// are positions, the same on every pad)
std::string pad_label(int b, bool playstation) {
    if (playstation) {
        switch (b) {
        case PAD_LT: return "L2";
        case PAD_RT: return "R2";
        case SDL_GAMEPAD_BUTTON_SOUTH: return "CROSS";
        case SDL_GAMEPAD_BUTTON_EAST: return "CIRCLE";
        case SDL_GAMEPAD_BUTTON_WEST: return "SQUARE";
        case SDL_GAMEPAD_BUTTON_NORTH: return "TRIANGLE";
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "L1";
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "R1";
        case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "L3";
        case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "R3";
        case SDL_GAMEPAD_BUTTON_BACK: return "SHARE";
        case SDL_GAMEPAD_BUTTON_START: return "OPTIONS";
        case SDL_GAMEPAD_BUTTON_MISC1: return "MIC";   // (a DualSense's; a DualShock 4 has none)
        default: break;   // the d-pad, the paddles, the touchpad: as below
        }
    }
    switch (b) {
    case PAD_LT: return "LT";
    case PAD_RT: return "RT";
    case SDL_GAMEPAD_BUTTON_SOUTH: return "A";
    case SDL_GAMEPAD_BUTTON_EAST: return "B";
    case SDL_GAMEPAD_BUTTON_WEST: return "X";
    case SDL_GAMEPAD_BUTTON_NORTH: return "Y";
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "LB";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "RB";
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "LS";
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "RS";
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return "D-PAD UP";
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "D-PAD DOWN";
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "D-PAD LEFT";
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "D-PAD RIGHT";
    case SDL_GAMEPAD_BUTTON_MISC1: return "SHARE";
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: return "P1";
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: return "P2";
    case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: return "P3";
    case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: return "P4";
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: return "TOUCHPAD";
    case SDL_GAMEPAD_BUTTON_BACK: return "BACK";
    case SDL_GAMEPAD_BUTTON_START: return "START";
    default: return "BUTTON " + std::to_string(b);
    }
}
std::string pad_label(int b) { return pad_label(b, g_playstation); }


// SDL's names (a, rightshoulder, lefttrigger...)
std::string pad_ini_name(int b) {
    if (b == PAD_LT) return SDL_GetGamepadStringForAxis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    if (b == PAD_RT) return SDL_GetGamepadStringForAxis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    const char* s = SDL_GetGamepadStringForButton(SDL_GamepadButton(b));
    return s ? s : std::to_string(b);
}

int pad_from_ini(const std::string& s) {
    SDL_GamepadAxis a = SDL_GetGamepadAxisFromString(s.c_str());
    if (a == SDL_GAMEPAD_AXIS_LEFT_TRIGGER) return PAD_LT;
    if (a == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return PAD_RT;
    SDL_GamepadButton b = SDL_GetGamepadButtonFromString(s.c_str());
    return b == SDL_GAMEPAD_BUTTON_INVALID || reserved_pad(b) ? -1 : int(b);
}

std::string trimmed(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    return s;
}

void save() {
    if (size_t cut = g_ini.find_last_of("/\\"); cut != std::string::npos) SDL_CreateDirectory(g_ini.substr(0, cut).c_str());
    FILE* f = fopen(g_ini.c_str(), "w");
    if (!f) return;
    fprintf(f,
            "; Speed Busters Native: the gamepads' buttons for the car. OPTIONS > CONTROLS sets\n"
            "; them; they can be edited here too: up to two for an action, with a comma between; empty for none; a line taken out goes back to its\n"
            "; default. START (the pause) and the guide button are kept. The left stick steers\n"
            "; too. The keyboard's keys are the game's: OPTIONS > CONTROLS there. Steering\n"
            "; wheels: wheel.ini.\n"
            "; Names: a b x y leftshoulder rightshoulder lefttrigger righttrigger back\n"
            "; leftstick rightstick dpup dpdown dpleft dpright misc1 paddle1..paddle4 touchpad\n"
            "\n[gamepad]\n");
    for (int a = 0; a < ACT_COUNT; a++) {
        fprintf(f, "%s =", ACT[a].key);
        for (int s = 0; s < BIND_SLOTS; s++)
            if (g_pad[a][s] >= 0) fprintf(f, "%s %s", s ? "," : "", pad_ini_name(g_pad[a][s]).c_str());
        fprintf(f, "\n");
    }
    fclose(f);
}

// ---- The rows and the window ----

void defaults() { std::memcpy(g_pad, PAD_DEFAULT, sizeof g_pad); }

double now_s() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::string names(const int* in) {
    std::string out;
    for (int s = 0; s < BIND_SLOTS; s++)
        if (in[s] >= 0) out += (out.empty() ? "" : " / ") + pad_label(in[s]);
    return out.empty() ? "NONE" : out;
}

struct Listen {
    bool on = false;
    int act = -1;
    double since = 0;
    std::string reject;               // a button the game keeps: said in the window, still listening
    std::string done, note;           // just taken, and what it took from
    double done_at = -1;
} g_l;

// Gives `input` to `act` alone. It leaves any other action it was on; one left
// with nothing gets what `act` had (they swap). Returns what to say about it
std::string assign(int act, int input) {
    int old[BIND_SLOTS];
    std::copy(g_pad[act], g_pad[act] + BIND_SLOTS, old);
    std::string note;
    for (int a = 0; a < ACT_COUNT; a++) {
        if (a == act) continue;
        bool had = false;
        for (int& x : g_pad[a])
            if (x == input) x = -1, had = true;
        if (!had) continue;
        std::sort(g_pad[a], g_pad[a] + BIND_SLOTS, [](int x, int y) { return (x >= 0) > (y >= 0); });   // what is left first
        std::string what = pad_label(input);
        if (g_pad[a][0] < 0) {   // left with nothing: it takes the old ones (but not `input`)
            int s = 0;
            for (int o : old)
                if (o >= 0 && o != input) g_pad[a][s++] = o;
            note = what + " was " + ACT[a].label + "'s: " + ACT[a].label + " is now " + names(g_pad[a]);
        } else {
            note = what + " was also " + ACT[a].label + "'s: " + ACT[a].label + " keeps " + names(g_pad[a]);
        }
    }
    g_pad[act][0] = input;
    for (int s = 1; s < BIND_SLOTS; s++) g_pad[act][s] = -1;
    return note;
}

// The window's time is up, or the button taken was shown long enough
void expire() {
    if (!g_l.on) return;
    double now = now_s();
    if (g_l.done_at >= 0 ? now - g_l.done_at >= SHOW_DONE : now - g_l.since >= LISTEN_FOR) g_l = Listen{};
}

}  // namespace

void bind_init(const std::string& ini) {
    g_ini = ini;
    defaults();
    FILE* f = fopen(ini.c_str(), "r");
    if (!f) {
        save();
        return;
    }
    bool gamepad = false;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        std::string l = trimmed(line);
        if (l.empty() || l[0] == ';' || l[0] == '#') continue;
        if (l[0] == '[') {
            gamepad = _stricmp(l.c_str(), "[gamepad]") == 0;
            continue;
        }
        size_t eq = l.find('=');
        if (!gamepad || eq == std::string::npos) continue;
        std::string k = trimmed(l.substr(0, eq)), v = trimmed(l.substr(eq + 1));
        for (int a = 0; a < ACT_COUNT; a++) {
            if (_stricmp(k.c_str(), ACT[a].key) != 0) continue;
            std::fill(g_pad[a], g_pad[a] + BIND_SLOTS, -1);
            int s = 0;
            size_t from = 0;
            while (from <= v.size() && s < BIND_SLOTS) {
                size_t comma = v.find(',', from);
                int code = pad_from_ini(trimmed(v.substr(from, comma == std::string::npos ? std::string::npos : comma - from)));
                if (code >= 0) g_pad[a][s++] = code;
                if (comma == std::string::npos) break;
                from = comma + 1;
            }
        }
    }
    fclose(f);
}

const int* bind_pad(int act) { return g_pad[act]; }
void bind_pad_held(uint64_t mask) { g_pad_held = mask; }

std::vector<WheelRow> bind_rows() {
    expire();
    std::vector<WheelRow> rows;
    for (int a = 0; a < ACT_COUNT; a++) {
        WheelRow r;
        r.group = "CAR CONTROLS";
        r.label = ACT[a].label;
        bool any = g_pad[a][0] >= 0 || g_pad[a][1] >= 0;
        r.value = names(g_pad[a]);
        r.hint = std::string(any ? "" : "Not set. ") + "Choose it and press the gamepad's button or trigger you want for it" +
                 (any ? "; " + pad_label(SDL_GAMEPAD_BUTTON_NORTH) + " or Delete clears it" : "") +
                 ". One taken from another action leaves it there; if that one is left with nothing they swap";
        if (a == ACT_GAS || a == ACT_BRAKE) r.hint += ". A trigger gives the pedal's travel, a button all of it";
        if (a == ACT_REVERSE) r.hint += ". With the car stopped: the accelerator then drives it, until a shift up";
        r.meter = 3;
        for (int x : g_pad[a])
            if (x >= 0 && (g_pad_held & pad_bit(x))) r.live = 1;
        rows.push_back(r);
    }
    WheelRow reset;
    reset.group = "CAR CONTROLS";
    reset.label = "RESET TO DEFAULTS";
    reset.value = std::memcmp(g_pad, PAD_DEFAULT, sizeof g_pad) ? "CHANGED" : "DEFAULT";
    reset.hint = "Choose it to put back the first buttons: the d-pad and the stick steer, " + pad_label(PAD_RT) + " and " +
                 pad_label(PAD_LT) + " are the pedals, " + pad_label(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) + " / " +
                 pad_label(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) + " shift, " + pad_label(SDL_GAMEPAD_BUTTON_SOUTH) + " is the nitro";
    rows.push_back(reset);
    return rows;
}

void bind_row_input(int row) {
    if (row < 0 || row > ACT_COUNT) return;
    if (row == ACT_COUNT) {   // RESET TO DEFAULTS
        defaults();
        save();
        printf("[controls] gamepad: the defaults\n");
        return;
    }
    g_l = Listen{};
    g_l.on = true;
    g_l.act = row;
    g_l.since = now_s();
}

void bind_row_clear(int row) {
    if (row < 0 || row >= ACT_COUNT) return;
    std::fill(g_pad[row], g_pad[row] + BIND_SLOTS, -1);
    save();
    printf("[controls] gamepad %s cleared\n", ACT[row].key);
}

bool bind_listening() {
    expire();
    return g_l.on && g_l.done_at < 0;
}
void bind_listen_cancel() { g_l = Listen{}; }
void bind_set_playstation(bool on) { g_playstation = on; }

void bind_take_pad(int input) {
    if (!g_l.on || g_l.done_at >= 0 || now_s() - g_l.since < SETTLE) return;
    if (reserved_pad(input)) {
        g_l.reject = pad_label(input) + " is kept for the game: choose another";
        return;
    }
    g_l.note = assign(g_l.act, input);
    save();
    g_l.done = std::string(ACT[g_l.act].label) + ": " + pad_label(input);
    g_l.done_at = now_s();
    printf("[controls] gamepad %s = %s%s%s\n", ACT[g_l.act].key, pad_ini_name(input).c_str(), g_l.note.empty() ? "" : "; ",
           g_l.note.c_str());
}

WheelPrompt bind_prompt() {
    expire();
    WheelPrompt p;
    if (!g_l.on) return p;
    const ActInfo& a = ACT[g_l.act];
    p.on = true;
    p.kicker = "GAMEPAD";
    p.title = a.label;
    p.glyph = a.glyph;
    p.icon = g_l.act == ACT_GAS || g_l.act == ACT_BRAKE ? WheelPrompt::PEDAL
             : g_l.act == ACT_HANDBRAKE ? WheelPrompt::HAND_BRAKE : WheelPrompt::BUTTON;
    p.action = "PRESS A BUTTON";
    p.hint = "Now: " + names(g_pad[g_l.act]) + ".  Any button or trigger. " + pad_label(SDL_GAMEPAD_BUTTON_START) +
             " cancels: it stays the pause";
    p.moving = !g_l.reject.empty() ? g_l.reject : "WAITING FOR A BUTTON...";
    p.cancel_button = "MENU";
    if (g_l.done_at >= 0) {
        p.icon = WheelPrompt::DONE;
        p.done = g_l.done;
        p.note = g_l.note;
        p.done_age = float(now_s() - g_l.done_at);
    } else {
        p.time_left = float(std::clamp(1.0 - (now_s() - g_l.since) / LISTEN_FOR, 0.0, 1.0));
    }
    return p;
}
