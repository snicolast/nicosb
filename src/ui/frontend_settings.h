// The settings the menus change and save/settings.ini keeps, with Sega Rally 2
// Native's names for the same things. Plain data with no Windows header. An
// option of the menus that does nothing yet has nothing here.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>

struct FrontendSettings {
    int display_mode = 0;      // MODE: 0 window, 1 borderless (the whole desktop)
    int res_w = 0, res_h = 0;  // RESOLUTION: the window's inside (0: about twice the game's picture)
    // ASPECT: the race's picture, 0 4:3 (the original's), 1 16:9 (the game's own wide one, SPB.ini's
    // USE_16x9), 2 21:9, 3 32:9 (wider still: more seen at the sides), 4 AUTO (up to 32:9). The
    // Lost World Native's numbers; the widest the picture is, a narrower window's shape down to 16:9
    int aspect = 1;
    // HUD POSITION: false WIDE (its corners at the picture's sides), true 4:3 (in a 4:3 picture's
    // place in the middle). Sega Rally 2 Native's; with ASPECT 4:3 the game's own HUD anyway
    bool hud_43 = false;
    // HUD SIZE: 0 SMALL, 1 MEDIUM (the game's), 2 LARGE, 3 EXTRA LARGE (Sergi's: on his screen
    // LARGE looked like the game's, 2026-12-06); HUD_SIZES' times the game's, from its
    // corners (guest_modules.cpp's hud_out)
    int hud_size = 1;
    int render_scale = 100;    // RENDER SCALE: the game drawn at this share of its size in the window, % (SCALES)
    // ANTI-ALIASING: 0 MSAA, 2 off, 7 FXAA (The Lost World Native's and Sega Rally 2 Native's
    // numbers; the others are DLAA and DLSS), and MSAA's samples per pixel: 2, 4 or 8. FXAA
    // by default, as Sergi asked (2026-12-06)
    int aa = 7;
    int msaa = 4;
    static float aspect_ratio(int aspect);     // ASPECT's widest, width over height (0: 4:3)
    // VSYNC: 1 ON (FIFO), 2 ADAPTIVE (FIFO_RELAXED), 0 OFF (MAILBOX, else IMMEDIATE); MAX FPS: 0 the
    // monitor's refresh rate, -1 UNLIMITED (the game's own 120 at most), else pictures a second at
    // most. Sega Rally 2 Native's numbers and settings.ini words
    int vsync = 1;
    int max_fps = 0;
    // SYNC TO MONITOR (GAME > EXPERIMENTAL; Sega Rally 2 Native's, settings.ini
    // sync_to_monitor = 1): each game frame a whole number of refreshes, with VSYNC ON
    bool sync_monitor = false;
    // Refreshes a frame with it: one, or as many as keep the game at 120 a second at most and
    // MAX FPS
    int sync_every(int hz) const {
        int every = std::max(1, (int)std::ceil(hz / 120.0 - 0.01));
        if (max_fps > 0) every = std::max(every, (int)std::ceil((double)hz / max_fps - 0.01));
        return every;
    }
    int aniso = 8;             // ANISOTROPIC FILTER: 0 (no mipmaps, the original look), 2, 4, 8, 16
    bool sun = true;           // SUN (GRAPHICS > LIGHTING): a sun of ours, warmer where it falls (vkp_set_sun)
    bool shadows = true;       // SUN SHADOWS: it casts shadows
    int sharpen = 2;           // SHARPEN: 0 off, 1 low (Sega Rally 2 Native's), 2 medium, 3 high (vkp_set_sharpen)
    bool hdr = true;           // HDR LIGHTING: exposure and a tone curve, and a stronger sun (vkp_set_post)
    int bloom = 2;             // BLOOM: glow and diffusion, 0 off, 1 low, 2 medium, 3 high
    bool ao = true;            // AMBIENT OCCLUSION: soft shade in corners and under things
    bool hd_hud = true;        // HD HUD (GRAPHICS > GAME ART): textures/hud's pictures for the HUD's (texture_pack.h)
    int volume = 10;           // 0..10: all the game's sound (10: as the game mixes it)
    // What the game's own options have (it starts with these values): told to it whenever it
    // leaves its main page or our pause
    int music = 10, effects = 7, engine = 3;   // 0..10
    // MENU MUSIC (Sega Rally 2 Native's): the game's menu music in our menus, on through its own
    // until a race (menu_music.h)
    bool menu_music = true;
    int gears = 0;             // TRANSMISSION: 0 automatic, 1 manual
    int units = 0;             // SPEED: 0 kilometres an hour, 1 miles
    std::string player = "NAME";   // the player's name (code page 1252, without spaces at its ends)
    int vibration = 2;         // gamepad vibration: 0 off, 1 low, 2 medium, 3 high
    int trigger_rumble = 100;  // the triggers' own motors (Xbox One / Series pads), % of VIBRATION's strength, steps of 10
    // The gamepad's buttons in the menus: 0 AUTO (PlayStation's for a DualShock or
    // a DualSense, else Xbox's), 1 XBOX, 2 PLAYSTATION
    int button_prompts = 0;
    bool splash = true;        // the logo video at launch (splash_screens = 0: straight to the menu)
    // EXPERIENCE: 0 ENHANCED EDITION, 1 THE 1998 ORIGINAL (straight to the game; Esc in a race, START
    // or F1 open our pause, whose RACE MENU is its own and BACK TO ENHANCED EDITION restarts as ours)
    int experience = 0;

    static constexpr int SCALES[9] = {50, 67, 75, 85, 100, 125, 150, 175, 200};   // RENDER SCALE's steps
    static constexpr float HUD_SIZES[4] = {0.8f, 1.0f, 1.25f, 1.5f};              // HUD SIZE's

    // save/settings.ini; missing keys keep their current value
    void load(const std::string& path);
    // Its text: one "key = value" line per setting
    std::string text() const;
    bool save(const std::string& path) const;
};
