// See game_files.h.
#include "game_files.h"

#include <algorithm>
#include <map>
#include <mutex>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace spb {
namespace {

std::mutex g_mutex;                     // the current folder, and save/'s own changes
std::wstring g_install, g_save;         // without a trailing backslash
std::string g_install_1252;             // the real one, in case the game finds it written somewhere
std::string g_cwd;

// A file of the install that the game deleted: this, next to where it would be in save/
const wchar_t* const DELETED = L".spb-deleted";

std::wstring widen(const std::string& s, unsigned cp) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::wstring trimmed(std::wstring d) {
    while (!d.empty() && (d.back() == L'\\' || d.back() == L'/')) d.pop_back();
    return d;
}

char up(char ch) { return ch >= 'a' && ch <= 'z' ? (char)(ch - 32) : ch; }

bool same(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return up(x) == up(y); });
}

// `path` without the folder it is in, when that is `dir`
bool strip(const std::string& path, const std::string& dir, std::string* rest) {
    if (dir.empty() || path.size() < dir.size() || !same(path.substr(0, dir.size()), dir)) return false;
    if (path.size() > dir.size() && path[dir.size()] != '\\') return false;
    *rest = path.substr(std::min(path.size(), dir.size() + 1));
    return true;
}

bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
bool is_dir(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring under(const std::wstring& root, const std::string& rel) {
    return rel.empty() ? root : root + L"\\" + from_1252(rel);
}

// The folder of `p` and the ones above it
void make_dirs(const std::wstring& p) {
    size_t cut = p.find_last_of(L'\\');
    if (cut == std::wstring::npos || cut < 3) return;
    std::wstring dir = p.substr(0, cut);
    if (exists(dir)) return;
    make_dirs(dir);
    CreateDirectoryW(dir.c_str(), nullptr);
}

std::wstring find_locked(const std::string& rel, bool* from_install) {
    if (from_install) *from_install = false;
    std::wstring mine = under(g_save, rel), theirs = under(g_install, rel);
    if (rel.empty()) return theirs;             // the folder itself is always the install's
    if (exists(mine) && !is_dir(mine)) return mine;
    if (exists(theirs) && !exists(mine + DELETED)) {
        if (from_install) *from_install = true;
        return theirs;
    }
    return is_dir(mine) ? mine : std::wstring();
}

std::string parent(const std::string& rel) {
    size_t cut = rel.find_last_of('\\');
    return cut == std::string::npos ? std::string() : rel.substr(0, cut);
}

}  // namespace

std::wstring from_1252(const std::string& s) { return widen(s, 1252); }

std::string to_1252(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(1252, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(1252, 0, s.data(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

void files_init(const std::string& game_dir, const std::string& save_dir) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_install = trimmed(widen(game_dir, CP_UTF8));
    g_save = trimmed(widen(save_dir, CP_UTF8));
    std::replace(g_install.begin(), g_install.end(), L'/', L'\\');
    std::replace(g_save.begin(), g_save.end(), L'/', L'\\');
    g_install_1252 = to_1252(g_install);
    g_cwd.clear();
}

bool files_resolve(const std::string& guest_path, std::string* rel) {
    std::string p = guest_path;
    std::replace(p.begin(), p.end(), '/', '\\');
    std::string base, rest;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!strip(p, GUEST_DIR, &rest) && !strip(p, g_install_1252, &rest)) {
            if ((p.size() > 1 && p[1] == ':') || (!p.empty() && p[0] == '\\')) return false;
            base = g_cwd;
            rest = p;
        }
    }
    std::vector<std::string> parts;
    for (const std::string& from : {base, rest}) {
        for (size_t i = 0; i < from.size();) {
            size_t j = std::min(from.find('\\', i), from.size());
            std::string part = from.substr(i, j - i);
            i = j + 1;
            if (part.empty() || part == ".") continue;
            if (part == "..") {
                if (parts.empty()) return false;
                parts.pop_back();
            } else {
                parts.push_back(part);
            }
        }
    }
    rel->clear();
    for (const std::string& part : parts) *rel += (rel->empty() ? "" : "\\") + part;
    return true;
}

std::string files_cwd() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_cwd;
}

