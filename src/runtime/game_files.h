// The game's files: the player's install, never written to, and our own
// save/ folder over it.
//
// The game believes it lives in C:\SpeedBusters, the same on every PC (so the
// install can be anywhere, with any letters in its path). Whatever it reads
// comes from save/ when it wrote it before, and from the install otherwise;
// whatever it writes goes to save/. A file of the install that it deletes
// stays there, hidden by a marker in save/.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace spb {

// What the game is told: its folder, and the prefix of its absolute paths
constexpr const char* GUEST_DIR = "C:\\SpeedBusters";

// Both in UTF-8. save_dir is made when something is first written
void files_init(const std::string& game_dir, const std::string& save_dir);

// A path as the game writes it (code page 1252; relative to its current
// folder, or absolute) as the file's place in the game's folder: "DataBin\x",
// "" for the folder itself. False when it is somewhere else on the disk
bool files_resolve(const std::string& guest_path, std::string* rel);

// The game's current folder, as a place in the game's folder
std::string files_cwd();
bool files_set_cwd(const std::string& rel);     // false when there is no such folder

// Where a file or folder is on the real disk: save/'s, the install's; empty when neither has it
std::wstring files_find(const std::string& rel, bool* from_install = nullptr);

// Where to write a file: in save/, with the folders above it made. With `copy`,
// the install's file is copied there first if save/ has none of its own (opened
// to change it, not to start it again). Empty when the folder it goes in does not exist
std::wstring files_for_writing(const std::string& rel, bool copy);

// False when there is no such file
bool files_delete(const std::string& rel);
bool files_make_dir(const std::string& rel);

// What FindFirstFile and FindNextFile hand out, in the order of the disk (by
// name): both folders' entries, each name once
struct FileEntry {
    std::string name;                           // code page 1252
    uint32_t attributes;
    uint64_t created, accessed, written, size;  // times as FILETIME
};
std::vector<FileEntry> files_list(const std::string& rel_pattern);

// One file's content, empty when there is none
std::string files_read(const std::string& rel);
bool files_write(const std::string& rel, const std::string& content);

// ---- ini files, as GetPrivateProfileString and WritePrivateProfileString read them
// Sections and keys in any case; the first one found counts; a value's outer
// spaces and one pair of quotes around it are not part of it
bool ini_get(const std::string& text, const std::string& section, const std::string& key, std::string* value);
std::vector<std::string> ini_sections(const std::string& text);
std::vector<std::string> ini_keys(const std::string& text, const std::string& section);
// value null removes the key; key null, the whole section. The rest of the text stays as it is
std::string ini_set(const std::string& text, const std::string& section, const std::string* key,
                    const std::string* value);

// Code page 1252 (the game's text) to UTF-16 and back
std::wstring from_1252(const std::string& s);
std::string to_1252(const std::wstring& s);

}  // namespace spb
