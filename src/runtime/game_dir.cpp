#include "game_dir.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace spb {

std::string parse_game_path(const std::string& text) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        // a UTF-8 BOM, from Notepad
        if (line.rfind("\xEF\xBB\xBF", 0) == 0) line.erase(0, 3);
        const char* ws = " \t\r\n\"";
        size_t a = line.find_first_not_of(ws);
        if (a == std::string::npos) continue;
        size_t b = line.find_last_not_of(ws);
        line = line.substr(a, b - a + 1);
        while (line.size() > 3 && (line.back() == '\\' || line.back() == '/')) line.pop_back();
        return line;
    }
    return {};
}

bool is_install(const std::string& dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    fs::path p = fs::u8path(dir);
    return fs::is_regular_file(p / "SpeedBusters.exe", ec) && fs::is_directory(p / "DataBin", ec);
}

std::string find_game_dir(const std::string& exe_dir) {
    if (const char* env = std::getenv("SPB_GAME_DIR"); env && is_install(env)) return env;
    std::ifstream f(fs::u8path(exe_dir) / "game.path", std::ios::binary);
    if (!f) return {};
    std::stringstream ss;
    ss << f.rdbuf();
    std::string d = parse_game_path(ss.str());
    return is_install(d) ? d : std::string();
}

}  // namespace spb
