// See menu_host.h. What Sega Rally 2 Native's app.cpp does for the same menus.
#include "menu_host.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include "video.h"
#include "window.h"

#include <windowsx.h>

#include "achievement_toast.h"
#include "bindings.h"
#include "clock.h"
#include "frontend.h"
#include "game_files.h"
#include "gamepad.h"
#include "guest.h"
#include "inputs.h"
#include "player_records.h"
#include "stats.h"
#include "texture_pack.h"
#include "wheel.h"
#include "winapi.h"

namespace spb {
namespace {

using Action = Frontend::Action;
using Screen = Frontend::Screen;

Frontend g_ui;                          // the window's thread's; LOADING's while that one runs
std::string g_ini;
bool g_ready, g_vulkan;
std::atomic<bool> g_on;                 // our loop has the window
std::atomic<bool> g_loading, g_loader_run;
std::atomic<bool> g_wanted;             // the pause was asked for
bool g_wanted_pad;
bool g_leave, g_play, g_to_main;        // what the loop ends with
bool g_chosen;                          // a mode was, and the game is not told yet
std::atomic<bool> g_main_drawn;         // the game's last picture is its main page
std::atomic<double> g_chosen_at = -1;   // when it was told, -1 once it left its main page
std::vector<std::string> g_saved;       // the championships to load, as g_ui.saved_games shows them
std::atomic<bool> g_restart;
bool g_sizing;                          // the player moves the window's border: Windows has a loop of its own
double g_resized_at;
bool g_pad;                             // a gamepad drives the menus
std::wstring g_fonts;                   // the folder of the menus' fonts
std::atomic<int> g_volume = 10;         // VOLUME, for the notice's chime
bool g_held[256];                       // keys pressed in our menu and still down when it closes
std::thread g_loader;

std::mutex g_keys_mutex;
std::vector<PadKey> g_keys;

constexpr UINT PAUSE = WM_APP + 2;      // START on a pad

// SPB_MENU_KEYS="40,13,27": those keys, one every 20 pictures, for the tests ("cX/Y" a click there;
// "w" waits a turn)
const char* g_script = std::getenv("SPB_MENU_KEYS");
int g_script_wait;
// SPB_MENU_DUMP=path: the window's picture there as a .bmp, every 30 pictures
const char* g_dump = std::getenv("SPB_MENU_DUMP");

void save_settings() {
    if (!g_ui.settings.save(g_ini)) std::printf("menu: could not write %s\n", g_ini.c_str());
}

// Latin-1: the degree sign
std::wstring wide(const std::string& s) {
    std::wstring w;
    for (char c : s) w += (wchar_t)(unsigned char)c;
    return w;
}
std::wstring from_utf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

// ---- what the menus show -------------------------------------------------------------
bool differs(float a, float b, float by) { return std::fabs(a - b) > by; }

// Takes the rows: whether they changed, or only what their controls read now
void take_rows(const std::vector<WheelRow>& rows, std::vector<Frontend::WheelLine>& shown, bool on_screen) {
    std::vector<Frontend::WheelLine> lines;
    for (const WheelRow& r : rows)
        lines.push_back({wide(r.group), wide(r.label), wide(r.value), wide(r.hint), r.fill, r.meter, r.live});
    bool changed = lines != shown, moved = changed;
    for (size_t i = 0; !moved && i < lines.size(); i++) moved = differs(lines[i].live, shown[i].live, 0.01f);
    if (!moved) return;
    shown = lines;
    if (changed || on_screen) g_ui.invalidate();
}

void update_controls() {
    auto lock = inputs_lock();
    InputsPads pads = inputs_pads();
    std::wstring names;
    for (const std::string& n : pads.names) names += (names.empty() ? L"" : L", ") + from_utf8(n);
    if (const WheelState& w = wheel_state(); w.connected) names += (names.empty() ? L"" : L", ") + from_utf8(w.name);
    int style = g_ui.settings.button_prompts;
    bool ps = style == 2 || (style == 0 && pads.playstation);
    if (ps != g_ui.pad_playstation) bind_set_playstation(ps);
    if (names != g_ui.gamepads || ps != g_ui.pad_playstation || g_pad != g_ui.pad_prompts) {
        g_ui.gamepads = names;
        g_ui.pad_playstation = ps;
        g_ui.pad_prompts = g_pad;
        g_ui.invalidate();
    }
    take_rows(bind_rows(), g_ui.bind_lines, g_ui.showing_controls());
    take_rows(wheel_rows(), g_ui.wheel_lines, g_ui.showing_wheel());
    // The window over CONTROLS or WHEEL (one of them listening, WHEEL SETUP): drawn again
    // every time while it is up, for its moving pictures
    WheelPrompt b = bind_prompt(), p = b.on ? b : wheel_prompt();
    Frontend::WheelPromptView& view = g_ui.wheel_prompt;
    if (p.on || view.on) {
        Frontend::WheelPromptView v;
        v.on = p.on;
        v.icon = (int)p.icon;
        v.kicker = wide(p.kicker), v.title = wide(p.title), v.action = wide(p.action), v.hint = wide(p.hint);
        v.glyph = wide(p.glyph), v.moving = wide(p.moving), v.done = wide(p.done), v.note = wide(p.note);
        v.gear = p.gear, v.step = p.step, v.steps = p.steps;
        v.progress = p.progress, v.time_left = p.time_left, v.done_age = p.done_age;
        for (const std::string& l : p.lines) v.lines.push_back(wide(l));
        for (const std::string& c : p.choices) v.choices.push_back(wide(c));
        v.cancel_button = wide(p.cancel_button);
        if (v.title != view.title || v.action != view.action || v.choices != view.choices) g_ui.wheel_choice = 0;
        view = v;
        g_ui.invalidate();
    }
    const WheelLive& l = wheel_live();
    Frontend::WheelLive& s = g_ui.wheel_live;
    if (l.on != s.on || l.gear != s.gear || differs(l.steer, s.steer, 0.004f) || differs(l.gas, s.gas, 0.01f) ||
        differs(l.brake, s.brake, 0.01f) || differs(l.handbrake, s.handbrake, 0.01f)) {
        s = {l.on, l.steer, l.gas, l.brake, l.handbrake, l.gear};
        if (g_ui.showing_wheel()) g_ui.invalidate();
    }
}

void picture_settings();

void update_window() {
    RECT c = {};
    GetClientRect(window_handle(), &c);
    SIZE d = window_desktop();
    if (c.right != g_ui.client_w || c.bottom != g_ui.client_h || d.cx != g_ui.desktop_w || d.cy != g_ui.desktop_h) {
        g_ui.client_w = c.right, g_ui.client_h = c.bottom;
        g_ui.desktop_w = d.cx, g_ui.desktop_h = d.cy;
        g_ui.invalidate();
    }
    if (int hz = window_refresh(); hz != g_ui.refresh_hz) {   // (MAX FPS MONITOR; another monitor)
        g_ui.refresh_hz = hz;
        picture_settings();
        g_ui.invalidate();
    }
    if (window_fullscreen() != (g_ui.settings.display_mode == 1)) {     // Alt+Enter
        g_ui.settings.display_mode = window_fullscreen();
        save_settings();
        g_ui.invalidate();
    }
}

// ---- drawing -----------------------------------------------------------------------------
std::vector<uint32_t> g_px;

void dump_bmp(const unsigned* px, int w, int h) {
    FILE* f = std::fopen(g_dump, "wb");
    if (!f) return;
    BITMAPFILEHEADER fh = {0x4d42, (DWORD)(54 + w * h * 4), 0, 0, 54};
    BITMAPINFOHEADER ih = {sizeof ih, w, -h, 1, 32, BI_RGB};
    std::fwrite(&fh, sizeof fh, 1, f);
    std::fwrite(&ih, sizeof ih, 1, f);
    std::fwrite(px, 4, (size_t)w * h, f);
    std::fclose(f);
}

void (*g_shown)();                          // menu_shown's: once the first picture is out

void draw() {
    static int pictures;
    RECT c = {};
    GetClientRect(window_handle(), &c);
    if (IsIconic(window_handle()) || c.right <= 0 || c.bottom <= 0) {
        Sleep(16);
        return;
    }
    LARGE_INTEGER hz, from, to;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&from);
    bool changed = g_ui.draw(c.right, c.bottom, g_px);
    int backdrop = g_ui.motion_backdrop();
    {
        std::lock_guard<std::recursive_mutex> lock(video_lock());
        if (backdrop >= 0) {
            static bool sent[VKP_BACKDROPS];
            const uint32_t* px = nullptr;
            int w = 0, h = 0;
            if (!sent[backdrop]) {
                g_ui.backdrop_pixels(backdrop, px, w, h);
                if (px) vkp_ui_backdrop(backdrop, px, w, h, 0);
                sent[backdrop] = true;
            }
        }
        if (changed) vkp_ui_image(g_px.data(), c.right, c.bottom);
        if (g_dump && ++pictures % 30 == 0) vkp_read_next(dump_bmp);
        vkp_present_ui(backdrop, g_ui.over_game() && g_ui.pause_blur, (float)std::fmod(qpc_seconds(), 7200.0));
    }
    if (auto shown = g_shown) g_shown = nullptr, boot_log("first picture"), video_wait_over(), shown();
    // (the monitor's refresh paces it; a window nobody sees may not wait for one)
    QueryPerformanceCounter(&to);
    if ((to.QuadPart - from.QuadPart) * 1000 < 3 * hz.QuadPart) Sleep(4);
}

// ---- keys, the mouse ---------------------------------------------------------------------------
void pad_keys() {
    std::vector<PadKey> keys;
    {
        std::lock_guard<std::mutex> lock(g_keys_mutex);
        keys.swap(g_keys);
    }
    static const int VK[] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_RETURN, VK_ESCAPE, VK_RETURN, 'Q', 'E', 'G'};
    for (PadKey k : keys) {
        g_pad = true;
        // START goes back to the game from the pause
        g_ui.key(k == PadKey::Start && g_ui.screen() == Screen::Pause ? VK_ESCAPE : VK[(int)k]);
    }
}

