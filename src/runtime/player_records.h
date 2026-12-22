// The player's own bests, which the game keeps for each track in PlayerData/records/<track>/<name>.rcd
// (menu "records"): the ones from before our records (stats.h) are there too.
#pragma once
#include <string>
#include <vector>

#include "stats.h"

namespace spb {

// The game's cipher for its record files, both ways undone with the first 400 bytes of one of its
// own files (pad1) and some of another (pad2: record_pad2)
constexpr unsigned RECORD_KEY = 0xa754abcd;
std::vector<unsigned char> record_pad2(const std::vector<unsigned char>& file);
std::string record_decode(const std::string& data, const std::vector<unsigned char>& pad1, const std::vector<unsigned char>& pad2);

// A decoded .rcd; false when it is not one
bool record_read(const std::string& plain, Stats::Track* t);

// Every track's, better than what `s` has: put there
void player_records(const std::string& name, Stats& s);

}  // namespace spb
