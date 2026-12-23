// See player_records.h. A .rcd is 94 bytes: the track's name (20 bytes), the pilot's (20), then at 40
// the best lap and race of the championship, at 48 each radar's best speed and prize (8 of each),
// at 88 the best lap and race of arcade, at 90 time attack's lap. Times in 1/65536 s, 0 none.
#include "player_records.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "game_files.h"

namespace spb {
namespace {

constexpr size_t PAD = 0x400, RCD = 0x94;

// The first `most` bytes of one of the game's files
std::vector<unsigned char> head_of(const std::string& rel, size_t most) {
    std::vector<unsigned char> data;
#ifdef _WIN32
    const std::wstring at = files_find(rel);
    if (FILE* f = at.empty() ? nullptr : _wfopen(at.c_str(), L"rb")) {
        data.resize(most);
        data.resize(fread(data.data(), 1, most, f));
        fclose(f);
    }
#else
    const std::string all = files_read(rel);
    data.assign(all.begin(), all.begin() + (std::ptrdiff_t)std::min(most, all.size()));
#endif
    return data;
}

int track_of(const std::string& name) {     // (three letters tell them apart, "NewYork" or "New York")
    static const char* const START[STAT_TRACKS] = {"CAL", "CAN", "COL", "LOU", "MEX", "NEV", "NEW"};
    for (int t = 0; t < STAT_TRACKS; t++) {
        bool same = name.size() >= 3;
        for (size_t i = 0; same && i < 3; i++) same = std::toupper((unsigned char)name[i]) == START[t][i];
        if (same) return t;
    }
    return -1;
}

}  // namespace

std::vector<unsigned char> record_pad2(const std::vector<unsigned char>& file) {
    std::vector<unsigned char> pad(PAD);
    for (size_t i = 0, at = 0; i < PAD; i++) {
        at += 0x400;
        if (at >= file.size()) return {};
        const unsigned b = file[at++];
        pad[i] = (unsigned char)(i ? pad[i - 1] ^ (b + i) : b);
    }
    return pad;
}

std::string record_decode(const std::string& data, const std::vector<unsigned char>& pad1, const std::vector<unsigned char>& pad2) {
    if (pad1.size() < PAD || pad2.size() < PAD) return {};
    std::string out = data;
    for (size_t i = 0; i < data.size(); i++) {
        const uint32_t j = RECORD_KEY + (uint32_t)i, q = j & 0x3ff;
        uint32_t c = (unsigned char)data[i];
        switch (j & 3) {
        case 0: c = ~c; break;
        case 1: c = c >> 2 | c << 6; break;
        case 2: c = 0u - c; break;
        default: c = c << 2 | c >> 6; break;
        }
        out[i] = (char)(((c - (uint32_t)(pad1[q] ^ pad2[q])) ^ RECORD_KEY) & 255);
    }
    return out;
}

bool record_read(const std::string& plain, Stats::Track* t) {
    if (plain.size() < RCD || track_of(plain) < 0) return false;
    auto ms = [&](size_t at) {
        int32_t v;
        memcpy(&v, plain.data() + at, 4);
        return v > 0 && v < 3600 * 65536 / 2 ? ((int64_t)v * 1000 + 0x8000) >> 16 : 0;   // (over half an hour: none)
    };
    auto best = [](int64_t& b, int64_t v) {
        if (v && (!b || v < b)) b = v;
    };
    best(t->best_lap, ms(0x40)), best(t->best_lap, ms(0x88)), best(t->best_lap, ms(0x90));
    best(t->best_time, ms(0x44)), best(t->best_time, ms(0x8c));
    return true;
}

void player_records(const std::string& name, Stats& s) {
    static const std::vector<unsigned char> pad1 = head_of("DataBin\\Video\\SBintro.bin", PAD),
                                            pad2 = record_pad2(head_of("DataBin\\Video\\SBintro.avi", PAD * (PAD + 1)));
    if (name.empty() || pad1.size() < PAD || pad2.empty()) return;
    for (const FileEntry& dir : files_list("PlayerData\\records\\*")) {
        const int t = track_of(dir.name);
        if (t < 0) continue;
        const std::string data = files_read("PlayerData\\records\\" + dir.name + "\\" + name + ".rcd");
        if (!data.empty()) record_read(record_decode(data, pad1, pad2), &s.track[t]);
    }
}

}  // namespace spb
