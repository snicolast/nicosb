// KERNEL32's files, folders and ini files, over game_files.h: read from the
// player's install, written to save/.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_files.h"
#include "winapi.h"

namespace spb {
namespace {

// The guest's path as a place in the game's folder; anywhere else on the disk
// there is nothing for the game, and once said it is not said again
bool resolve(const std::string& path, std::string* rel) {
    if (files_resolve(path, rel)) return true;
    static std::mutex mutex;
    static std::vector<std::string> told;
    std::lock_guard<std::mutex> lock(mutex);
    if (std::find(told.begin(), told.end(), path) == told.end()) {
        told.push_back(path);
        std::printf("files: the game looks outside its folder: %s\n", path.c_str());
    }
    return false;
}

constexpr uint32_t INVALID = 0xffffffffu;

// ---- files -----------------------------------------------------------------------
void CreateFileA_(Ctx* c) {
    // (name, access, share, security, disposition, flags, template)
    std::string rel;
    uint32_t access = ARG(1), disposition = ARG(4);
    c->eax = INVALID;
    if (!resolve(guest_str(ARG(0)), &rel)) return set_error(c, ERROR_PATH_NOT_FOUND);
    std::wstring at = files_find(rel);
    bool there = !at.empty();
    if (disposition == CREATE_NEW && there) return set_error(c, ERROR_FILE_EXISTS);
    if ((disposition == OPEN_EXISTING || disposition == TRUNCATE_EXISTING) && !there)
        return set_error(c, ERROR_FILE_NOT_FOUND);
    bool changes = (access & (GENERIC_WRITE | GENERIC_ALL)) || !(disposition == OPEN_EXISTING || (disposition == OPEN_ALWAYS && there));
    if (changes) {
        at = files_for_writing(rel, disposition == OPEN_EXISTING || disposition == OPEN_ALWAYS);
        if (at.empty()) return set_error(c, ERROR_PATH_NOT_FOUND);
        if (disposition == TRUNCATE_EXISTING) disposition = CREATE_ALWAYS;
    }
    // (read one way and the other: the guest's own handles, whatever it says of sharing;
    // and never overlapped: ReadFile below answers at once)
    HANDLE h = CreateFileW(at.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return set_error(c, GetLastError());
    set_error(c, there && (ARG(4) == CREATE_ALWAYS || ARG(4) == OPEN_ALWAYS) ? ERROR_ALREADY_EXISTS : 0);
    c->eax = handle_new(new HostObject(HostObject::FILE_, h));
}

// The file behind a handle; sets the error and the result otherwise
HANDLE file_of(Ctx* c, uint32_t h, uint32_t result) {
    HostObject* o = handle_get(h, HostObject::FILE_);
    if (o) return o->h;
    set_error(c, ERROR_INVALID_HANDLE);
    c->eax = result;
    return nullptr;
}

// ReadFile and WriteFile: (file, buffer, size, done, overlapped)
void transfer(Ctx* c, bool write) {
    HANDLE h = file_of(c, ARG(0), 0);
    if (!h) return;
    uint32_t over = ARG(4);
    if (over) {                         // an asynchronous one: at the place it says, done when we return
        LARGE_INTEGER at;
        at.LowPart = RD32(over + 8);
        at.HighPart = (LONG)RD32(over + 12);
        SetFilePointerEx(h, at, nullptr, FILE_BEGIN);
    }
    DWORD n = 0;
    BOOL ok = write ? WriteFile(h, g_guest + ARG(1), ARG(2), &n, nullptr) : ReadFile(h, g_guest + ARG(1), ARG(2), &n, nullptr);
    if (!ok) set_error(c, GetLastError());
    if (ARG(3)) WR32(ARG(3), n);
    if (over) {
        WR32(over, 0);
        WR32(over + 4, n);
        if (HostObject* e = handle_get(RD32(over + 16), HostObject::EVENT)) SetEvent(e->h);
        if (ok && !write && !n && ARG(2)) {
            set_error(c, ERROR_HANDLE_EOF);
            ok = FALSE;
        }
    }
    c->eax = ok ? 1 : 0;
}
void ReadFile_(Ctx* c) { transfer(c, false); }
void WriteFile_(Ctx* c) { transfer(c, true); }
void GetOverlappedResult_(Ctx* c) {
    // (file, overlapped, done, wait): ours end before ReadFile returns
    WR32(ARG(2), RD32(ARG(1) + 4));
    c->eax = 1;
}

void SetFilePointer_(Ctx* c) {
    // (file, distance, high part, from)
    HANDLE h = file_of(c, ARG(0), INVALID);
    if (!h) return;
    LONG high = ARG(2) ? (LONG)RD32(ARG(2)) : 0;
    SetLastError(0);
    c->eax = SetFilePointer(h, (LONG)ARG(1), ARG(2) ? &high : nullptr, ARG(3));
    if (c->eax == INVALID || ARG(2)) set_error(c, GetLastError());
    if (ARG(2)) WR32(ARG(2), (uint32_t)high);
}
void GetFileSize_(Ctx* c) {
    HANDLE h = file_of(c, ARG(0), INVALID);
    if (!h) return;
    DWORD high = 0;
    c->eax = GetFileSize(h, &high);
    if (ARG(1)) WR32(ARG(1), high);
}
void SetEndOfFile_(Ctx* c) {
    if (HANDLE h = file_of(c, ARG(0), 0)) c->eax = SetEndOfFile(h) ? 1 : 0;
}
void FlushFileBuffers_(Ctx* c) {
    if (file_of(c, ARG(0), 0)) c->eax = 1;
}
void GetFileType_(Ctx* c) {
    c->eax = handle_get(ARG(0), HostObject::FILE_) ? FILE_TYPE_DISK : FILE_TYPE_UNKNOWN;
}

void DeleteFileA_(Ctx* c) {
    std::string rel;
    c->eax = resolve(guest_str(ARG(0)), &rel) && files_delete(rel) ? 1 : 0;
    if (!c->eax) set_error(c, ERROR_FILE_NOT_FOUND);
}
void MoveFileA_(Ctx* c) {
    // (from, to): whole files, within the game's folder
    std::string from, to;
    c->eax = 0;
    if (!resolve(guest_str(ARG(0)), &from) || !resolve(guest_str(ARG(1)), &to) || files_find(from).empty())
        return set_error(c, ERROR_FILE_NOT_FOUND);
    if (!files_find(to).empty()) return set_error(c, ERROR_ALREADY_EXISTS);
    if (!files_write(to, files_read(from))) return set_error(c, ERROR_PATH_NOT_FOUND);
    files_delete(from);
    c->eax = 1;
}

// ---- folders, attributes --------------------------------------------------------------
void GetFileAttributesA_(Ctx* c) {
    std::string rel;
    c->eax = INVALID;
    std::wstring at;
    if (resolve(guest_str(ARG(0)), &rel)) at = files_find(rel);
    if (!at.empty()) c->eax = GetFileAttributesW(at.c_str());
    if (c->eax == INVALID) set_error(c, ERROR_FILE_NOT_FOUND);
    // an install can be read-only (a copy of a CD); what the game writes goes to save/ anyway
    else if (!(c->eax & FILE_ATTRIBUTE_DIRECTORY)) c->eax = FILE_ATTRIBUTE_NORMAL;
}
void SetFileAttributesA_(Ctx* c) {
    std::string rel;            // nothing to keep: every file is an ordinary one
    c->eax = resolve(guest_str(ARG(0)), &rel) && !files_find(rel).empty() ? 1 : 0;
    if (!c->eax) set_error(c, ERROR_FILE_NOT_FOUND);
}
void CreateDirectoryA_(Ctx* c) {
    std::string rel;
    c->eax = 0;
    if (!resolve(guest_str(ARG(0)), &rel)) return set_error(c, ERROR_PATH_NOT_FOUND);
    if (!files_find(rel).empty()) return set_error(c, ERROR_ALREADY_EXISTS);
    c->eax = files_make_dir(rel) ? 1 : 0;
    if (!c->eax) set_error(c, ERROR_PATH_NOT_FOUND);
}

std::string guest_path(const std::string& rel) { return GUEST_DIR + (rel.empty() ? "" : "\\" + rel); }

// A text for a buffer of `size`: its length, or what it needs when it does not fit
uint32_t put_path(const std::string& s, uint32_t buffer, uint32_t size) {
    if (size <= s.size()) return (uint32_t)s.size() + 1;
    std::memcpy(g_guest + buffer, s.c_str(), s.size() + 1);
    return (uint32_t)s.size();
}
void GetCurrentDirectoryA_(Ctx* c) { c->eax = put_path(guest_path(files_cwd()), ARG(1), ARG(0)); }
void SetCurrentDirectoryA_(Ctx* c) {
    std::string rel;
    c->eax = resolve(guest_str(ARG(0)), &rel) && files_set_cwd(rel) ? 1 : 0;
    if (!c->eax) set_error(c, ERROR_PATH_NOT_FOUND);
}
void GetSystemDirectoryA_(Ctx* c) { c->eax = put_path("C:\\WINDOWS\\SYSTEM", ARG(0), ARG(1)); }
void GetWindowsDirectoryA_(Ctx* c) { c->eax = put_path("C:\\WINDOWS", ARG(0), ARG(1)); }
void GetFullPathNameA_(Ctx* c) {
    // (name, size, buffer, where its last part starts)
    std::string name = guest_str(ARG(0)), rel;
    std::string full = files_resolve(name, &rel) ? guest_path(rel) : name;
    c->eax = put_path(full, ARG(2), ARG(1));
    if (ARG(3) && c->eax <= full.size()) WR32(ARG(3), ARG(2) + (uint32_t)full.find_last_of('\\') + 1);
}
void GetDriveTypeA_(Ctx* c) {
    std::string root = ARG(0) ? guest_str(ARG(0)) : std::string("C");
    c->eax = !root.empty() && (root[0] == 'C' || root[0] == 'c') ? DRIVE_FIXED : DRIVE_NO_ROOT_DIR;
}

// ---- searches ------------------------------------------------------------------------------
struct Search : HostObject {
    std::vector<FileEntry> entries;
    size_t next = 0;
    Search() : HostObject(FIND, nullptr) {}
};

// WIN32_FIND_DATAA: attributes, three times, size, two reserved words, the name, its short form
void put_entry(const FileEntry& e, uint32_t out) {
    std::memset(g_guest + out, 0, 320);
    WR32(out, e.attributes & FILE_ATTRIBUTE_DIRECTORY ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE);
    WR64(out + 4, (int64_t)e.created);
    WR64(out + 12, (int64_t)e.accessed);
    WR64(out + 20, (int64_t)e.written);
    WR32(out + 28, (uint32_t)(e.size >> 32));
    WR32(out + 32, (uint32_t)e.size);
    std::memcpy(g_guest + out + 44, e.name.c_str(), std::min<size_t>(e.name.size(), 259));
}
void FindFirstFileA_(Ctx* c) {
    std::string rel;
    c->eax = INVALID;
    if (!resolve(guest_str(ARG(0)), &rel)) return set_error(c, ERROR_PATH_NOT_FOUND);
    Search* s = new Search;
    s->entries = files_list(rel);
    if (s->entries.empty()) {
        delete s;
        return set_error(c, ERROR_FILE_NOT_FOUND);
    }
    put_entry(s->entries[s->next++], ARG(1));
    c->eax = handle_new(s);
}
void FindNextFileA_(Ctx* c) {
    Search* s = (Search*)handle_get(ARG(0), HostObject::FIND);
    c->eax = 0;
    if (!s) return set_error(c, ERROR_INVALID_HANDLE);
    if (s->next == s->entries.size()) return set_error(c, ERROR_NO_MORE_FILES);
    put_entry(s->entries[s->next++], ARG(1));
    c->eax = 1;
}
void FindClose_(Ctx* c) {
    c->eax = handle_get(ARG(0), HostObject::FIND) && handle_close(ARG(0)) ? 1 : 0;
    if (!c->eax) set_error(c, ERROR_INVALID_HANDLE);
}

// ---- ini files -----------------------------------------------------------------------------
std::mutex g_ini_mutex;         // one change at a time: each reads the file, changes it and writes it

// The ini a name means. Without a folder Windows looks in its own, where there is nothing of the game
bool ini_place(const std::string& name, std::string* rel) {
    if (name.find_first_of("\\/") == std::string::npos) return false;
    return resolve(name, rel);
}

// The names of a section's keys or a file's sections: one after another, two zeroes at the end
uint32_t put_list(const std::vector<std::string>& names, uint32_t buffer, uint32_t size) {
    std::string all;
    for (const std::string& n : names) all += n + '\0';
    if (size < 2) return 0;
    if (all.size() > size - 1) {
        all.resize(size - 2);
        all += '\0';
    }
    std::memcpy(g_guest + buffer, all.data(), all.size());
    WR8(buffer + (uint32_t)all.size(), 0);
    if (all.empty()) WR8(buffer + 1, 0);
    return all.empty() ? 0 : (uint32_t)all.size() - (all.size() == size - 1 ? 1 : 0);
}

void GetPrivateProfileStringA_(Ctx* c) {
    // (section, key, default, buffer, size, file)
    std::string rel, text;
    std::string name = guest_str(ARG(5));
    if (ini_place(name, &rel)) {
        std::lock_guard<std::mutex> lock(g_ini_mutex);
        text = files_read(rel);
    } else if (_stricmp(name.c_str(), "SPB.INI") == 0) {
        // Windows' folder's, which no installation has: RenderD3D5.dll looks in it for its windowed
        // mode (0x100070c0), the one our window goes with (winapi_ddraw.cpp)
        text = "[GRAPHICS]\nWINDOWED=1\n";
    }
    if (!ARG(0)) { c->eax = put_list(ini_sections(text), ARG(3), ARG(4)); return; }
    if (!ARG(1)) { c->eax = put_list(ini_keys(text, guest_str(ARG(0))), ARG(3), ARG(4)); return; }
    std::string value;
    if (!ini_get(text, guest_str(ARG(0)), guest_str(ARG(1)), &value)) {
        value = guest_str(ARG(2));
        while (!value.empty() && value.back() == ' ') value.pop_back();
    }
    uint32_t size = ARG(4), n = (uint32_t)std::min<size_t>(value.size(), size ? size - 1 : 0);
    if (size) {
        std::memcpy(g_guest + ARG(3), value.data(), n);
        WR8(ARG(3) + n, 0);
    }
    c->eax = n;
}
void GetPrivateProfileIntA_(Ctx* c) {
    // (section, key, default, file)
    std::string rel, value;
    c->eax = ARG(2);
    if (!ini_place(guest_str(ARG(3)), &rel)) return;
    std::lock_guard<std::mutex> lock(g_ini_mutex);
    if (ini_get(files_read(rel), guest_str(ARG(0)), guest_str(ARG(1)), &value))
        c->eax = (uint32_t)std::strtol(value.c_str(), nullptr, 10);
}
void WritePrivateProfileStringA_(Ctx* c) {
    // (section, key, value, file)
    std::string rel;
    c->eax = 0;
    if (!ARG(0)) { c->eax = 1; return; }        // "write what is cached": nothing is
    if (!ini_place(guest_str(ARG(3)), &rel)) return set_error(c, ERROR_PATH_NOT_FOUND);
    std::lock_guard<std::mutex> lock(g_ini_mutex);
    std::string key = guest_str(ARG(1)), value = guest_str(ARG(2)), had = files_read(rel);
    std::string text = ini_set(had, guest_str(ARG(0)), ARG(1) ? &key : nullptr, ARG(2) ? &value : nullptr);
    c->eax = text == had || files_write(rel, text) ? 1 : 0;
    if (!c->eax) set_error(c, ERROR_ACCESS_DENIED);
}

const ApiDef FILES[] = {
    {"KERNEL32", "CreateFileA", 7, CreateFileA_},
    {"KERNEL32", "ReadFile", 5, ReadFile_},
    {"KERNEL32", "WriteFile", 5, WriteFile_},
    {"KERNEL32", "GetOverlappedResult", 4, GetOverlappedResult_},
    {"KERNEL32", "SetFilePointer", 4, SetFilePointer_},
    {"KERNEL32", "GetFileSize", 2, GetFileSize_},
    {"KERNEL32", "SetEndOfFile", 1, SetEndOfFile_},
    {"KERNEL32", "FlushFileBuffers", 1, FlushFileBuffers_},
    {"KERNEL32", "GetFileType", 1, GetFileType_},
    {"KERNEL32", "DeleteFileA", 1, DeleteFileA_},
    {"KERNEL32", "MoveFileA", 2, MoveFileA_},
    {"KERNEL32", "GetFileAttributesA", 1, GetFileAttributesA_},
    {"KERNEL32", "SetFileAttributesA", 2, SetFileAttributesA_},
    {"KERNEL32", "CreateDirectoryA", 2, CreateDirectoryA_},
    {"KERNEL32", "GetCurrentDirectoryA", 2, GetCurrentDirectoryA_},
    {"KERNEL32", "SetCurrentDirectoryA", 1, SetCurrentDirectoryA_},
    {"KERNEL32", "GetSystemDirectoryA", 2, GetSystemDirectoryA_},
    {"KERNEL32", "GetWindowsDirectoryA", 2, GetWindowsDirectoryA_},
    {"KERNEL32", "GetFullPathNameA", 4, GetFullPathNameA_},
    {"KERNEL32", "GetDriveTypeA", 1, GetDriveTypeA_},
    {"KERNEL32", "FindFirstFileA", 2, FindFirstFileA_},
    {"KERNEL32", "FindNextFileA", 2, FindNextFileA_},
    {"KERNEL32", "FindClose", 1, FindClose_},
    {"KERNEL32", "GetPrivateProfileStringA", 6, GetPrivateProfileStringA_},
    {"KERNEL32", "GetPrivateProfileIntA", 4, GetPrivateProfileIntA_},
    {"KERNEL32", "WritePrivateProfileStringA", 4, WritePrivateProfileStringA_},
};

}  // namespace

void winapi_files_register() { api_register(FILES, (int)(sizeof FILES / sizeof FILES[0])); }

}  // namespace spb