void script_keys() {
    if (!g_script || !*g_script || ++g_script_wait % 20) return;
    int x = 0, y = 0, n = 0;
    if (*g_script == 'c' && std::sscanf(g_script, "c%d/%d%n", &x, &y, &n) == 2) g_ui.click(x, y);
    else if (*g_script == 'w') n = 1;
    else if (std::sscanf(g_script, "%d%n", &x, &n) == 1) g_ui.key(x);
    g_script += n;
    if (*g_script == ',') g_script++;
    else g_script = nullptr;
}

// The window's messages, before the game's procedure (window.h)
bool on_window(UINT m, WPARAM w, LPARAM l, LRESULT* r) {
    *r = 0;
    if (!g_on) {
        if (m == WM_KEYUP && w < 256 && g_held[w]) {    // let go of after it did its work in our menu
            g_held[w] = false;
            return true;
        }
        if (m == PAUSE) {
            g_wanted = g_wanted_pad = true;
            return true;
        }
        if (g_loading && !g_ui.original)                // the game's main page is under LOADING
            switch (m) {
            case WM_KEYDOWN: case WM_CHAR: case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP:
            case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP: return true;
            }
        if (m != WM_KEYDOWN) return false;
        bool again = (l & 0x40000000) != 0;
        if (w == VK_F9) {                               // the frame, for a bug seen (winapi_d3d.cpp)
            if (!again) d3d_snap();
            return true;
        }
        if (w < 256 && g_held[w] && again) return true;
        if (w == VK_F1 || (w == VK_ESCAPE && race_on())) {   // (1998 ORIGINAL too: RACE MENU is the game's own pause)
            if (!again && !g_loading) g_wanted = true;
            g_held[w] = true;
            return true;
        }
        return false;
    }
    switch (m) {
    case WM_KEYDOWN:
        if (w < 256) g_held[w] = true;
        g_pad = false;
        g_ui.key(w == VK_F1 && g_ui.screen() == Screen::Pause ? VK_ESCAPE : (int)w);
        return true;
    case WM_KEYUP:
        if (w < 256) g_held[w] = false;
        return true;
    case WM_CHAR: g_ui.character((wchar_t)w); return true;
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONDOWN: case WM_MBUTTONUP: return true;
    case WM_MOUSEMOVE: {
        // Windows also sends it when nothing moved (the window did, or the pointer changed): those
        // must not take the choice from the pad. None either for a moment after a resize
        static POINT last = {LONG_MIN, LONG_MIN};
        POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)}, s = p;
        ClientToScreen(window_handle(), &s);
        bool moved = s.x != last.x || s.y != last.y;
        last = s;
        if (!moved || qpc_seconds() - g_resized_at < 0.3) return true;
        g_pad = false;
        g_ui.mouse_move(p.x, p.y);
        return true;
    }
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: g_ui.click(GET_X_LPARAM(l), GET_Y_LPARAM(l)); return true;
    case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: g_ui.key(VK_ESCAPE); return true;       // back
    case WM_MOUSEWHEEL: {
        POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(window_handle(), &p);
        g_ui.wheel(p.x, p.y, GET_WHEEL_DELTA_WPARAM(w));
        return true;
    }
    case WM_CLOSE: g_leave = true; return true;
    case WM_ENTERSIZEMOVE: g_sizing = true; break;
    case WM_EXITSIZEMOVE: g_sizing = false; break;
    case WM_SIZE:
        g_resized_at = qpc_seconds();
        if (g_sizing) draw();
        break;
    case WM_SYSCOMMAND:
        switch (w & 0xfff0) {
        case SC_KEYMENU: case SC_SCREENSAVE: case SC_MONITORPOWER: return true;         // (as in the game)
        }
        break;
    // The game would act on these, and wait for its threads, which stand still. It is in front
    // again when the menu closes, as it was
    case WM_TIMER: return true;
    case WM_ACTIVATE: case WM_SETFOCUS: case WM_KILLFOCUS: case WM_COMMAND: break;
    default: return false;                  // its own go on to it
    }
    *r = DefWindowProcW(window_handle(), m, w, l);
    return true;
}

