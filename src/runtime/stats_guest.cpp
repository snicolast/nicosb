// The race as the game has it, for the records and achievements (stats.h): read once a picture, on
// the game's own thread, from its frame clock (guest_modules.cpp). Addresses of the GOG exe; times
// and speeds in 1/65536 (seconds, km/h). The race's block is 5f8 bytes a car, the pilots' 250.
#include <algorithm>

#include "guest.h"
#include "guest_internal.h"
#include "stats.h"
#include "winapi.h"

namespace spb {
namespace {

constexpr uint32_t PILOTS = 0x004f9a28, PILOT = 0x250, PLAYER_PILOT = 0x004f9a24, CARS = 0x004f9a20;
constexpr uint32_t PLACE = 0x005e826c, LAPS = 0x005e8264, CROSSED = 0x005e8274, RACE_LAPS = 0x005e8250, RACER = 0x5f8;
constexpr uint32_t FINISHED = 0x005f46c8, OUT = 0x005f46cc, ROUND = 0x005f46d8, MODE = 0x005f42d0, MODE_FLAGS = 0x005f42d4;
constexpr uint32_t CLOCK = 0x005b72a8, LAST_LAP = 0x005e81d4, CHECKPOINT = 0x0077200c, TIMES = 0xcc;
constexpr uint32_t TRACK = 0x005020f1, CAR = 0x005b8a98, WEATHER = 0x005b90dc, DAMAGE = 0x005df0a4;
constexpr uint32_t HEALTH = 0x004f9c44, HEALTH_FULL = 0x004f9c40, SHORTCUTS = 0x005f83a8, GHOST = 0x006bc9f8;
constexpr uint32_t FRAME_DT = 0x0066c87c;
// The cheats that stay on: fulofit, notimelim, tagkiler, crazyedie, demomode
constexpr uint32_t CHEATS[] = {0x005db3e9, 0x005db3eb, 0x005db3ec, 0x005db3ee, 0x005db3f0};
// The least speed that busts each track's three radars, km/h (0x45ded0)
constexpr int RADAR_LIMITS[STAT_TRACKS][STAT_RADARS] = {{220, 220, 260}, {250, 210, 210}, {260, 280, 200}, {210, 200, 245},
                                                        {275, 260, 215}, {260, 225, 230}, {}};

int64_t ms_of(uint32_t t) { return (int64_t)(int32_t)t * 1000 / 65536; }

}  // namespace
}  // namespace spb

void stats_frame() {
    using namespace spb;
    RaceState r;
    const uint32_t who = (RD32(PLAYER_PILOT) - PILOTS) / PILOT;
    r.on = race_on() && who < 8;
    if (r.on) {
        const uint32_t pilot = RD32(PILOTS + PILOT * who), at = RACER * who, mode = RD32(MODE), flags = RD32(MODE_FLAGS);
        r.mode = mode & 7;
        r.difficulty = mode >> 15 & 7;
        r.reverse = flags & 1, r.mirror = flags & 2, r.online = flags & 4;
        r.track = RD8(TRACK), r.car = (int)RD32(CAR), r.wet = RD32(WEATHER) == 4;
        r.damage = RD32(DAMAGE) == 2;
        r.cars = RD8(CARS);
        r.laps = (int)RD32(LAPS + at), r.race_laps = (int)RD32(RACE_LAPS), r.position = (int)RD32(PLACE + at);
        r.out = RD32(OUT) != 0;
        r.finished = RD32(FINISHED) == 1 && RD32(CROSSED + at) == 1;
        r.clock = ms_of(RD32(CLOCK));
        r.last_lap = ms_of(RD32(LAST_LAP));
        const int32_t left = (int32_t)RD32(CHECKPOINT + TIMES * who);
        r.checkpoint = left < 0 ? -1 : ms_of((uint32_t)left);
        const int32_t health = (int32_t)RD32(HEALTH + PILOT * who), full = (int32_t)RD32(HEALTH_FULL + PILOT * who);
        r.health = full > 0 ? (int)((int64_t)health * 100 / full) : 100;
        uint32_t car = players_car(), box = players_gearbox();
        r.nitro = car ? ms_of(RD32(car + 0x4e8)) : 0;
        r.manual = box && RD8(box + 0x20) != 1;
        if (pilot) {
            r.best_lap = ms_of(RD32(pilot + 0x2c8));
            r.prize = (int)RD32(pilot + 0x280);
            r.radar_passes = RD8(pilot + 0x2d8);
            if (r.track < STAT_MAIN_TRACKS)
                for (int i = 0; i < STAT_RADARS; i++)
                    if (int32_t best = (int32_t)RD32(pilot + 0x2dc + 4 * i); best > 0)
                        r.radar_over[i] = std::max(1, (best >> 16) - RADAR_LIMITS[r.track][i]);
        }
        r.round = RD8(ROUND);
        for (int i = 0; i < 5; i++)
            if (RD32(SHORTCUTS + 4 * (STAT_SHORTCUT_FIRST + i))) r.shortcuts |= 1u << i;
        if (uint32_t g = RD32(GHOST) ? RD32(RD32(GHOST) + 0x108) : 0; g && RD32(g + 0x10)) r.ghost = ms_of(RD32(g + 0x10) - RD32(g));
        for (uint32_t c : CHEATS) r.cheated |= RD8(c) != 0;
    }
    static int64_t part;                            // of a millisecond, in 1/65536
    part += (int64_t)RD32(FRAME_DT) * 1000;
    const int64_t ms = part >> 16;
    part &= 0xffff;
    // The game never forgets the shortcuts taken (0x45e7c0 only sets them)
    if (stats_tick(r, ms))
        for (int i = 0; i < 5; i++) WR32(SHORTCUTS + 4 * (STAT_SHORTCUT_FIRST + i), 0);
}
