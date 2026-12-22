// Records and achievements (stats.h).
//
// Everything comes from RaceState, once a picture. A race with one of the game's cheats counts
// nothing, nor does one over the network, nor a championship with money from one;
// what the cheat that opens every track and car opened
// counts only once the player has got as far as opens it.
// What the window shows is a copy taken under a mutex.
#include "stats.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>

#include "disk_writer.h"

namespace {

constexpr int64_t HOUR = 3600 * 1000;
constexpr int BLOCK_RACES = 3;      // the championship's first block
constexpr int64_t SAVE_EVERY = 5 * 60 * 1000;   // only the time played went up

const std::vector<AchievementInfo> TABLE = {
    {"first_finish", L"FIRST FINISH", L"Finish a race", 1},
    {"smile", L"SMILE FOR THE CAMERA", L"Bust a radar in the championship", 1},
    {"off_the_map", L"OFF THE MAP", L"Take a shortcut", 1},
    {"winner", L"WINNER", L"Win a race", 1},
    {"last_gasp", L"LAST GASP", L"Reach an arcade checkpoint with less than 1 second left", 1},
    {"ghost_buster", L"GHOST BUSTER", L"Beat your own ghost in time attack", 1},
    {"storm_chaser", L"STORM CHASER", L"Win an arcade race in rain or snow", 1},
    {"limping_home", L"LIMPING HOME", L"Finish a race with less than 25% of the car left", 1},
    {"stick_shift", L"STICK SHIFT", L"Win a race with the manual gearbox", 1},
    {"mirror", L"MIRROR, MIRROR", L"Win an arcade race on a mirrored track", 1},
    {"wrong_way", L"WRONG WAY", L"Win an arcade race on a reversed track", 1},
    {"dry_tank", L"DRY TANK", L"Win a race without using nitro", 1},
    {"wire_to_wire", L"WIRE TO WIRE", L"Win a race, leading at the end of every lap", 1},
    {"lead_foot", L"LEAD FOOT", L"Bust a radar by 40 km/h (25 mph) or more", 40},
    {"hat_trick", L"HAT TRICK", L"Bust all three radars in one race", 1},
    {"big_payday", L"BIG PAYDAY", L"Win 20,000 in one championship race", 20000},
    {"next_block", L"NEXT BLOCK", L"Finish in the top three in all three races of the first block", 1},
    {"full_garage", L"FULL GARAGE", L"Finish a race with ten different cars", STAT_CARS - 1},
    {"hard_driver", L"HARD DRIVER", L"Win an arcade race on hard", 1},
    {"coast_to_coast", L"COAST TO COAST", L"Win an arcade race on all six main tracks", STAT_MAIN_TRACKS},
    {"local_knowledge", L"LOCAL KNOWLEDGE", L"Find all 12 shortcuts", STAT_SHORTCUTS},
    {"most_wanted", L"MOST WANTED", L"Bust all 18 radars, over as many championships as you need", STAT_MAIN_TRACKS * STAT_RADARS},
    {"clean_sweep", L"CLEAN SWEEP", L"Win the first six races of one championship", 1},
    {"speed_buster", L"SPEED BUSTER", L"Win New York and the championship", 1},
    {"mystery_guest", L"MYSTERY GUEST", L"Win a race with the mystery car", 1},
    {"road_warrior", L"ROAD WARRIOR", L"Finish 50 races", 50},
    {"veteran", L"VETERAN", L"Race for 5 hours", 5 * HOUR},
};

int64_t raw_progress(const Stats& s, const std::string& k) {
    if (k == "first_finish" || k == "road_warrior") return s.races_finished;
    if (k == "smile") return s.radars_busted;
    if (k == "off_the_map" || k == "local_knowledge") return stats_bits((uint32_t)s.shortcuts);
    if (k == "winner") return s.races_won;
    if (k == "last_gasp") return s.last_gasps;
    if (k == "ghost_buster") return s.ghosts_beaten;
    if (k == "storm_chaser") return s.wet_wins;
    if (k == "limping_home") return s.limps;
    if (k == "stick_shift") return s.manual_wins;
    if (k == "mirror") return s.mirror_wins;
    if (k == "wrong_way") return s.reverse_wins;
    if (k == "dry_tank") return s.dry_tank_wins;
    if (k == "wire_to_wire") return s.led_wins;
    if (k == "lead_foot") return s.best_radar_over;
    if (k == "hat_trick") return s.hat_tricks;
    if (k == "big_payday") return s.best_prize;
    if (k == "next_block") return s.blocks;
    if (k == "full_garage") return stats_bits((uint32_t)s.cars_finished & ((1u << STAT_MYSTERY_CAR) - 1));
    if (k == "hard_driver") return s.hard_wins;
    if (k == "coast_to_coast") return stats_bits((uint32_t)s.tracks_won & ((1u << STAT_MAIN_TRACKS) - 1));
    if (k == "most_wanted") return stats_bits((uint32_t)s.radars);
    if (k == "clean_sweep") return s.sweeps;
    if (k == "speed_buster") return s.championships_won;
    if (k == "mystery_guest") return s.mystery_wins;
    if (k == "veteran") return s.play_time;
    return 0;
}

// How far in the championship opens a track or a car in ARCADE (menu.dll's 0x10012780 and 0x100127c0)
int opens_at(int track, int car) {
    static const int TRACK[STAT_TRACKS] = {0, 3, 3, 0, 0, 3, 6};
    static const int CAR[STAT_CARS] = {0, 0, 0, 3, 1, 0, 0, 3, 0, 3, 7};
    return std::max(track >= 0 && track < STAT_TRACKS ? TRACK[track] : 0, car >= 0 && car < STAT_CARS ? CAR[car] : 0);
}

// ---- Files: "key = value" lines ----

struct Ini {
    std::vector<std::pair<std::string, int64_t>> rows;
    void put(const std::string& k, int64_t v) { rows.push_back({k, v}); }
    void save(const std::string& path) const {   // (by the disk writer's thread)
        std::string text;
        for (auto& [k, v] : rows) text += k + " = " + std::to_string(v) + "\n";
        disk_replace(path, std::move(text));
    }
    static Ini load(const std::string& path) {
        Ini ini;
#ifdef _WIN32
        FILE* f = _wfopen(std::filesystem::u8path(path).c_str(), L"r");
#else
        FILE* f = fopen(path.c_str(), "r");
#endif
        if (f) {
            char line[256], key[128];
            long long v;
            while (fgets(line, sizeof(line), f))
                if (sscanf(line, " %127[^= ] = %lld", key, &v) == 2) ini.put(key, v);
            fclose(f);
        }
        return ini;
    }
};

// Every field of Stats under its name in save/stats.ini
template <class F>
void each_field(Stats& s, F&& f) {
    f("play_time", s.play_time);
    f("races_started", s.races_started), f("races_finished", s.races_finished), f("races_won", s.races_won);
    f("championships", s.championships), f("championships_won", s.championships_won), f("furthest", s.furthest);
    f("blocks", s.blocks), f("sweeps", s.sweeps);
    f("radars_busted", s.radars_busted), f("best_radar_over", s.best_radar_over), f("best_prize", s.best_prize);
    f("cars_finished", s.cars_finished), f("tracks_won", s.tracks_won), f("radars", s.radars), f("shortcuts", s.shortcuts);
    f("manual_wins", s.manual_wins), f("mirror_wins", s.mirror_wins), f("reverse_wins", s.reverse_wins);
    f("wet_wins", s.wet_wins), f("dry_tank_wins", s.dry_tank_wins), f("led_wins", s.led_wins), f("hard_wins", s.hard_wins);
    f("mystery_wins", s.mystery_wins), f("limps", s.limps), f("last_gasps", s.last_gasps);
    f("ghosts_beaten", s.ghosts_beaten), f("hat_tricks", s.hat_tricks), f("unlock_cheat", s.unlock_cheat), f("champ_cheat", s.champ_cheat);
    static const char* const KEYS[STAT_TRACKS] = {"california", "canada", "colorado", "louisiana", "mexico", "nevada", "new_york"};
    for (int i = 0; i < STAT_TRACKS; i++) {
        f(std::string(KEYS[i]) + "_best_lap", s.track[i].best_lap);
        f(std::string(KEYS[i]) + "_best_time", s.track[i].best_time);
    }
}

void keep_best(int64_t& best, int64_t t) {
    if (t > 0 && (best == 0 || t < best)) best = t;
}

// ---- save/achievements.json: the table with the progress and unlock times ----
// Written for the launcher (NicoLauncher), which shows them on the game's page without knowing this
// game's table; the format is in its docs/manifest.md. Nothing reads it back.

void json_string(std::string& out, const wchar_t* w) {      // (the table is plain ASCII)
    out += '"';
    for (; *w; w++) {
        if (*w == L'"' || *w == L'\\') out += '\\';
        out += char(*w);
    }
    out += '"';
}

struct Tracker {
    bool on = false;
    std::mutex mutex;   // everything below: the window reads copies
    std::string save_dir;
    Stats stats;
    std::vector<int64_t> unlocked;
    std::vector<int> fresh;   // unlocked, not yet announced

