// Where the player's Speed Busters (GOG edition) is. The program reads its
// data from there and never copies it: build.bat records the folder in
// game.path next to the exe (tools/game.py), SPB_GAME_DIR overrides it.
#pragma once
#include <string>

namespace spb {

// The folder on the first non-empty line of a game.path text, without the
// quotes, spaces or trailing slashes a hand-written one may have
std::string parse_game_path(const std::string& text);

// True when the folder holds SpeedBusters.exe and DataBin
bool is_install(const std::string& dir);

// SPB_GAME_DIR, then game.path next to the program (exe_dir). Empty when
// neither names an install
std::string find_game_dir(const std::string& exe_dir);

}  // namespace spb