// ---- what the game is told --------------------------------------------------------------------
// 0..10 as the game's 0..255, its own value where ours is the original's
int volume_255(int v, int original, int original_255) { return v == original ? original_255 : v * 255 / 10; }

void tell_settings() {
    const FrontendSettings& s = g_ui.settings;
    GameSettings g = {s.player, s.gears == 1, s.units == 1, volume_255(s.music, 10, 255), volume_255(s.effects, 7, 180),
                      volume_255(s.engine, 3, 70)};
    menus_do([g] {
        game_settings(g);
        return true;
    });
}

void main_menu() {
    g_saved = game_saved();
    g_ui.saved_games.clear();
    for (const std::string& name : g_saved) g_ui.saved_games.push_back(from_1252(name));
    g_ui.driving = false;
    g_ui.records = stats_view();
    player_records(g_ui.settings.player, g_ui.records.stats);   // (what the game itself has kept, from before too)
}

// ---- the loop --------------------------------------------------------------------------------
void controls_do(void (*f)(int, int), int a, int b) { inputs_do([=] { f(a, b); }); }

// RENDER SCALE and ANTI-ALIASING, from the next frame of the game on; 1998 ORIGINAL has neither
void picture_settings() {
    const FrontendSettings& s = g_ui.settings;
    std::lock_guard<std::recursive_mutex> lock(video_lock());
    vkp_set_supersample(g_ui.original ? 1.0f : (float)s.render_scale / 100.0f);
    vkp_set_msaa(g_ui.original || s.aa != 0 ? 1 : s.msaa);
    vkp_set_fxaa(!g_ui.original && s.aa == 7);
    // HDR LIGHTING, BLOOM and AMBIENT OCCLUSION. BLOOM gentler than Sega Rally 2 Native's (0.6, 1, 1.6):
    // at its MEDIUM the car had a soft halo here, like ghosting, and HIGH was far too strong (Sergi, 2026-12-11)
    static const float BLOOM_STRENGTH[4] = {0.0f, 0.3f, 0.6f, 1.0f};
    vkp_set_post(!g_ui.original && s.hdr, g_ui.original ? 0.0f : BLOOM_STRENGTH[std::clamp(s.bloom, 0, 3)],
                 !g_ui.original && s.ao);
    // SHARPEN: LOW is Sega Rally 2 Native's (0.5); it was still softer than the original, which draws its
    // textures without mipmaps (Sergi, 2026-12-11), so MEDIUM and HIGH sharpen more and also take the
    // textures' mipmaps half a level and a level nearer (with ANISOTROPIC FILTER)
    static const float SHARPEN_AMOUNT[4] = {0.0f, 0.5f, 1.0f, 1.0f}, SHARPEN_LOD[4] = {0.0f, 0.0f, -0.5f, -1.0f};
    const int sharpen = g_ui.original ? 0 : std::clamp(s.sharpen, 0, 3);
    vkp_set_sharpen(SHARPEN_AMOUNT[sharpen], SHARPEN_LOD[sharpen]);
    vkp_set_aniso(g_ui.original ? 0 : s.aniso);
    // VSYNC and MAX FPS (MONITOR: the refreshes do it with VSYNC; without, our limit at their rate)
    vkp_set_vsync(g_ui.original ? 1 : s.vsync);
    // SYNC TO MONITOR with VSYNC ON: the game's frame clock keeps the pace (MAX FPS in it)
    bool sync = !g_ui.original && s.sync_monitor && s.vsync == 1;
    modules_sync_monitor(sync ? s.sync_every(g_ui.refresh_hz) : 0, window_refresh_period());
    // Pictures waiting for the screen: SYNC TO MONITOR the fewest (SPB_QUEUE=N to try others)
    vkp_set_queue(std::getenv("SPB_QUEUE") ? atoi(std::getenv("SPB_QUEUE")) : g_ui.original ? 0 : sync ? 1 : 2,
                  window_refresh_period());
    d3d_frame_rate(g_ui.original || sync || s.max_fps < 0 ? 0 : s.max_fps > 0 ? s.max_fps : s.vsync ? 0 : g_ui.refresh_hz);
    d3d_wide(g_ui.original ? -1 : s.aspect > 0);   // (1998 ORIGINAL: as its SPB.ini says)
    d3d_shape(g_ui.original ? 16.0f / 9.0f : FrontendSettings::aspect_ratio(s.aspect), s.hud_43, !g_ui.original,
              g_ui.original ? 1.0f : FrontendSettings::HUD_SIZES[std::clamp(s.hud_size, 0, 3)]);
    texture_pack_hud(!g_ui.original && s.hd_hud);
    modules_wheels_back(!g_ui.original);            // (1998 ORIGINAL: those an opponent lost and could not pay stay lost)
    modules_cars_on_road(!g_ui.original);           // (1998 ORIGINAL: a few centimetres over it)
    modules_game_over_menu(!g_ui.original);         // (1998 ORIGINAL: waits for Esc, and does not say so)
    d3d_cursor_on_top(!g_ui.original);              // (1998 ORIGINAL: behind the selection screens' car and track)
    // SUN and SUN SHADOWS: how much of the light the shade takes, and where the sun is (degrees round
    // from the world's x and up from the ground), and how much of the light the shade took the open sky
    // gives back (tl.frag). SPB_SUN="strength,azimuth,elevation,sky" to try others
    float sun[4] = {0.5f, 135.0f, 40.0f, 0.4f};
    if (const char* e = std::getenv("SPB_SUN")) sscanf(e, "%f,%f,%f,%f", &sun[0], &sun[1], &sun[2], &sun[3]);
    vkp_set_sun(!g_ui.original && s.sun, !g_ui.original && s.shadows, sun[0], sun[1], sun[2], sun[3]);
    modules_sun_shadows(!g_ui.original && s.shadows);
}