    // The game's thread
    RaceState was;
    bool racing = false, cheated = false;       // this race
    bool counted = false, done = false;         // ... its start, and its end
    bool led = false;                           // first at the end of every lap so far
    bool dirty = false;     // a record, a count or an achievement changed: saved at once
    int64_t played = 0;     // only the time played went up: saved every few minutes

    std::string file(const char* name) const { return save_dir + "/" + name; }

    void load() {
        stats = Stats{};
        Ini ini = Ini::load(file("stats.ini"));
        each_field(stats, [&](const std::string& k, auto& field) {
            for (auto& [key, v] : ini.rows)
                if (key == k) field = decltype(+field)(v);
        });
        unlocked.assign(TABLE.size(), 0);
        Ini a = Ini::load(file("achievements.ini"));
        for (size_t i = 0; i < TABLE.size(); i++)
            for (auto& [key, v] : a.rows)
                if (key == TABLE[i].key) unlocked[i] = v;
    }

    void write_json() {
        std::string out = "{\n  \"schema\": 1,\n  \"achievements\": [\n";
        for (size_t i = 0; i < TABLE.size(); i++) {
            const AchievementInfo& a = TABLE[i];
            int64_t p = unlocked[i] ? a.goal : std::clamp<int64_t>(raw_progress(stats, a.key), 0, a.goal);
            out += "    {\"id\": \"" + std::string(a.key) + "\", \"name\": ";
            json_string(out, a.name);
            out += ", \"description\": ";
            json_string(out, a.text);
            out += ", \"goal\": " + std::to_string(a.goal) + ", \"progress\": " + std::to_string(p);
            if (std::string(a.key) == "veteran") {
                char b[48];
                snprintf(b, sizeof b, "%dh %02dm / %dh", int(p / HOUR), int(p / 60000 % 60), int(a.goal / HOUR));
                out += std::string(", \"progress_text\": \"") + b + "\"";
            }
            out += ", \"unlocked\": " + std::to_string(unlocked[i]) + "}";
            out += i + 1 < TABLE.size() ? ",\n" : "\n";
        }
        out += "  ]\n}\n";
        disk_replace(file("achievements.json"), std::move(out));
    }

