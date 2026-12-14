// save/settings.ini <-> FrontendSettings (frontend_settings.h)
#include "frontend_settings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

void FrontendSettings::load(const std::string& path) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char key[64], value[64];
        if (sscanf(line, " %63[^= ] = %63[^\r\n]", key, value) != 2) continue;
        std::string k = key, v = value;
        bool on = v == "1" || v == "on" || v == "true";
        if (k == "experience") experience = v == "original" ? 1 : 0;
        else if (k == "display_mode") display_mode = v == "borderless" ? 1 : 0;
        else if (k == "resolution") {
            if (sscanf(value, "%dx%d", &res_w, &res_h) != 2 || res_w < 320 || res_h < 200) res_w = res_h = 0;
        }
        else if (k == "aspect") aspect = v == "4:3" ? 0 : v == "21:9" ? 2 : v == "32:9" ? 3 : v == "auto" ? 4 : 1;
        else if (k == "vsync") vsync = v == "adaptive" ? 2 : v == "off" || v == "0" ? 0 : 1;
        else if (k == "max_fps") max_fps = v == "unlimited" ? -1 : v == "monitor" ? 0 : std::clamp(atoi(v.c_str()), 0, 1000);
        else if (k == "sync_to_monitor") sync_monitor = v == "1" || v == "on";
        else if (k == "hud") hud_43 = v == "4:3";
        else if (k == "hud_size") hud_size = v == "small" ? 0 : v == "large" ? 2 : v == "extra_large" ? 3 : 1;
        else if (k == "render_scale") render_scale = std::clamp(atoi(value), 50, 200);
        else if (k == "aa") aa = v == "none" || v == "off" ? 2 : v == "msaa" ? 0 : v == "fxaa" ? 7 : aa;
        else if (k == "msaa") msaa = atoi(value) >= 8 ? 8 : atoi(value) >= 4 ? 4 : 2;
        else if (k == "anisotropic") {
            int n = atoi(value);
            aniso = n <= 0 ? 0 : n < 4 ? 2 : n < 8 ? 4 : n < 16 ? 8 : 16;
        }
        else if (k == "hd_hud") hd_hud = on;
        else if (k == "sun") sun = on;
        else if (k == "shadows") shadows = on;
        else if (k == "hdr") hdr = on;
        else if (k == "sharpen") sharpen = v == "low" ? 1 : v == "medium" ? 2 : v == "high" ? 3 : on ? 2 : 0;
        else if (k == "ao") ao = on;
        else if (k == "bloom") bloom = v == "low" ? 1 : v == "medium" ? 2 : v == "high" ? 3 : on ? 2 : 0;
        else if (k == "volume") volume = std::clamp(atoi(value), 0, 10);
        else if (k == "music") music = std::clamp(atoi(value), 0, 10);
        else if (k == "effects") effects = std::clamp(atoi(value), 0, 10);
        else if (k == "engine") engine = std::clamp(atoi(value), 0, 10);
        else if (k == "menu_music") menu_music = on;
        else if (k == "transmission") gears = v == "manual" ? 1 : 0;
        else if (k == "speed") units = v == "mph" ? 1 : 0;
        else if (k == "player") player = v.substr(0, 31);
        else if (k == "vibration") vibration = v == "low" ? 1 : v == "medium" ? 2 : v == "high" ? 3 : 0;
        else if (k == "trigger_rumble") trigger_rumble = std::clamp(atoi(value) / 10 * 10, 0, 100);
        else if (k == "button_prompts") button_prompts = v == "xbox" ? 1 : v == "playstation" ? 2 : 0;
        else if (k == "splash_screens") splash = on;
    }
    fclose(f);
}

std::string FrontendSettings::text() const {
    static const char* const MODES[2] = {"window", "borderless"};
    std::string fps = max_fps < 0 ? "unlimited" : max_fps == 0 ? "monitor" : std::to_string(max_fps);
    static const char* const ASPECTS[5] = {"4:3", "16:9", "21:9", "32:9", "auto"};
    static const char* const PROMPTS[3] = {"auto", "xbox", "playstation"};
    static const char* const LEVELS[4] = {"off", "low", "medium", "high"};
    static const char* const SIZES[4] = {"small", "medium", "large", "extra_large"};
    char buf[1024];
    snprintf(buf, sizeof(buf),
             "experience = %s\nplayer = %s\ntransmission = %s\nspeed = %s\ndisplay_mode = %s\nresolution = %dx%d\naspect = %s\nhud = %s\nhud_size = %s\n"
             "render_scale = %d\nvsync = %s\nmax_fps = %s\nsync_to_monitor = %d\naa = %s\nmsaa = %d\nanisotropic = %d\nsun = %d\nshadows = %d\nhdr = %d\nbloom = %s\nao = %d\nsharpen = %s\nhd_hud = %d\n"
             "volume = %d\nmusic = %d\neffects = %d\nengine = %d\nmenu_music = %d\nvibration = %s\ntrigger_rumble = %d\nbutton_prompts = %s\nsplash_screens = %d\n",
             experience ? "original" : "pc", player.c_str(), gears ? "manual" : "automatic", units ? "mph" : "kph",
             MODES[std::clamp(display_mode, 0, 1)], res_w, res_h, ASPECTS[std::clamp(aspect, 0, 4)], hud_43 ? "4:3" : "wide", SIZES[std::clamp(hud_size, 0, 3)], render_scale, vsync == 2 ? "adaptive" : vsync ? "on" : "off", fps.c_str(), (int)sync_monitor, aa == 2 ? "none" : aa == 7 ? "fxaa" : "msaa", msaa, aniso, (int)sun, (int)shadows, (int)hdr, LEVELS[std::clamp(bloom, 0, 3)], (int)ao, LEVELS[std::clamp(sharpen, 0, 3)], (int)hd_hud,
             volume, music, effects, engine, (int)menu_music,
             LEVELS[std::clamp(vibration, 0, 3)], trigger_rumble,
             PROMPTS[std::clamp(button_prompts, 0, 2)], splash);
    return buf;
}

bool FrontendSettings::save(const std::string& path) const {
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    fputs(text().c_str(), f);
    return fclose(f) == 0;
}

float FrontendSettings::aspect_ratio(int aspect) {
    // (Sega Rally 2 Native's: its 21:9 is 64:27, 2560 x 1080; AUTO goes up to 32:9)
    static const float RATIOS[5] = {0.0f, 16.0f / 9.0f, 64.0f / 27.0f, 32.0f / 9.0f, 32.0f / 9.0f};
    return RATIOS[aspect < 0 ? 0 : aspect > 4 ? 4 : aspect];
}
