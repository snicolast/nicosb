// save/settings.ini's defaults: what a player gets on the first start, with no settings.ini yet
#include <cstdio>

#include "frontend_settings.h"

static int failures = 0;

static void expect(const char* what, bool ok) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        failures++;
    }
}

int main() {
    // A first start: no settings.ini, so the defaults stay
    FrontendSettings first;
    first.load("no_such_settings.ini");
    expect("first start: ANTI-ALIASING is FXAA", first.aa == 7);
    expect("first start: ENHANCED EDITION", first.experience == 0);

    // Saved and read back, FXAA is still FXAA
    const char* path = "test_settings.ini";
    expect("save", first.save(path));
    FrontendSettings again;
    again.aa = 0;
    again.load(path);
    expect("saved and read back: FXAA", again.aa == 7);

    // A settings.ini without the key (an older one): FXAA too
    if (FILE* f = std::fopen(path, "w")) {
        std::fputs("volume = 8\n", f);
        std::fclose(f);
    }
    FrontendSettings old;
    old.load(path);
    expect("settings.ini without aa: FXAA", old.aa == 7);
    std::remove(path);

    if (failures) return 1;
    std::printf("settings: all passed\n");
    return 0;
}