    void save() {
        Ini ini, a;
        each_field(stats, [&](const std::string& k, auto& field) { ini.put(k, int64_t(field)); });
        for (size_t i = 0; i < TABLE.size(); i++)
            if (unlocked[i]) a.put(TABLE[i].key, unlocked[i]);
        ini.save(file("stats.ini"));
        a.save(file("achievements.ini"));
        write_json();
        dirty = false;
        played = 0;
    }

    // With the mutex held
    void check_achievements() {
        for (size_t i = 0; i < TABLE.size(); i++)
            if (!unlocked[i] && raw_progress(stats, TABLE[i].key) >= TABLE[i].goal) {
                unlocked[i] = int64_t(time(nullptr));
                fresh.push_back(int(i));
                dirty = true;
                printf("[achievements] unlocked: %ls\n", TABLE[i].name);
            }
    }

    // How far the championship has got, with these races from the first in the top three and won
    void progress(const RaceState& r, int podiums, int wins) {
        if (podiums >= BLOCK_RACES) stats.blocks = 1, stats.furthest = std::max(stats.furthest, BLOCK_RACES);
        if (wins >= STAT_MAIN_TRACKS) stats.sweeps = 1, stats.furthest = std::max(stats.furthest, STAT_MAIN_TRACKS);
        stats.furthest = std::max(stats.furthest, std::min(r.round, STAT_MAIN_TRACKS));
    }