bool files_set_cwd(const std::string& rel) {
    std::wstring at = files_find(rel);
    if (at.empty() || !is_dir(at)) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_cwd = rel;
    return true;
}

std::wstring files_find(const std::string& rel, bool* from_install) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return find_locked(rel, from_install);
}

std::wstring files_for_writing(const std::string& rel, bool copy) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::wstring dir = find_locked(parent(rel), nullptr);
    if (rel.empty() || dir.empty() || !is_dir(dir)) return {};
    bool from_install;
    std::wstring at = find_locked(rel, &from_install), mine = under(g_save, rel);
    make_dirs(mine);
    if (copy && from_install) {
        CopyFileW(at.c_str(), mine.c_str(), FALSE);
        SetFileAttributesW(mine.c_str(), FILE_ATTRIBUTE_NORMAL);        // (one copied off a CD is read-only)
    }
    DeleteFileW((mine + DELETED).c_str());
    return mine;
}

bool files_delete(const std::string& rel) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::wstring at = find_locked(rel, nullptr), mine = under(g_save, rel);
    if (at.empty() || is_dir(at)) return false;
    if (exists(mine) && !DeleteFileW(mine.c_str())) return false;
    if (exists(under(g_install, rel))) {
        make_dirs(mine);
        HANDLE h = CreateFileW((mine + DELETED).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        CloseHandle(h);
    }
    return true;
}

bool files_make_dir(const std::string& rel) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (rel.empty() || !find_locked(rel, nullptr).empty()) return false;
    std::wstring mine = under(g_save, rel);
    make_dirs(mine);
    return CreateDirectoryW(mine.c_str(), nullptr) != 0;
}

std::vector<FileEntry> files_list(const std::string& rel_pattern) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::map<std::wstring, FileEntry> found;            // by upper-case name, as NTFS lists them
    auto list = [&](const std::wstring& root, bool mine) {
        WIN32_FIND_DATAW d;
        HANDLE h = FindFirstFileW(under(root, rel_pattern).c_str(), &d);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            std::wstring key = d.cFileName;
            CharUpperBuffW(&key[0], (DWORD)key.size());
            size_t tail = wcslen(DELETED);
            if (mine && key.size() > tail && d.cFileName + (key.size() - tail) == std::wstring(DELETED)) continue;
            if (!mine && exists(under(g_save, parent(rel_pattern)) + L"\\" + d.cFileName + DELETED)) continue;
            if (found.count(key) && (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            auto time = [](FILETIME t) { return ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime; };
            found[key] = {to_1252(d.cFileName), d.dwFileAttributes, time(d.ftCreationTime), time(d.ftLastAccessTime),
                          time(d.ftLastWriteTime), ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow};
        } while (FindNextFileW(h, &d));
        FindClose(h);
    };
    list(g_install, false);
    list(g_save, true);
    std::vector<FileEntry> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
}

