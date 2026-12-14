// game.path as build.bat writes it, and as a player may write it by hand
#include <cstdio>

#include "../src/runtime/game_dir.h"

static int failures = 0;

static void expect(const char* text, const char* want) {
    std::string got = spb::parse_game_path(text);
    if (got != want) {
        std::printf("FAIL: [%s] -> [%s], want [%s]\n", text, got.c_str(), want);
        failures++;
    }
}

int main() {
    expect("D:\\Games\\Speed Busters\n", "D:\\Games\\Speed Busters");
    expect("\xEF\xBB\xBF\"D:\\Games\\Speed Busters\\\"\r\n", "D:\\Games\\Speed Busters");
    expect("\n\n  C:/GOG Games/Speed Busters/  \n", "C:/GOG Games/Speed Busters");
    expect("D:\\\n", "D:\\");
    expect("", "");
    if (spb::is_install("")) { std::printf("FAIL: empty folder is an install\n"); failures++; }
    if (failures == 0) std::printf("test_game_dir: ok\n");
    return failures ? 1 : 0;
}
