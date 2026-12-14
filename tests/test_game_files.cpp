// The player's install is read and never written; what the game writes, changes
// or deletes goes to save/ and is what it finds there next time. And ini files
// as GetPrivateProfileString and WritePrivateProfileString treat them
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "../src/runtime/game_files.h"

namespace fs = std::filesystem;
static int failures = 0;

static void expect(const char* what, const std::string& got, const std::string& want) {
    if (got == want) return;
    std::printf("FAIL: %s: [%s], want [%s]\n", what, got.c_str(), want.c_str());
    failures++;
}
static void expect(const char* what, bool got) {
    if (got) return;
    std::printf("FAIL: %s\n", what);
    failures++;
}

static void put(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}
static std::string get(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return f ? std::string(std::istreambuf_iterator<char>(f), {}) : "(none)";
}
static std::string place(const std::string& guest) {
    std::string rel;
    return spb::files_resolve(guest, &rel) ? "<" + rel + ">" : "(outside)";
}
static std::string names(const std::string& pattern) {
    std::string out;
    for (const spb::FileEntry& e : spb::files_list(pattern)) out += e.name + ";";
    return out;
}

int main() {
    fs::path root = fs::temp_directory_path() / "spb_test_game_files";
    fs::remove_all(root);
    fs::path game = root / u8"Juegos de Niño", save = root / "save";
    put(game / "SPB.ini", "[GRAPHICS]\r\nResolution=2\r\n");
    put(game / "DataBin" / "a.bin", "aaaa");
    put(game / "DataBin" / "B.bin", "bbbb");
    std::u8string g8 = game.u8string(), s8 = save.u8string();
    spb::files_init(std::string(g8.begin(), g8.end()) + "\\", std::string(s8.begin(), s8.end()));

    // ---- paths
    expect("the folder itself", place("C:\\SpeedBusters"), "<>");
    expect("a relative path", place(".\\databin/a.bin"), "<databin\\a.bin>");
    expect("an absolute one, in any case", place("c:\\speedbusters\\DataBin\\a.bin"), "<DataBin\\a.bin>");
    expect("the real install's", place(spb::to_1252(game.wstring()) + "\\SPB.ini"), "<SPB.ini>");
    expect("a name that only starts the same", place("C:\\SpeedBusters2\\x"), "(outside)");
    expect("another place", place("D:\\x"), "(outside)");
    expect("up and out", place("..\\x"), "(outside)");
    expect("up and back", place("DataBin\\..\\SPB.ini"), "<SPB.ini>");
    expect("into a folder", spb::files_set_cwd("DataBin"));
    expect("from a folder", place("a.bin") + place("..\\SPB.ini"), "<DataBin\\a.bin><SPB.ini>");
    expect("into a folder that is not there", !spb::files_set_cwd("nowhere"));
    spb::files_set_cwd("");

    // ---- reading and writing
    expect("read from the install", spb::files_read("databin\\A.BIN"), "aaaa");
    expect("nothing made by reading", !fs::exists(save));
    expect("written", spb::files_write("DataBin\\a.bin", "mine"));
    expect("what was written is what is read", spb::files_read("DataBin\\a.bin"), "mine");
    expect("the install's stays", get(game / "DataBin" / "a.bin"), "aaaa");
    expect("opened to change it, copied first", !spb::files_for_writing("DataBin\\B.bin", true).empty());
    expect("the copy", get(save / "DataBin" / "B.bin"), "bbbb");
    expect("no such folder to write in", spb::files_for_writing("nowhere\\x", false).empty());
    expect("a folder made", spb::files_make_dir("Profiles") && !spb::files_make_dir("Profiles"));
    expect("written in it", spb::files_write("Profiles\\p.sav", "1"));
    expect("the install has none", !fs::exists(game / "Profiles"));
    expect("both folders' files, once each", names("DataBin\\*.bin"), "a.bin;B.bin;");
    expect("one name", names("databin\\b.*"), "B.bin;");

    // ---- deleting
    expect("deleted", spb::files_delete("DataBin\\a.bin"));
    expect("gone for the game", spb::files_find("DataBin\\a.bin").empty() && !spb::files_delete("DataBin\\a.bin"));
    expect("not listed", names("DataBin\\*.bin"), "B.bin;");
    expect("the install's is still there", get(game / "DataBin" / "a.bin"), "aaaa");
    expect("no marker listed", names("DataBin\\a*"), "");
    expect("written again", spb::files_write("DataBin\\a.bin", "new") && spb::files_read("DataBin\\a.bin") == "new");
    expect("listed again", names("DataBin\\*.bin"), "a.bin;B.bin;");

    // ---- ini
    const std::string ini = "; a comment\r\n[Graphics]\r\n Resolution = 2 \r\nName=\" two words \"\r\nEmpty=\r\n\r\n"
                            "[Other]\r\nResolution=9\r\n[graphics]\r\nLate=1\r\n";
    auto value = [&](const std::string& t, const char* s, const char* k) {
        std::string v;
        return spb::ini_get(t, s, k, &v) ? v : std::string("(none)");
    };
    expect("a value, in any case", value(ini, "GRAPHICS", "resolution"), "2");
    expect("a quoted one", value(ini, "Graphics", "Name"), " two words ");
    expect("an empty one", value(ini, "Graphics", "Empty"), "");
    expect("none", value(ini, "Graphics", "Nothing"), "(none)");
    expect("only the first section of a name", value(ini, "Graphics", "Late"), "(none)");
    expect("the keys", std::to_string(spb::ini_keys(ini, "Graphics").size()), "3");
    expect("the sections", std::to_string(spb::ini_sections(ini).size()), "3");
    std::string k = "Resolution", v = "5", k2 = "New";
    std::string t = spb::ini_set(ini, "GRAPHICS", &k, &v);
    expect("changed", value(t, "Graphics", "Resolution") + value(t, "Other", "Resolution"), "59");
    expect("the rest as it was", t.substr(0, 25) + t.substr(t.find("Name")), ini.substr(0, 25) + ini.substr(ini.find("Name")));
    t = spb::ini_set(ini, "Graphics", &k2, &v);
    expect("a new key, in its section", t.find("Empty=\r\nNew=5\r\n\r\n[Other]") != std::string::npos);
    expect("a new section", spb::ini_set("[A]\r\nb=1", "C", &k2, &v), "[A]\r\nb=1\r\n[C]\r\nNew=5\r\n");
    expect("a key removed", value(spb::ini_set(ini, "Graphics", &k, nullptr), "Graphics", "Resolution"), "(none)");
    expect("a section removed", value(spb::ini_set(ini, "Other", nullptr, nullptr), "Other", "Resolution"), "(none)");

    fs::remove_all(root);
    if (failures == 0) std::printf("test_game_files: ok\n");
    return failures ? 1 : 0;
}
