// The race as the game has it, for the records and achievements (stats.h): read once a picture, on
// the game's own thread, from its frame clock (guest_modules.cpp). Addresses of the GOG exe; times
// in 1/65536 s. The race's block is 5f8 bytes a car, the pilots' 250.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#include "guest.h"
#include "guest_internal.h"
#include "stats.h"
#include "winapi.h"

namespace spb {
namespace {

constexpr uint32_t PILOTS = 0x004f9a28, PILOT = 0x250, PLAYER_PILOT = 0x004f9a24, CARS = 0x004f9a20;
constexpr uint32_t PLACE = 0x005e826c, LAPS = 0x005e8264, CROSSED = 0x005e8274, RACE_LAPS = 0x005e8250, RACER = 0x5f8;
constexpr uint32_t FINISHED = 0x005f46c8, OUT = 0x005f46cc, MODE = 0x005f42d0, MODE_FLAGS = 0x005f42d4;
constexpr uint32_t CLOCK = 0x005b72a8, LAP_ENDS = 0x00771fcc, LAP_ENDS_CAR = 0xcc;
constexpr uint32_t TRACK = 0x005020f4, CAR = 0x005b8a98, WEATHER = 0x005b90dc, DAMAGE = 0x005df0a4;
constexpr uint32_t HEALTH = 0x004f9c44, HEALTH_FULL = 0x004f9c40, SHORTCUTS = 0x005f83a8;
// Time attack: the laps closed (-1 before the start line), the last one's time, the ghost
constexpr uint32_t CLOSED = 0x005e8188, LAST_LAP = 0x005e81d4, GHOST = 0x006bc9f8;
constexpr uint32_t REPLAY = 0x006bc7e8;                     // 6: one is being shown
// The championship's race, from 0, and what each ended in: 3c8 a race, 2c a car (its place first, how at 28)
constexpr uint32_t ROUND = 0x005f46d8, RESULTS = 0x005f4708, RESULTS_RACE = 0x3c8, RESULTS_CAR = 0x2c;
constexpr uint32_t FRAME_DT = 0x0066c87c;
// The game's options: at 48 the money a championship starts with, at 4c how far the player has got
constexpr uint32_t OPTIONS = 0x005affc4;
constexpr int32_t START_MONEY = 36000;
constexpr int EVERYTHING = 7;

// ---- the game's cheats ---------------------------------------------------------------------
// Words typed: 0x457820 looks at the last ones (0x5db208, a flag at 0x5db3f4 when there are any)
// and does what they say. The ones that stay on have a flag: fulofit, notimelim, tagkiler, crazyedie
// and demomode; the ones that act at once are known by the word, as the game keeps it
constexpr uint32_t TYPED = 0x005db208, ANY_TYPED = 0x005db3f4;
constexpr uint32_t CHEAT_ON[] = {0x005db3e9, 0x005db3eb, 0x005db3ec, 0x005db3ee}, DEMO_ON = 0x005db3f0;
constexpr struct { uint32_t word, length; } REBUILT = {0x005db340, 7}, HIT = {0x005db33c, 3}, UPG = {0x005db3e0, 3};
RecompFn g_cheat;
bool g_cheat_used, g_cheat_stays;               // since the last picture of a race

template <class W>
bool typed(const W& w) { return !memcmp(g_guest + TYPED, g_guest + w.word, w.length); }

// The least speed that busts each track's three radars, km/h (0x45ded0)
constexpr int RADAR_LIMITS[STAT_TRACKS][STAT_RADARS] = {{220, 220, 260}, {250, 210, 210}, {260, 280, 200}, {210, 200, 245},
                                                        {275, 260, 215}, {260, 225, 230}, {}};

int64_t ms_of(uint32_t t) { return ((int64_t)(int32_t)t * 1000 + 0x8000) >> 16; }     // (rounded, as the game shows them)

// By the name of its folder: the first three letters are enough
int track_now() {
    static const char* const START[STAT_TRACKS] = {"CAL", "CAN", "COL", "LOU", "MEX", "NEV", "NEW"};
    const uint32_t at = RD32(TRACK);
    for (int t = 0; at && t < STAT_TRACKS; t++) {
        int same = 0;
        while (same < 3 && toupper(RD8(at + 0x128 + same)) == START[t][same]) same++;
        if (same == 3) return t;
    }
    return -1;
}

// The races of the championship before this one, from the first, that ended in one of the first places
int first_races(int round, uint32_t who, int places) {
    int n = 0;
    for (; n < round && n < STAT_MAIN_TRACKS; n++) {
        const uint32_t at = RESULTS + RESULTS_RACE * n + RESULTS_CAR * who;
        if ((int32_t)RD32(at) >= places || !RD32(at + 0x28)) break;
    }
    return n;
}

RaceState race_now() {
    RaceState r;
    const uint32_t who = (RD32(PLAYER_PILOT) - PILOTS) / PILOT;
    if (!race_on() || who >= 8 || (RD32(REPLAY) & 6) == 6) return r;
    const uint32_t pilot = RD32(PILOTS + PILOT * who), at = RACER * who, mode = RD32(MODE), flags = RD32(MODE_FLAGS);
    const uint32_t car = players_car(), box = players_gearbox();
    if (!pilot || !car) return r;
    r.on = true;
    r.mode = mode & 7;
    r.difficulty = mode >> 15 & 7;
    r.reverse = flags & 2, r.mirror = flags & 4, r.online = flags & 8;
    r.track = track_now(), r.car = (int)RD32(CAR), r.wet = RD32(WEATHER) == 4;
    r.damage = RD32(DAMAGE) == 2;
    r.manual = box && RD8(box + 0x20) != 1;
    r.cars = RD8(CARS), r.position = (int)RD32(PLACE + at);
    r.out = RD32(OUT) != 0;
    r.finished = RD32(FINISHED) == 1 && RD32(CROSSED + at) == 1;
    // (it runs during the countdown and goes back to 0 at the start line, the first lap: 0 until then)
    r.clock = (int32_t)RD32(r.mode == RaceState::TIME_ATTACK ? CLOSED : LAPS + at) < 0 ? 0 : ms_of(RD32(CLOCK));
    if (r.mode == RaceState::TIME_ATTACK) {
        r.laps = std::max(0, (int)RD32(CLOSED));
        r.last_lap = std::max<int64_t>(0, ms_of(RD32(LAST_LAP)));
        const uint32_t ghost = RD32(GHOST) ? RD32(RD32(GHOST) + 0x108) : 0;
        if (ghost && RD32(ghost + 0x10)) r.ghost = ms_of(RD32(ghost + 0x10) - RD32(ghost));
    } else {
        r.laps = std::max(0, (int)RD32(LAPS + at));
        if (r.finished) r.time = ms_of(RD32(LAP_ENDS + LAP_ENDS_CAR * who + 4 * (RD32(RACE_LAPS) & 15)));
    }
    if (uint32_t best = RD32(pilot + 0x2c8); best != 0x7fffffff) r.best_lap = ms_of(best);
    r.spare = ms_of(RD32(pilot + 0x2d0));
    const int32_t health = (int32_t)RD32(HEALTH + PILOT * who), full = (int32_t)RD32(HEALTH_FULL + PILOT * who);
    r.health = full > 0 ? (int)((int64_t)health * 100 / full) : 100;
    r.nitro = ms_of(RD32(car + 0x4e8));
    if (r.mode == RaceState::CHAMPIONSHIP) {
        r.prize = r.finished ? (int)RD32(pilot + 0x280) : 0;
        r.radar_passes = RD8(pilot + 0x2d8);
        for (int i = 0; r.track >= 0 && r.track < STAT_MAIN_TRACKS && i < STAT_RADARS; i++)
            if ((int32_t)RD32(pilot + 0x2fc + 4 * i) > 0)       // its prize: a pass over the limit
                r.radar_over[i] = std::max(1, (int)RD32(pilot + 0x2dc + 4 * i) - RADAR_LIMITS[r.track][i]);
        r.round = RD8(ROUND);
        r.podiums = first_races(r.round, who, 3), r.wins = first_races(r.round, who, 1);
        const uint32_t options = RD32(OPTIONS);
        r.rich = options && (int32_t)RD32(options + 0x48) > START_MONEY;
    }
    for (int i = 0; i < 5; i++)
        if (RD32(SHORTCUTS + 4 * (STAT_SHORTCUT_FIRST + i))) r.shortcuts |= 1u << i;
    for (uint32_t c : CHEAT_ON) r.cheated |= RD8(c) != 0;
    // (demomode: the computer drives the player's car, which is how the tests finish races)
    static const bool test = std::getenv("SPB_STATS_TEST") != nullptr;
    r.cheated |= !test && RD8(DEMO_ON) != 0;
    r.cheated |= g_cheat_used, r.cheated_on = g_cheat_stays;
    g_cheat_used = g_cheat_stays = false;
    return r;
}

// The game looks at what was typed: one of its cheats, perhaps
void cheat_typed(Ctx* c) {
    if (RD32(ANY_TYPED)) {
        g_cheat_used |= typed(REBUILT) || typed(HIT);
        g_cheat_stays |= typed(UPG);
    }
    const uint32_t options = RD32(OPTIONS), far = options ? RD32(options + 0x4c) : 0;
    g_cheat(c);
    if (options && RD32(options + 0x4c) == EVERYTHING && far != EVERYTHING) stats_unlock_cheat();       // hwy69
}

}  // namespace

RecompFn stats_cheat_hook(RecompFn original) {
    g_cheat = original;
    return cheat_typed;
}

}  // namespace spb

void stats_frame() {
    using namespace spb;
    const RaceState r = race_now();
    static int64_t part;                            // of a millisecond, in 1/65536
    part += (int64_t)RD32(FRAME_DT) * 1000;
    const int64_t ms = part >> 16;
    part &= 0xffff;
    // The game forgets the shortcuts taken when a track is loaded, not when a race starts again
    if (stats_tick(r, ms))
        for (int i = 0; i < 5; i++) WR32(SHORTCUTS + 4 * (STAT_SHORTCUT_FIRST + i), 0);
}