void act(Action a) {
    switch (a) {
    case Action::Play:
        g_play = g_chosen = true;
        game_all_tracks(g_ui.debug_all_tracks);
        if (g_ui.debug_all_tracks) stats_unlock_cheat();
        break;
    case Action::Resume: g_ui.open(Screen::None); break;
    case Action::RaceMenu:
        // A press of Esc in the game, which looks at the keyboard once a frame (as inputs.cpp's)
        g_ui.open(Screen::None);
        window_press(VK_ESCAPE, true);
        std::thread([] {
            Sleep(70);
            window_press(VK_ESCAPE, false);
        }).detach();
        break;
    case Action::Quit: g_leave = true; break;
    case Action::QuitToMenu:
        // From the game's menus to its main page, and so to ours; a race only ends with the program
        if (g_ui.driving) g_restart = g_leave = true;
        else g_to_main = true;
        g_ui.open(Screen::None);
        break;
    case Action::Restart: g_restart = g_leave = true; break;
    case Action::SettingsChanged:
        sound_volume((float)(g_volume = g_ui.settings.volume) / 10.0f);
        inputs_rumble(g_ui.settings.vibration, (float)g_ui.settings.trigger_rumble / 100.0f);
        picture_settings();
        save_settings();
        break;
    case Action::DisplayChanged:
        window_mode(g_ui.settings.display_mode == 1, g_ui.settings.res_w, g_ui.settings.res_h);
        save_settings();
        break;
    case Action::WheelRow: controls_do([](int r, int d) { wheel_row_input(r, d); }, g_ui.wheel_row, g_ui.wheel_dir); break;
    case Action::WheelClear: controls_do([](int r, int) { wheel_row_clear(r); }, g_ui.wheel_row, 0); break;
    case Action::WheelChoose: controls_do([](int c, int) { wheel_prompt_choose(c); }, g_ui.wheel_choice, 0); break;
    case Action::WheelCancel:
        inputs_do([] {
            if (bind_listening()) bind_listen_cancel();
            else wheel_listen_cancel();
        });
        break;
    case Action::BindRow: controls_do([](int r, int) { bind_row_input(r); }, g_ui.bind_row, 0); break;
    case Action::BindClear: controls_do([](int r, int) { bind_row_clear(r); }, g_ui.bind_row, 0); break;
    case Action::None: break;
    }
}