    void finish(const RaceState& r) {
        const bool won = r.position == 0 && (r.cars > 1 || r.mode == RaceState::CHAMPIONSHIP), normal = !r.reverse && !r.mirror;
        printf("[achievements] race finished: track %d, mode %d, car %d, place %d of %d, %.2f s, lap %.2f s, health %d%%, nitro %.1f s%s\n",
               r.track, r.mode, r.car, r.position + 1, r.cars, r.time / 1000.0, r.best_lap / 1000.0, r.health, r.nitro / 1000.0,
               cheated ? " (not counted)" : "");
        if (cheated) return;
        dirty = true;
        stats.races_finished++;
        if (r.car >= 0 && r.car < STAT_CARS) stats.cars_finished |= 1 << r.car;
        if (normal) keep_best(stats.track[r.track].best_time, r.time), keep_best(stats.track[r.track].best_lap, r.best_lap);
        if (r.damage && r.health < 25) stats.limps++;
        if (r.mode == RaceState::CHAMPIONSHIP) {
            stats.best_prize = std::max(stats.best_prize, r.prize);
            // (its race among the first ones: this one is not in podiums and wins yet)
            progress(r, r.podiums + (r.podiums == r.round && r.position < 3), r.wins + (r.wins == r.round && won));
            // New York's finish line opens the mystery car, first or not
            if (r.track == STAT_NEW_YORK) stats.furthest = STAT_TRACKS;
        }
        if (!won) return;
        stats.races_won++;
        if (r.manual) stats.manual_wins++;
        if (r.nitro <= 0) stats.dry_tank_wins++;
        if (led) stats.led_wins++;
        if (r.car == STAT_MYSTERY_CAR) stats.mystery_wins++;
        if (r.mode == RaceState::ARCADE) {
            stats.tracks_won |= 1 << r.track;
            if (r.wet) stats.wet_wins++;
            if (r.mirror) stats.mirror_wins++;
            if (r.reverse) stats.reverse_wins++;
            if (r.difficulty == 2) stats.hard_wins++;
        } else if (r.track == STAT_NEW_YORK) {
            stats.championships_won++;
        }
    }