std::string files_read(const std::string& rel) {
    std::wstring at = files_find(rel);
    std::string out;
    if (at.empty()) return out;
    HANDLE h = CreateFileW(at.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    out.resize(GetFileSize(h, nullptr));
    DWORD n = 0;
    if (!out.empty() && !ReadFile(h, &out[0], (DWORD)out.size(), &n, nullptr)) n = 0;
    out.resize(n);
    CloseHandle(h);
    return out;
}

bool files_write(const std::string& rel, const std::string& content) {
    std::wstring at = files_for_writing(rel, false);
    if (at.empty()) return false;
    // whole, or not at all: written apart and put in its place
    std::wstring part = at + L".part";
    HANDLE h = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(h, content.data(), (DWORD)content.size(), &n, nullptr) && n == content.size();
    CloseHandle(h);
    return ok && MoveFileExW(part.c_str(), at.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// ---- ini -----------------------------------------------------------------------
namespace {

struct IniLine {
    size_t start, end;          // in the text: up to its line end, and past it
    size_t text_end;
    enum { OTHER, SECTION, KEY } kind;
    std::string name, value;
};

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') a++;
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

std::vector<IniLine> ini_lines(const std::string& t) {
    std::vector<IniLine> out;
    for (size_t i = 0; i < t.size();) {
        size_t e = t.find_first_of("\r\n", i);
        if (e == std::string::npos) e = t.size();
        size_t n = e;
        if (n < t.size() && t[n] == '\r') n++;
        if (n < t.size() && t[n] == '\n' && (n == e || t[n - 1] == '\r')) n++;
        IniLine l{i, n, e, IniLine::OTHER, "", ""};
        std::string s = trim(t.substr(i, e - i));
        size_t eq = s.find('=');
        if (!s.empty() && s[0] == '[') {
            l.kind = IniLine::SECTION;
            l.name = trim(s.substr(1, s.find(']') == std::string::npos ? std::string::npos : s.find(']') - 1));
        } else if (!s.empty() && s[0] != ';' && eq != std::string::npos) {
            l.kind = IniLine::KEY;
            l.name = trim(s.substr(0, eq));
            l.value = trim(s.substr(eq + 1));
            size_t v = l.value.size();
            if (v >= 2 && (l.value[0] == '"' || l.value[0] == '\'') && l.value[v - 1] == l.value[0])
                l.value = l.value.substr(1, v - 2);
        }
        out.push_back(l);
        i = n;
    }
    return out;
}

}  // namespace

bool ini_get(const std::string& text, const std::string& section, const std::string& key, std::string* value) {
    bool in = false;
    for (const IniLine& l : ini_lines(text)) {
        if (l.kind == IniLine::SECTION) {
            if (in) return false;               // only the first section of the name counts
            in = same(l.name, trim(section));
        } else if (in && l.kind == IniLine::KEY && same(l.name, trim(key))) {
            *value = l.value;
            return true;
        }
    }
    return false;
}

std::vector<std::string> ini_sections(const std::string& text) {
    std::vector<std::string> out;
    for (const IniLine& l : ini_lines(text))
        if (l.kind == IniLine::SECTION) out.push_back(l.name);
    return out;
}

std::vector<std::string> ini_keys(const std::string& text, const std::string& section) {
    std::vector<std::string> out;
    bool in = false;
    for (const IniLine& l : ini_lines(text)) {
        if (l.kind == IniLine::SECTION) {
            if (in) break;
            in = same(l.name, trim(section));
        } else if (in && l.kind == IniLine::KEY) {
            out.push_back(l.name);
        }
    }
    return out;
}

std::string ini_set(const std::string& text, const std::string& section, const std::string* key,
                    const std::string* value) {
    std::vector<IniLine> lines = ini_lines(text);
    size_t first = 0;
    while (first < lines.size() && !(lines[first].kind == IniLine::SECTION && same(lines[first].name, trim(section)))) first++;
    if (first == lines.size()) {
        if (!key || !value) return text;
        std::string out = text;
        if (!out.empty() && out.back() != '\n') out += "\r\n";
        return out + "[" + section + "]\r\n" + *key + "=" + *value + "\r\n";
    }
    size_t last = first + 1;                    // past the section's last line
    while (last < lines.size() && lines[last].kind != IniLine::SECTION) last++;
    auto past = [&](size_t i) { return i < lines.size() ? lines[i].start : text.size(); };
    if (!key) return text.substr(0, lines[first].start) + text.substr(past(last));
    for (size_t i = first + 1; i < last; i++) {
        if (lines[i].kind != IniLine::KEY || !same(lines[i].name, trim(*key))) continue;
        if (!value) return text.substr(0, lines[i].start) + text.substr(lines[i].end);
        return text.substr(0, lines[i].start) + lines[i].name + "=" + *value + text.substr(lines[i].text_end);
    }
    if (!value) return text;
    // a new key: after the section's last one, before the blank lines that follow it
    while (last > first + 1 && lines[last - 1].text_end == lines[last - 1].start) last--;
    size_t at = lines[last - 1].end;
    std::string line = *key + "=" + *value + "\r\n";
    if (at && text[at - 1] != '\n') line = "\r\n" + line;
    return text.substr(0, at) + line + text.substr(at);
}

}  // namespace spb