// Until the menus close, PLAY, or the player leaves
void loop() {
    g_leave = g_play = g_to_main = false;
    g_on = true;
    while (!g_leave && !g_play && g_ui.active()) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                g_leave = true;
                PostQuitMessage((int)m.wParam);
                break;
            }
            TranslateMessage(&m);               // (the player's name)
            DispatchMessageW(&m);
        }
        if (WaitForSingleObject(guest_stop_event(), 0) == WAIT_OBJECT_0) break;
        pad_keys();
        script_keys();
        for (Action a : g_ui.take_actions()) act(a);
        // MENU MUSIC: from here on, until a race (not over the logo video, which has its own sound)
        sound_menu_music(!g_ui.original && g_ui.settings.menu_music && !g_ui.splash(), volume_255(g_ui.settings.music, 10, 255));
        update_window();                    // (after MODE is done: it takes what the window is)
        update_controls();
        window_menu_cursor(!g_pad && !g_ui.splash());
        if (g_ui.active()) draw();
    }
    inputs_do([] {
        if (bind_listening()) bind_listen_cancel();
        if (wheel_listening()) wheel_listen_cancel();
    });
    g_on = false;
    window_menu_cursor(-1);
}

void loader() {
    while (g_loader_run) {
        draw();
        Sleep(1);                           // (the game's engine wants the renderer too)
    }
}