    bool tick(const RaceState& r, int64_t ms) {
        std::lock_guard<std::mutex> lock(mutex);
        const bool valid = r.on && r.track >= 0 && r.track < STAT_TRACKS &&
                           (r.mode == RaceState::ARCADE || r.mode == RaceState::TIME_ATTACK || r.mode == RaceState::CHAMPIONSHIP);
        if (!valid) {
            racing = false;
            if (dirty || played) save();
            was = r;
            return false;
        }
        // Another race, or the same one again: its clock (time attack's: its laps) went back. One that is
        // over when it is first seen was counted before (the game goes back to it from its replay)
        const bool race = r.mode != RaceState::TIME_ATTACK, champ = r.mode == RaceState::CHAMPIONSHIP;
        const bool begins = (!racing || r.track != was.track || r.laps < was.laps || (race && r.clock < was.clock)) && !r.finished && !r.out;
        if (!begins && (!racing || r.track != was.track || (race && r.clock < was.clock))) {
            racing = false;     // (one started again whose end the game has not cleared yet: at the next picture)
            was = r;
            return false;
        }
        if (begins) {
            if (champ && r.round == 0 && !racing) stats.champ_cheat = r.rich;   // another championship
            racing = led = true;
            counted = done = false;
            cheated = r.online || (stats.unlock_cheat && r.mode != RaceState::CHAMPIONSHIP && stats.furthest < opens_at(r.track, r.car));
            was = r;
            printf("[achievements] race: track %d, mode %d, car %d, round %d\n", r.track, r.mode, r.car, r.round);
        }
        if (champ && r.cheated_on && !stats.champ_cheat) stats.champ_cheat = 1, dirty = true;
        cheated |= r.cheated || r.cheated_on || (champ && stats.champ_cheat);
        if (!cheated && !done && r.clock > 0) {
            if (r.clock != was.clock) stats.play_time += ms, played += ms;      // (not in the pause)
            if (!counted) {     // it is under way
                counted = dirty = true;
                if (race) stats.races_started++;
                if (champ && r.round == 0) stats.championships++;
                if (champ) progress(r, r.podiums, r.wins);     // (one saved before)
            }
            // (the shortcuts of the race before are still there until the caller forgets them)
            if (uint32_t took = begins ? 0 : r.shortcuts & STAT_SHORTCUTS_OF[r.track]) {
                int bits = 0;
                for (uint32_t b = 0, k = 0; b < 5; b++)
                    if (STAT_SHORTCUTS_OF[r.track] >> b & 1) {
                        if (took >> b & 1) bits |= 1 << (r.track * 4 + (int)k);
                        k++;
                    }
                if (bits & ~stats.shortcuts) stats.shortcuts |= bits, dirty = true;
            }
            if (champ && r.radar_passes > was.radar_passes && r.track < STAT_MAIN_TRACKS) {
                stats.radars_busted += r.radar_passes - was.radar_passes;
                int all = 0;
                for (int i = 0; i < STAT_RADARS; i++)
                    if (r.radar_over[i] > 0) {
                        all++;
                        stats.radars |= 1 << (r.track * STAT_RADARS + i);
                        stats.best_radar_over = std::max(stats.best_radar_over, r.radar_over[i]);
                    }
                int before = 0;
                for (int over : was.radar_over) before += over > 0;
                if (all == STAT_RADARS && before < STAT_RADARS) stats.hat_tricks++;
                printf("[achievements] radar: %d passes, over by %d, %d, %d km/h\n", r.radar_passes, r.radar_over[0], r.radar_over[1], r.radar_over[2]);
                dirty = true;
            }
            // A checkpoint reached, with this much left (the first line crossed adds nothing)
            if (r.mode == RaceState::ARCADE && r.spare > was.spare && r.spare - was.spare < 1000) stats.last_gasps++, dirty = true;
            if (r.laps > was.laps) {
                if (r.position != 0) led = false;
                // (a better lap is the ghost's from here on: the one raced against is the picture before's)
                if (!race && was.ghost > 0 && r.last_lap > 0 && r.last_lap < was.ghost) stats.ghosts_beaten++;
                if (!race && !r.reverse && !r.mirror) keep_best(stats.track[r.track].best_lap, r.last_lap);
                dirty = true;
            }
        }
        if (race && !done && r.finished && !r.out) {
            finish(r);
            done = true;
        }
        if (race && r.out && !done) done = true;
        was = r;
        check_achievements();
        if (dirty || played > SAVE_EVERY) save();
        return begins;
    }
};

Tracker g;

}  // namespace

int stats_bits(uint32_t v) {
    int n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}

const std::vector<AchievementInfo>& achievement_table() { return TABLE; }

int64_t achievement_progress(const Stats& s, int index) {
    const AchievementInfo& a = TABLE[size_t(index)];
    return std::clamp<int64_t>(raw_progress(s, a.key), 0, a.goal);
}

void stats_init(const std::string& save) {
    std::lock_guard<std::mutex> lock(g.mutex);
    g.save_dir = save;
    g.load();
    g.write_json();     // for the launcher, from the first launch of a new build
    g.on = true;
}

void stats_save() {
    if (g.on) {
        std::lock_guard<std::mutex> lock(g.mutex);
        g.save();
    }
    disk_flush();
}

StatsView stats_view() {
    std::lock_guard<std::mutex> lock(g.mutex);
    StatsView v{g.stats, g.unlocked};
    v.unlocked.resize(TABLE.size(), 0);
    return v;
}

std::vector<int> stats_take_new_achievements() {
    std::lock_guard<std::mutex> lock(g.mutex);
    std::vector<int> r;
    r.swap(g.fresh);
    return r;
}

void stats_unlock_cheat() {
    std::lock_guard<std::mutex> lock(g.mutex);
    if (g.on && g.stats.furthest < STAT_TRACKS) g.stats.unlock_cheat = 1, g.dirty = true;
}

bool stats_tick(const RaceState& r, int64_t ms) { return g.on && g.tick(r, ms); }
