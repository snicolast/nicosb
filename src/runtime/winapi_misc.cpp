// The small ones: the registry (ADVAPI32), the files' version (VERSION).
#include <cstdio>
#include <string>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_files.h"
#include "winapi.h"

namespace spb {
namespace {

// ---- the registry: nothing in it ----------------------------------------------------
void RegOpenKeyExA_(Ctx* c) {
    // (key, subkey, options, access, where the handle goes)
    c->eax = ERROR_FILE_NOT_FOUND;
}
void RegQueryValueExA_(Ctx* c) { c->eax = ERROR_INVALID_HANDLE; }
void RegCloseKey_(Ctx* c) { c->eax = ERROR_INVALID_HANDLE; }

// ---- the version a file says it is: Windows reads it ----------------------------------
// (the game reads of each Render*.dll which DLL it needs, 0x4691f0)
std::wstring version_file(uint32_t name) {
    std::string rel;
    return files_resolve(guest_str(name), &rel) ? files_find(rel) : std::wstring();
}
void GetFileVersionInfoSizeA_(Ctx* c) {
    // (file, where a 0 goes)
    std::wstring at = version_file(ARG(0));
    DWORD zero = 0;
    c->eax = at.empty() ? 0 : GetFileVersionInfoSizeW(at.c_str(), &zero);
    if (ARG(1)) WR32(ARG(1), 0);
    if (!c->eax) set_error(c, ERROR_RESOURCE_DATA_NOT_FOUND);
}
void GetFileVersionInfoA_(Ctx* c) {
    // (file, 0, size, buffer)
    std::wstring at = version_file(ARG(0));
    c->eax = !at.empty() && GetFileVersionInfoW(at.c_str(), 0, ARG(2), ptr(ARG(3))) ? 1 : 0;
}
void VerQueryValueA_(Ctx* c) {
    // (buffer, what, where its address goes, where its length goes): it stays in the buffer
    void* value = nullptr;
    UINT n = 0;
    std::string what = guest_str(ARG(1));
    c->eax = VerQueryValueA(ptr(ARG(0)), what.c_str(), &value, &n) ? 1 : 0;
    WR32(ARG(2), value ? (uint32_t)((uint8_t*)value - g_guest) : 0);
    if (ARG(3)) WR32(ARG(3), n);
}

// ---- COMCTL32 ----
void InitCommonControls_(Ctx* c) { c->eax = 0; }        // nothing of it is used

const ApiDef MISC[] = {
    {"COMCTL32", "#17", 0, InitCommonControls_},
    {"ADVAPI32", "RegOpenKeyExA", 5, RegOpenKeyExA_},
    {"ADVAPI32", "RegQueryValueExA", 6, RegQueryValueExA_},
    {"ADVAPI32", "RegCloseKey", 1, RegCloseKey_},
    {"VERSION", "GetFileVersionInfoSizeA", 2, GetFileVersionInfoSizeA_},
    {"VERSION", "GetFileVersionInfoA", 4, GetFileVersionInfoA_},
    {"VERSION", "VerQueryValueA", 4, VerQueryValueA_},
};

}  // namespace

void winapi_misc_register() { api_register(MISC, (int)(sizeof MISC / sizeof MISC[0])); }

}  // namespace spb
