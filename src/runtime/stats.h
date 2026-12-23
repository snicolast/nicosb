// Records and achievements, laid out as Sega Rally 2 Native's: what the player has done over all
// races, saved in save/stats.ini, and local achievements (save/achievements.ini) announced with a
// notice (ui/achievement_toast.h) and listed in RECORDS (ui/frontend.h).
//
// stats_guest.cpp reads the race from the game's memory once a picture (RaceState) and gives it to
// stats_tick, which knows nothing of the game's addresses (tests/test_stats.cpp plays races to it).
// The window's thread reads a copy of everything to draw.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

// The tracks by the game's number (0x5020f1), and the order the championship races them in
constexpr int STAT_TRACKS = 7, STAT_MAIN_TRACKS = 6, STAT_NEW_YORK = 6;
inline constexpr const wchar_t* STAT_TRACK_NAMES[STAT_TRACKS] = {L"CALIFORNIA", L"CANADA", L"COLORADO", L"LOUISIANA",
                                                                 L"MEXICO", L"NEVADA", L"NEW YORK"};
inline constexpr int STAT_TRACK_ORDER[STAT_TRACKS] = {0, 4, 3, 1, 2, 5, 6};
// Cars by the game's number (0x5b8a98): 0 Atlantis, 1 Bel Ray, 2 Cortex, 3 La 2000, 4 Montana, 5 Orion,
// 6 Pirate, 7 Solaris, 8 Thunder, 9 Virtuose, 10 XDEN (the mystery car)
constexpr int STAT_CARS = 11, STAT_MYSTERY_CAR = 10;
constexpr int STAT_RADARS = 3;          // a track (none in New York), in the championship only
// The shortcuts that count, 12: a bit of RaceState::shortcuts for each track. (The others the tracks
// name are not on them, or are crossed by the main road: Canada's 23, New York's 20)
constexpr int STAT_SHORTCUT_FIRST = 20, STAT_SHORTCUTS = 12;
inline constexpr uint32_t STAT_SHORTCUTS_OF[STAT_TRACKS] = {0b00001, 0b10101, 0b00111, 0b00011, 0b00010, 0b00011, 0};

// Times in milliseconds, 0: none yet
struct Stats {
    int64_t play_time = 0;                      // in races
    int races_started = 0, races_finished = 0, races_won = 0;       // arcade and championship
    int championships = 0, championships_won = 0;       // begun; New York won
    int furthest = 0;                           // races of a championship behind the player, 7: New York too
    int blocks = 0, sweeps = 0;                 // the first block done (top three in its three races); the six races won
    int radars_busted = 0;                      // each pass
    int best_radar_over = 0;                    // km/h over the limit
    int best_prize = 0;                         // money won in one race
    int cars_finished = 0;                      // bit a car: a race finished with it
    int tracks_won = 0;                         // bit a track: won in ARCADE
    int radars = 0;                             // bit track * 3 + radar
    int shortcuts = 0;                          // bit track * 4 + its place in STAT_SHORTCUTS_OF
    int manual_wins = 0, mirror_wins = 0, reverse_wins = 0, wet_wins = 0, dry_tank_wins = 0, led_wins = 0, hard_wins = 0,
        mystery_wins = 0;
    int limps = 0, last_gasps = 0, ghosts_beaten = 0, hat_tricks = 0;
    // The game's own cheats that go on after the race: everything opened; this championship with money or
    // a car of theirs
    int unlock_cheat = 0, champ_cheat = 0;
    struct Track { int64_t best_lap = 0, best_time = 0; } track[STAT_TRACKS];   // the normal way round only
};

// The race as it is at this picture
struct RaceState {
    enum Mode { ARCADE = 0, TIME_ATTACK = 1, CHAMPIONSHIP = 3 };
    bool on = false;                            // in a race (not a menu, nor a replay)
    int mode = -1, track = -1, car = -1, difficulty = 0;            // 2 hard
    bool reverse = false, mirror = false, wet = false, manual = false, online = false, damage = false;
    int cars = 0, laps = 0, position = 0;       // laps done; 0: first
    bool finished = false, out = false;         // the finish line crossed; or TIME UP, the car lost
    int64_t clock = 0;
    int64_t time = 0, best_lap = 0, last_lap = 0;       // the race's, once finished; 0 none
    int64_t spare = 0;                          // the time left at each of ARCADE's checkpoints, added up
    int health = 100;                           // of the car, per cent
    int64_t nitro = 0;                          // spent
    int prize = 0;                              // money won in this race, once finished
    int radar_passes = 0;                       // radars busted, each pass
    int radar_over[STAT_RADARS] = {};           // best pass, km/h over the limit; 0 not busted
    uint32_t shortcuts = 0;                     // bit id - STAT_SHORTCUT_FIRST: taken in this race
    int round = 0;                              // the championship's races behind the player...
    int podiums = 0, wins = 0;                  // ... all of them from the first in the top three, or won: how many
    int64_t ghost = 0;                          // the lap of the ghost, 0 none
    bool cheated = false;                       // one of the game's cheats is on, or was used in this race
    bool cheated_on = false;                    // ... one whose effect stays for the championship
    bool rich = false;                          // a new championship starts with a cheat's money
};

// Achievement table (stats.cpp): progress is read from Stats
struct AchievementInfo {
    const char* key;          // in save/achievements.ini
    const wchar_t* name;
    const wchar_t* text;      // what it asks
    int64_t goal;             // progress needed (1 for yes / no ones)
};
const std::vector<AchievementInfo>& achievement_table();
int64_t achievement_progress(const Stats& s, int index);   // capped at the goal
int stats_bits(uint32_t v);

// Any thread
void stats_init(const std::string& save);   // the player's launch: files loaded, tracking on (tests of the game leave it off)
struct StatsView {
    Stats stats;
    std::vector<int64_t> unlocked;  // per achievement: Unix time, 0 locked
};
StatsView stats_view();
std::vector<int> stats_take_new_achievements();   // unlocked since the last call, for the notice
void stats_save();                  // at exit, waiting for the files (it also saves by itself as things change)
void stats_unlock_cheat();          // the game's cheat that opens every track and car was used, or DEBUG's TRACKS ALL

// The game's engine thread. True when a race begins with this picture (or begins again)
bool stats_tick(const RaceState& r, int64_t ms);
void stats_frame();                 // stats_guest.cpp: reads the race and ticks