void start_loading() {
    if (g_loading) return;
    g_ui.open(Screen::Main);
    g_ui.starting = true;
    g_ui.invalidate();
    g_loading = g_loader_run = true;
    g_loader = std::thread(loader);
}

// The game is at its main page: told the mode chosen, or our main menu comes up for one
void at_main_page() {
    if (g_chosen_at >= 0 && qpc_seconds() - g_chosen_at < 5) return;    // it is on its way
    if (!g_chosen) {
        menu_loading_end();
        window_release_keys();
        guest_freeze(true);
        main_menu();
        g_ui.open(Screen::Main);
        loop();
        if (g_leave) guest_stop(true, g_restart ? "back to our menu" : "the player left");
        guest_freeze(false);
        if (g_play) start_loading();
    }
    if (g_chosen) {
        g_chosen = false;
        tell_settings();
        int saved = g_ui.play_saved;
        std::string name = saved >= 0 && saved < (int)g_saved.size() ? g_saved[(size_t)saved] : "";
        GameMode mode = (GameMode)g_ui.play_mode;
        menus_do([mode, name] {
            if (!game_main_page()) return true;
            if (!game_main_ready()) return false;
            game_mode(mode, name);
            return true;
        });
        g_chosen_at = qpc_seconds();
    }
    guest_check_stop();
}

}  // namespace

