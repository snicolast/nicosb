// Records and achievements (src/runtime/stats.cpp): races played to it, a picture at a time
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include "disk_writer.h"
#include "player_records.h"
#include "stats.h"

static int failures = 0;

static void expect(const char* what, bool ok) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        failures++;
    }
}

static bool got(const std::string& key) {
    StatsView v = stats_view();
    for (size_t i = 0; i < achievement_table().size(); i++)
        if (key == achievement_table()[i].key) return v.unlocked[i] != 0;
    expect(("no achievement " + key).c_str(), false);
    return false;
}

static RaceState start(int mode, int track, int car, int cars = 6, int round = 0, bool rich = false) {
    stats_tick(RaceState{}, 16);            // the menus
    RaceState r;
    r.on = true, r.mode = mode, r.track = track, r.car = car, r.cars = cars, r.position = cars - 1;
    r.round = r.podiums = r.wins = round, r.rich = rich;
    r.nitro = 1000;
    stats_tick(r, 16);
    r.clock = 1000;
    stats_tick(r, 16);
    return r;
}
static void lap(RaceState& r, int position, int64_t time) {
    r.laps++, r.position = position, r.clock += time, r.last_lap = time;
    if (!r.best_lap || time < r.best_lap) r.best_lap = time;
    stats_tick(r, 16);
}
static void finish(RaceState& r, int position, bool led = false) {
    for (int i = 0; i < 3; i++) lap(r, i == 2 ? position : led ? 0 : 3, 90000);
    r.finished = true, r.time = r.clock;
    stats_tick(r, 16);
    stats_tick(r, 16);                      // (the race goes on for the others)
}

// A record file as the game writes one: its cipher the other way
static void records() {
    std::vector<unsigned char> pad1(0x400), big(0x400 * 0x401 + 1);
    for (size_t i = 0; i < pad1.size(); i++) pad1[i] = (unsigned char)(i * 7 + 3);
    for (size_t i = 0; i < big.size(); i++) big[i] = (unsigned char)(i * 31 >> 3);
    const auto pad2 = spb::record_pad2(big);
    std::string plain(0x94, '\0');
    plain.replace(0, 10, "California");
    const int32_t lap = 80 * 65536, race = 250 * 65536, faster = 79 * 65536;
    memcpy(&plain[0x40], &lap, 4), memcpy(&plain[0x44], &race, 4), memcpy(&plain[0x88], &faster, 4);
    std::string data = plain;
    for (size_t i = 0; i < data.size(); i++) {
        const uint32_t j = spb::RECORD_KEY + (uint32_t)i;
        const unsigned c = (((unsigned char)plain[i] ^ spb::RECORD_KEY) + (pad1[j & 0x3ff] ^ pad2[j & 0x3ff])) & 255;
        const unsigned back[4] = {~c, c << 2 | c >> 6, 0u - c, c >> 2 | c << 6};
        data[i] = (char)back[j & 3];
    }
    Stats::Track t;
    t.best_time = 260000;
    expect("record decoded", spb::record_decode(data, pad1, pad2) == plain);
    expect("record read", spb::record_read(plain, &t) && t.best_lap == 79000 && t.best_time == 250000);
    expect("not a record", !spb::record_read(data, &t) && spb::record_decode(data, {}, pad2).empty());
}

