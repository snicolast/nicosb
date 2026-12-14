// KERNEL32 as the game uses it (docs/api_inventory.md): the process and its
// modules, the heap and virtual memory, the code page and locale tables. Files
// are in winapi_files.cpp; threads, synchronisation and time in
// winapi_threads.cpp.
#include "winapi.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_files.h"

namespace spb {
namespace {

// What the game is told about the world, the same on every PC
constexpr uint32_t CODE_PAGE = 1252;            // Windows Latin 1, the game's text

// ---- version, module ---------------------------------------------------------
void GetVersion_(Ctx* c) {
    // 6.2 build 9200, NT: what the original program is told on Windows 10 and 11
    // (it has no manifest), so the C runtime takes the paths the oracle's runs take
    c->eax = 0x23f00206u;
}

void GetVersionExA_(Ctx* c) {
    // (OSVERSIONINFOA): the same version
    uint32_t p = ARG(0), size = RD32(p);
    std::memset(ptr(p + 4), 0, size - 4);
    WR32(p + 4, 6);
    WR32(p + 8, 2);
    WR32(p + 12, 9200);
    WR32(p + 16, 2);                // VER_PLATFORM_WIN32_NT
    c->eax = 1;
}

void GetModuleHandleA_(Ctx* c) {
    c->eax = ARG(0) ? module_handle(guest_str(ARG(0))) : g_image_base;
    if (!c->eax) set_error(c, ERROR_MOD_NOT_FOUND);
}

// A text into the caller's buffer, cut to it
uint32_t put_text(const std::string& s, uint32_t buffer, uint32_t size) {
    uint32_t n = (uint32_t)std::min<size_t>(s.size(), size ? size - 1 : 0);
    if (size) {
        std::memcpy(ptr(buffer), s.data(), n);
        WR8(buffer + n, 0);
    }
    return n;
}

void GetModuleFileNameA_(Ctx* c) { c->eax = put_text(module_file(ARG(0)), ARG(1), ARG(2)); }

void LoadLibraryA_(Ctx* c) {
    c->eax = module_load(c, guest_str(ARG(0)));
    if (!c->eax) set_error(c, ERROR_MOD_NOT_FOUND);
}
void FreeLibrary_(Ctx* c) { c->eax = module_free(c, ARG(0)) ? 1 : 0; }

void GetProcAddress_(Ctx* c) {
    uint32_t name = ARG(1);         // a name, or an ordinal below 0x10000 (nothing uses one)
    c->eax = name >= 0x10000 ? module_proc(ARG(0), guest_str(name)) : 0;
    if (!c->eax) set_error(c, ERROR_PROC_NOT_FOUND);
}

void IsProcessorFeaturePresent_(Ctx* c) {
    // Asked by the C runtime (0: is this a Pentium that divides wrong?)
    c->eax = 0;
}

void GetCommandLineA_(Ctx* c) {
    static const uint32_t line = guest_strdup("\"" + std::string(GUEST_DIR) + "\\SpeedBusters.exe\"");
    c->eax = line;
}

void ExitProcess_(Ctx* c) {
    uint32_t code = ARG(0);
    guest_stop(true, "the game ended with code " + std::to_string((int32_t)code));
    guest_check_stop();
}
void DebugBreak_(Ctx*) { throw GuestStop(false, "DebugBreak: the game found something wrong"); }
void OutputDebugStringA_(Ctx* c) { std::printf("game: %s", guest_str(ARG(0)).c_str()); }
void SetPriorityClass_(Ctx* c) { c->eax = 1; }      // (it asks for high: nothing a PC of today needs)

void GetStartupInfoA_(Ctx* c) {
    std::memset(ptr(ARG(0)), 0, 68);
    WR32(ARG(0), 68);
}

void GetEnvironmentStringsW_(Ctx* c) {
    // An empty environment: nothing of the player's PC reaches the game
    c->eax = guest_malloc(4, true);
}
void FreeEnvironmentStringsW_(Ctx* c) {
    guest_free(ARG(0));
    c->eax = 1;
}
void GetEnvironmentStrings_(Ctx* c) { c->eax = guest_malloc(2, true); }
void FreeEnvironmentStringsA_(Ctx* c) {
    guest_free(ARG(0));
    c->eax = 1;
}

void SetEnvironmentVariableA_(Ctx* c) { c->eax = 1; }     // (the C runtime's TZ: nobody reads it back)

// ---- standard handles (none: a windowed program) -----------------------------
void GetStdHandle_(Ctx* c) { c->eax = 0; }
void SetStdHandle_(Ctx* c) { c->eax = 1; }
void SetHandleCount_(Ctx* c) { c->eax = ARG(0); }

void GetLastError_(Ctx* c) { c->eax = last_error(c); }
void SetLastError_(Ctx* c) { set_error(c, ARG(0)); }
void GetCurrentProcess_(Ctx* c) { c->eax = 0xffffffffu; }

// ---- memory ------------------------------------------------------------------------
void HeapCreate_(Ctx* c) {
    static uint32_t next = 0x00a00000;          // a handle, nothing behind it: one heap serves all
    c->eax = next;
    next += 0x10000;
}
void HeapDestroy_(Ctx* c) { c->eax = 1; }
void HeapAlloc_(Ctx* c) {
    // (heap, flags, bytes); HEAP_ZERO_MEMORY = 8
    c->eax = guest_malloc(ARG(2), (ARG(1) & 8) != 0);
}
void HeapFree_(Ctx* c) {
    guest_free(ARG(2));
    c->eax = 1;
}
void HeapReAlloc_(Ctx* c) {
    uint32_t old = ARG(2), size = ARG(3);
    uint32_t had = guest_msize(old);
    if (size <= had) { c->eax = old; return; }
    uint32_t p = guest_malloc(size, (ARG(1) & 8) != 0);
    if (p && old) {
        std::memcpy(g_guest + p, g_guest + old, had);
        guest_free(old);
    }
    c->eax = p;
}
void HeapSize_(Ctx* c) { c->eax = guest_msize(ARG(2)); }

void VirtualAlloc_(Ctx* c) {
    // (address, size, type, protect); MEM_COMMIT 0x1000, MEM_RESERVE 0x2000
    uint32_t addr = ARG(0), size = ARG(1), type = ARG(2);
    if (!addr) {                                    // anywhere: reserved, whatever the type says
        addr = guest_reserve(0, size);
        if (!addr) { c->eax = 0; set_error(c, ERROR_NOT_ENOUGH_MEMORY); return; }
    } else if (!guest_reservation(addr, nullptr, nullptr)) {
        if (!(type & 0x2000) || !guest_reserve(addr, size + (addr & 0xffffu))) {
            c->eax = 0;
            set_error(c, ERROR_INVALID_ADDRESS);
            return;
        }
    }
    uint32_t first = addr & ~0xfffu, last = (addr + size + 0xfffu) & ~0xfffu;
    if ((type & 0x1000) && !guest_commit(first, last - first)) { c->eax = 0; set_error(c, ERROR_NOT_ENOUGH_MEMORY); return; }
    c->eax = first;
}
void VirtualFree_(Ctx* c) {
    // (address, size, type); MEM_DECOMMIT 0x4000, MEM_RELEASE 0x8000
    uint32_t addr = ARG(0), size = ARG(1), type = ARG(2);
    if (type & 0x8000) guest_release(addr);
    else if (type & 0x4000) {
        uint32_t first = addr & ~0xfffu, last = (addr + size + 0xfffu) & ~0xfffu;
        guest_decommit(first, last - first);
    }
    c->eax = 1;
}

void VirtualQuery_(Ctx* c) {
    // (address, MEMORY_BASIC_INFORMATION, size): what Windows says of our own
    // region, within the guest's reservation the address is in
    uint32_t addr = ARG(0) & ~0xfffu, out = ARG(1), start, size;
    MEMORY_BASIC_INFORMATION m;
    if (ARG(2) < 28 || !::VirtualQuery(g_guest + addr, &m, sizeof m)) { c->eax = 0; return; }
    std::memset(ptr(out), 0, 28);
    WR32(out, addr);
    if (!guest_reservation(addr, &start, &size)) {
        WR32(out + 12, 0x1000);
        WR32(out + 16, MEM_FREE);
        WR32(out + 20, PAGE_NOACCESS);
    } else {
        bool committed = m.State == MEM_COMMIT;
        WR32(out + 4, start);
        WR32(out + 8, PAGE_READWRITE);
        WR32(out + 12, (uint32_t)std::min<uint64_t>(m.RegionSize, start + (uint64_t)size - addr));
        WR32(out + 16, committed ? MEM_COMMIT : MEM_RESERVE);
        WR32(out + 20, committed ? PAGE_READWRITE : 0);
        WR32(out + 24, start == g_image_base ? MEM_IMAGE : MEM_PRIVATE);
    }
    c->eax = 28;
}
void GlobalMemoryStatus_(Ctx* c) {
    // A PC with 512 MB, half of it free: what the game is told, and sizes nothing by
    const uint32_t MB = 1u << 20;
    uint32_t p = ARG(0);
    const uint32_t v[8] = {32, 50, 512 * MB, 256 * MB, 1024 * MB, 768 * MB, 2047 * MB, 1800 * MB};
    for (int i = 0; i < 8; i++) WR32(p + 4 * i, v[i]);
}
void LocalFree_(Ctx* c) {
    guest_free(ARG(0));
    c->eax = 0;
}

void FormatMessageA_(Ctx* c) {
    // (flags, source, error, language, buffer, size, arguments): Windows' text of an error, in a
    // block of its own whose address goes to the buffer (0x100). The game shows none of them
    if (ARG(0) != 0x1300 && ARG(0) != 0x1100) throw GuestStop(false, "FormatMessageA: not like this");
    char text[1024] = {};
    c->eax = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, ARG(2), 0, text, sizeof text, nullptr);
    if (c->eax) WR32(ARG(4), guest_strdup(text));
}

// ---- code pages and character tables: Windows' own, for code page 1252 ------------
uint32_t code_page(uint32_t cp) { return cp == 0 || cp == 1 || cp == 3 ? CODE_PAGE : cp; }

void GetACP_(Ctx* c) { c->eax = CODE_PAGE; }
void GetOEMCP_(Ctx* c) { c->eax = 850; }
void GetCPInfo_(Ctx* c) {
    CPINFO info;
    c->eax = ::GetCPInfo(code_page(ARG(0)), &info) ? 1 : 0;
    if (c->eax) std::memcpy(ptr(ARG(1)), &info, sizeof info);       // 4 + 2 + 12 bytes, as in 1999
}
void MultiByteToWideChar_(Ctx* c) {
    c->eax = (uint32_t)::MultiByteToWideChar(code_page(ARG(0)), ARG(1), ptr<char>(ARG(2)), (int)ARG(3),
                                             ptr<wchar_t>(ARG(4)), (int)ARG(5));
}
void WideCharToMultiByte_(Ctx* c) {
    c->eax = (uint32_t)::WideCharToMultiByte(code_page(ARG(0)), ARG(1), ptr<wchar_t>(ARG(2)), (int)ARG(3),
                                             ptr<char>(ARG(4)), (int)ARG(5), ptr<char>(ARG(6)), nullptr);
    if (ARG(7)) WR32(ARG(7), 0);
}
void GetStringTypeW_(Ctx* c) {
    c->eax = ::GetStringTypeW(ARG(0), ptr<wchar_t>(ARG(1)), (int)ARG(2), ptr<WORD>(ARG(3))) ? 1 : 0;
}
void GetStringTypeA_(Ctx* c) {
    // (locale, type, text, count, out): the C locale's, whatever the player's Windows is
    c->eax = ::GetStringTypeA(0x0409, ARG(1), ptr<char>(ARG(2)), (int)ARG(3), ptr<WORD>(ARG(4))) ? 1 : 0;
}
void LCMapStringW_(Ctx* c) {
    c->eax = (uint32_t)::LCMapStringW(0x0409, ARG(1), ptr<wchar_t>(ARG(2)), (int)ARG(3),
                                      ptr<wchar_t>(ARG(4)), (int)ARG(5));
}
void LCMapStringA_(Ctx* c) {
    c->eax = (uint32_t)::LCMapStringA(0x0409, ARG(1), ptr<char>(ARG(2)), (int)ARG(3),
                                      ptr<char>(ARG(4)), (int)ARG(5));
}

void CompareStringW_(Ctx* c) {
    c->eax = (uint32_t)::CompareStringW(0x0409, ARG(1), ptr<wchar_t>(ARG(2)), (int)ARG(3), ptr<wchar_t>(ARG(4)), (int)ARG(5));
}
void CompareStringA_(Ctx* c) {
    c->eax = (uint32_t)::CompareStringA(0x0409, ARG(1), ptr<char>(ARG(2)), (int)ARG(3), ptr<char>(ARG(4)), (int)ARG(5));
}
void GetLocaleInfoA_(Ctx* c) {
    // (locale, type, buffer, size): the player's own, which the game asks for its
    // language when UBI.ini names none
    wchar_t w[256];
    int n = ::GetLocaleInfoW(LOCALE_USER_DEFAULT, ARG(1), w, 256);
    std::string s = n ? to_1252(std::wstring(w, (size_t)n - 1)) : std::string();
    if (!n || (ARG(3) && ARG(3) <= s.size())) { c->eax = 0; return; }
    if (ARG(3)) put_text(s, ARG(2), ARG(3));
    c->eax = (uint32_t)s.size() + 1;
}

const ApiDef KERNEL32[] = {
    {"KERNEL32", "GetVersionExA", 1, GetVersionExA_},
    {"KERNEL32", "LoadLibraryA", 1, LoadLibraryA_},
    {"KERNEL32", "FreeLibrary", 1, FreeLibrary_},
    {"KERNEL32", "IsProcessorFeaturePresent", 1, IsProcessorFeaturePresent_},
    {"KERNEL32", "ExitProcess", 1, ExitProcess_},
    {"KERNEL32", "DebugBreak", 0, DebugBreak_},
    {"KERNEL32", "OutputDebugStringA", 1, OutputDebugStringA_},
    {"KERNEL32", "SetPriorityClass", 2, SetPriorityClass_},
    {"KERNEL32", "SetEnvironmentVariableA", 2, SetEnvironmentVariableA_},
    {"KERNEL32", "SetStdHandle", 2, SetStdHandle_},
    {"KERNEL32", "VirtualQuery", 3, VirtualQuery_},
    {"KERNEL32", "GlobalMemoryStatus", 1, GlobalMemoryStatus_},
    {"KERNEL32", "LocalFree", 1, LocalFree_},
    {"KERNEL32", "FormatMessageA", 7, FormatMessageA_},
    {"KERNEL32", "CompareStringW", 6, CompareStringW_},
    {"KERNEL32", "CompareStringA", 6, CompareStringA_},
    {"KERNEL32", "GetLocaleInfoA", 4, GetLocaleInfoA_},
    {"KERNEL32", "GetVersion", 0, GetVersion_},
    {"KERNEL32", "GetModuleHandleA", 1, GetModuleHandleA_},
    {"KERNEL32", "GetModuleFileNameA", 3, GetModuleFileNameA_},
    {"KERNEL32", "GetProcAddress", 2, GetProcAddress_},
    {"KERNEL32", "GetCommandLineA", 0, GetCommandLineA_},
    {"KERNEL32", "GetStartupInfoA", 1, GetStartupInfoA_},
    {"KERNEL32", "GetEnvironmentStringsW", 0, GetEnvironmentStringsW_},
    {"KERNEL32", "FreeEnvironmentStringsW", 1, FreeEnvironmentStringsW_},
    {"KERNEL32", "GetEnvironmentStrings", 0, GetEnvironmentStrings_},
    {"KERNEL32", "FreeEnvironmentStringsA", 1, FreeEnvironmentStringsA_},
    {"KERNEL32", "GetStdHandle", 1, GetStdHandle_},
    {"KERNEL32", "SetHandleCount", 1, SetHandleCount_},
    {"KERNEL32", "GetLastError", 0, GetLastError_},
    {"KERNEL32", "SetLastError", 1, SetLastError_},
    {"KERNEL32", "GetCurrentProcess", 0, GetCurrentProcess_},
    {"KERNEL32", "HeapCreate", 3, HeapCreate_},
    {"KERNEL32", "HeapDestroy", 1, HeapDestroy_},
    {"KERNEL32", "HeapAlloc", 3, HeapAlloc_},
    {"KERNEL32", "HeapFree", 3, HeapFree_},
    {"KERNEL32", "HeapReAlloc", 4, HeapReAlloc_},
    {"KERNEL32", "HeapSize", 3, HeapSize_},
    {"KERNEL32", "VirtualAlloc", 4, VirtualAlloc_},
    {"KERNEL32", "VirtualFree", 3, VirtualFree_},
    {"KERNEL32", "GetACP", 0, GetACP_},
    {"KERNEL32", "GetOEMCP", 0, GetOEMCP_},
    {"KERNEL32", "GetCPInfo", 2, GetCPInfo_},
    {"KERNEL32", "MultiByteToWideChar", 6, MultiByteToWideChar_},
    {"KERNEL32", "WideCharToMultiByte", 8, WideCharToMultiByte_},
    {"KERNEL32", "GetStringTypeW", 4, GetStringTypeW_},
    {"KERNEL32", "GetStringTypeA", 5, GetStringTypeA_},
    {"KERNEL32", "LCMapStringW", 6, LCMapStringW_},
    {"KERNEL32", "LCMapStringA", 6, LCMapStringA_},
};

}  // namespace

void winapi_kernel32_register() {
    api_register(KERNEL32, (int)(sizeof KERNEL32 / sizeof KERNEL32[0]));
}

}  // namespace spb