bool menu_init(const std::string& save, const std::string& root, bool wait) {
    g_ini = save + "/settings.ini";
    std::error_code ec;
    std::filesystem::create_directories(save, ec);
    g_ui.settings.load(g_ini);
    g_ui.original = g_ui.settings.experience == 1;
    if (!window_create(L"Speed Busters", nullptr)) return false;
    // "Not responding" over the game while its first thread loads would hide LOADING
    DisableProcessWindowsGhosting();
    window_menu_hook(on_window);
    g_ui.resolutions = window_modes();
    // A size that is not of the list any more: the usual one
    if (g_ui.settings.res_w && std::find(g_ui.resolutions.begin(), g_ui.resolutions.end(),
                                         std::pair<int, int>(g_ui.settings.res_w, g_ui.settings.res_h)) == g_ui.resolutions.end())
        g_ui.settings.res_w = g_ui.settings.res_h = 0;
    // (the first size it is given: at most 16:9, as Sega Rally 2 Native's)
    window_shape(!g_ui.original && g_ui.settings.aspect ? 16.0f / 9.0f : 4.0f / 3.0f);
    window_mode(g_ui.settings.display_mode == 1, g_ui.settings.res_w, g_ui.settings.res_h);
    sound_volume((float)(g_volume = g_ui.settings.volume) / 10.0f);
    inputs_rumble(g_ui.settings.vibration, (float)g_ui.settings.trigger_rumble / 100.0f);
    g_ui.refresh_hz = window_refresh();
    picture_settings();
    window_show(true);
    boot_log("window");
    // (Sega Rally 2 Native's file: the pipelines compiled, kept for the next run)
    if (!video_start((save + "/pipeline_cache.bin").c_str())) {
        std::printf("Vulkan does not work on this PC: a graphics driver with Vulkan 1.1 is needed\n");
        return false;
    }
    boot_log("Vulkan");
    {
        // The logo as our menus have it: your own in third_party/menu/ first
        std::vector<uint32_t> mark;
        int mark_w = 0, mark_h = 0;
        wait = wait && !g_ui.original;
        if (wait)
            for (const char* dir : {"third_party/menu/", "res/menu/"})
                if (Frontend::load_image(from_utf8(root + dir + "logo.png"), mark, mark_w, mark_h)) break;
        video_prepare(wait, mark.empty() ? nullptr : mark.data(), mark_w, mark_h);
    }
    boot_log("pipelines (shaders)");
    if (!g_ui.original)
        sound_menu_music_open({std::filesystem::u8path(root + "third_party/menu/music.wav"), files_find("DataBin\\RESSON\\Bnk_17.bnm")});
    boot_log("menu music");
    g_ui.init(from_utf8(root));
    g_fonts = from_utf8(root + "third_party/fonts/");
    boot_log("menu fonts and pictures");
    // A run the tests drive is not the player's, unless it is the records that are tested
    if (!g_script || std::getenv("SPB_STATS_TEST")) stats_init(save);
    g_ui.pause_blur = true;
    g_ui.set_motion(true);
    g_ready = true;
    return true;
}