int main() {
    records();
    const std::string save = "test_stats_save";
    std::filesystem::remove_all(save);
    std::filesystem::create_directories(save);

    RaceState cold = start(RaceState::ARCADE, 0, 1);
    finish(cold, 0);
    expect("nothing counted before stats_init", stats_view().stats.races_finished == 0);

    stats_init(save);
    // A cheat anywhere in the race: nothing of it counts, and the next race does again
    RaceState r = start(RaceState::ARCADE, 0, 1);
    r.cheated = true;
    stats_tick(r, 16);
    r.cheated = false;
    finish(r, 0);
    expect("cheated race", stats_view().stats.races_finished == 0 && !got("winner"));

    // Finished fourth, once
    r = start(RaceState::ARCADE, 0, 1);
    finish(r, 3);
    expect("finished", got("first_finish") && !got("winner") && stats_view().stats.races_finished == 1);
    expect("times", stats_view().stats.track[0].best_lap == 90000 && stats_view().stats.track[0].best_time == 271000);

    // Its replay, and back to the end of the race: still one
    stats_tick(RaceState{}, 16);
    stats_tick(r, 16);
    stats_tick(r, 16);
    expect("after the replay", stats_view().stats.races_finished == 1);
    // Started again from there, the end not cleared at once
    r.clock = 0, r.laps = 0;
    stats_tick(r, 16);
    r.finished = false;
    expect("begun again", stats_tick(r, 16));

    // TIME UP is no finish
    r = start(RaceState::ARCADE, 0, 1);
    r.out = r.finished = true;
    stats_tick(r, 16);
    expect("time up", stats_view().stats.races_finished == 1);

    // Started again (the clock back to 0): two races started, the second one finished
    int started = stats_view().stats.races_started;
    r = start(RaceState::ARCADE, 0, 1);
    lap(r, 0, 90000);
    r.clock = 0, r.laps = 0;
    expect("restart seen", stats_tick(r, 16));
    r.clock = 500;
    stats_tick(r, 16);
    finish(r, 2);
    expect("restart", stats_view().stats.races_started == started + 2 && stats_view().stats.races_finished == 2);

    // A win with everything at once
    r = start(RaceState::ARCADE, 0, 1);
    r.manual = r.mirror = r.reverse = r.wet = true, r.difficulty = 2, r.nitro = 0, r.damage = true, r.health = 20;
    finish(r, 0, true);
    for (const char* k : {"winner", "stick_shift", "mirror", "wrong_way", "storm_chaser", "hard_driver", "dry_tank", "wire_to_wire", "limping_home"})
        expect(k, got(k));
    expect("reversed times are not the track's", stats_view().stats.track[0].best_time == 271000 || stats_view().stats.track[0].best_time == 270500);
    expect("not all tracks", !got("coast_to_coast"));
    for (int t = 1; t < STAT_MAIN_TRACKS; t++) r = start(RaceState::ARCADE, t, 1), finish(r, 0);
    expect("coast to coast", got("coast_to_coast"));

    // The checkpoint
    r = start(RaceState::ARCADE, 0, 1);
    r.spare += 1500;
    stats_tick(r, 16);
    expect("1.5 s left", !got("last_gasp"));
    r.spare += 400;
    stats_tick(r, 16);
    expect("last gasp", got("last_gasp"));

    // Shortcuts: what the race before left does not count, nor the ones that are no shortcut
    r = start(RaceState::ARCADE, 1, 1);
    r.shortcuts = 0b01000;
    stats_tick(r, 16);
    expect("Canada's 23", !got("off_the_map"));
    int found = 0;
    for (int t = 0; t < STAT_TRACKS; t++) {
        r = start(RaceState::ARCADE, t, 1);
        r.shortcuts = 0x1f;
        stats_tick(r, 16);
        found += stats_bits(STAT_SHORTCUTS_OF[t]);
    }
    expect("12 shortcuts", found == STAT_SHORTCUTS && got("local_knowledge"));

    // The ghost
    r = start(RaceState::TIME_ATTACK, 0, 1, 1);
    lap(r, 0, 80000);
    expect("no ghost", !got("ghost_buster"));
    stats_tick(RaceState{}, 16);
    r = RaceState{};
    r.on = true, r.mode = RaceState::TIME_ATTACK, r.track = 0, r.car = 1, r.cars = 1, r.ghost = 80000;
    stats_tick(r, 16);
    r.clock = 1;
    stats_tick(r, 16);
    lap(r, 0, 81000);
    expect("slower than the ghost", !got("ghost_buster"));
    lap(r, 0, 79000);
    expect("ghost", got("ghost_buster") && !stats_view().stats.races_finished == 0);
    expect("time attack's lap", stats_view().stats.track[0].best_lap == 79000);

    // Everything opened with the cheat: nothing until the championship opens it
    stats_unlock_cheat();
    r = start(RaceState::ARCADE, 0, STAT_MYSTERY_CAR);
    finish(r, 0);
    expect("mystery car by cheat", !got("mystery_guest"));

    // Money from a cheat: nothing of that championship, everything of the next
    auto round_of = [](int round, int track) { return start(RaceState::CHAMPIONSHIP, track, 1, 6, round); };
    r = start(RaceState::CHAMPIONSHIP, 0, 1, 6, 0, true);
    r.prize = 30000;
    finish(r, 0);
    r = round_of(3, 1);
    finish(r, 0);
    expect("money by cheat", !got("big_payday") && !got("next_block"));

    // The championship: radars, the money, the blocks
    static const int ORDER[] = {0, 4, 3, 1, 2, 5};
    for (int round = 0; round < 6; round++) {
        r = round_of(round, ORDER[round]);
        expect("next block", got("next_block") == (round >= 3));
        expect("no sweep yet", !got("clean_sweep"));
        r.radar_passes = 1, r.radar_over[0] = round ? 45 : 39;
        stats_tick(r, 16);
        if (!round) expect("smile", got("smile") && !got("lead_foot") && !got("hat_trick"));
        r.radar_passes = 3, r.radar_over[1] = r.radar_over[2] = 1;
        stats_tick(r, 16);
        expect("hat trick", got("hat_trick"));
        r.prize = 20500;
        finish(r, 0);
        expect("big payday", got("big_payday"));
        expect("lead foot", got("lead_foot") == (round > 0));
    }
    expect("18 radars", got("most_wanted") && stats_view().stats.radars_busted == 18 && stats_view().stats.hat_tricks == 6);
    expect("clean sweep", got("clean_sweep"));
    r = round_of(6, STAT_NEW_YORK);
    expect("not the championship yet", !got("speed_buster"));
    finish(r, 0);
    expect("speed buster", got("speed_buster"));
    r = start(RaceState::ARCADE, 0, STAT_MYSTERY_CAR);
    finish(r, 0);
    expect("mystery car", got("mystery_guest"));
    expect("one championship", stats_view().stats.championships >= 1);

    for (int car = 0; car < STAT_MYSTERY_CAR; car++) r = start(RaceState::ARCADE, 0, car), finish(r, 1);
    expect("ten cars", got("full_garage"));
    while (stats_view().stats.races_finished < 50) r = start(RaceState::ARCADE, 0, 1), finish(r, 1);
    expect("50 races", got("road_warrior") && !got("veteran"));
    r = start(RaceState::ARCADE, 0, 1);
    stats_tick(r, 5 * 3600 * 1000);
    expect("the pause is no time played", !got("veteran"));
    r.clock++;
    stats_tick(r, 5 * 3600 * 1000);
    expect("5 hours", got("veteran"));

    // Every one can be had, each told once, and they are there at the next start
    size_t n = achievement_table().size();
    expect("27 achievements", n == 27);
    expect("all of them", stats_take_new_achievements().size() == n && stats_take_new_achievements().empty());
    stats_save();
    Stats before = stats_view().stats;
    stats_init(save);
    StatsView after = stats_view();
    expect("kept", after.stats.races_finished == before.races_finished && after.stats.radars == before.radars &&
                       after.stats.track[0].best_lap == 79000);
    for (int64_t t : after.unlocked) expect("kept unlocked", t != 0);
    disk_flush();
    std::filesystem::remove_all(save);
    if (!failures) std::printf("stats: ok\n");
    return failures != 0;
}