bool menu_launch(bool logo) {
    if (!g_ui.original) {
        main_menu();
        if (logo) g_ui.open_splash();
        else g_ui.open(Screen::Main);
        loop();
        if (!g_play) return false;
    }
    start_loading();
    return true;
}

bool menu_loading() { return g_loading; }
void menu_loading_end() {
    if (!g_loader_run.exchange(false)) return;
    g_loader.join();
    g_ui.starting = false;
    g_ui.open(Screen::None);
    g_loading = false;                      // (only now can the pause have them)
}

bool menu_hides(bool main_page) {
    if (!g_ready || g_ui.original) return false;
    if (!main_page) g_chosen_at = -1;
    g_main_drawn = main_page;
    // The window's thread sleeps until it has a message (0x483290): one that says nothing
    if (main_page) PostMessageW(window_handle(), WM_NULL, 0, 0);
    return main_page;
}

void menu_poll() {
    if (!g_ready || g_on) return;
    if (g_main_drawn && game_main_ready()) return at_main_page();
    if (!g_wanted || g_loading) return;
    g_pad = g_wanted_pad;
    g_wanted = g_wanted_pad = false;
    g_ui.driving = race_on();
    g_ui.race_menu = race_menu_up();
    window_release_keys();
    guest_freeze(true);
    g_ui.open(Screen::Pause);
    loop();
    if (g_leave) guest_stop(true, g_restart ? "back to our menu" : "the player left");
    guest_freeze(false);
    if (!g_leave && !g_ui.original) tell_settings();
    if (!g_leave && g_to_main)
        menus_do([] {
            game_main_go();
            return true;
        });
    guest_check_stop();
}

// In 1998 ORIGINAL there is none (they count, and RECORDS has them)
void menu_notice() {
    if (!g_ready || g_ui.original) return;
    static AchievementToast toast;              // this thread's: the game's engine
    static bool made, shown;
    for (int i : stats_take_new_achievements()) {
        if (!made) made = toast.init(g_fonts);
        const AchievementInfo& a = achievement_table()[(size_t)i];
        toast.push(a.name, a.text);
    }
    if (!toast.showing() && !shown) return;
    static std::vector<uint32_t> px;
    int w = 0, h = 0;
    RECT c = {};
    GetClientRect(window_handle(), &c);
    if (c.right <= 0 || c.bottom <= 0) return;
    toast.set_above(35 + 190 * FrontendSettings::HUD_SIZES[std::clamp(g_ui.settings.hud_size, 0, 3)] / FrontendSettings::HUD_SIZES[1]);
    toast.set_volume((float)g_volume / 10.0f);
    if (toast.draw(c.right, c.bottom, qpc_seconds(), px, w, h)) vkp_ui_notice(w ? px.data() : nullptr, w, h);
    shown = toast.showing();
}

bool menu_on() { return g_on || g_loading; }
void menu_pad_key(PadKey key) {
    if (!g_on) return;
    std::lock_guard<std::mutex> lock(g_keys_mutex);
    g_keys.push_back(key);
}
// Our menus are over everything the game shows, its own pages too (Sergi's rule), in 1998 ORIGINAL
// too, as Sega Rally 2 Native's ARCADE ORIGINAL (Sergi 2026-12-06): only LOADING has none
bool menu_pause() {
    if (!g_ready || g_loading) return false;
    PostMessageW(window_handle(), PAUSE, 0, 0);
    return true;
}

void menu_shown(void (*then)()) { g_shown = then; }

bool menu_end() {
    menu_loading_end();
    if (g_ready) stats_save();
    if (g_ready) g_ui.shutdown();
    return g_restart;
}

}  // namespace spb
