/* spbhook.dll: the oracle's tracer inside SpeedBusters.exe (started by spbloader.exe).
 *
 * Written for the retail build first, where it found the missing Glide DLL; here it
 * logs every LoadLibrary / GetProcAddress / FindFirstFile the program makes, with the
 * module+offset that asked for it, reports crashes, and redirects RenderD3D5.dll to
 * the DLL named by SPB_RENDER_DLL. Nothing is written into the game folder.
 *
 * How: the API calls of a module go through its Import Address Table, so we walk the
 * IAT of every loaded module and point the slots we care about at our wrappers, which
 * log and then tail-call the original. Modules loaded later are caught through
 * ntdll!LdrRegisterDllNotification, which queues their base address for the patcher
 * thread (patching under the loader lock is asking for trouble).
 *
 * Log file: %SPB_HOOK_LOG%, else <repository>\out\trace\hook.log.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <intrin.h>

#ifndef IMAGE_DOS_MAGIC
#define IMAGE_DOS_MAGIC 0x5A4D        /* 'MZ' */
#endif
typedef long NTSTATUS;
typedef struct { USHORT Length; USHORT MaximumLength; PWSTR Buffer; } SPB_UNICODE_STRING;

/* ------------------------------------------------------------------ logging */

static CRITICAL_SECTION g_logLock;
static FILE *g_log;
static DWORD g_tick0;
static volatile LONG g_logged;

static void log_open(void)
{
    char path[MAX_PATH * 2] = { 0 };
    const char *env = getenv("SPB_HOOK_LOG");
    if (env && *env) {
        strcpy(path, env);
    } else {
        char dir[MAX_PATH];
        HMODULE self = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&log_open, &self);
        GetModuleFileNameA(self, dir, MAX_PATH);
        char *slash = strrchr(dir, '\\');
        if (slash) *slash = 0;                    /* ...\build\oracle\bin  ->  ...\out\trace */
        _snprintf(path, sizeof path, "%s\\..\\..\\..\\out\\trace\\hook.log", dir);
    }
    char *slash = strrchr(path, '\\');            /* make sure the folder exists */
    if (slash) { char save = *slash; *slash = 0; CreateDirectoryA(path, NULL); *slash = save; }
    g_log = fopen(path, "a");
    if (!g_log) g_log = fopen("spbhook.log", "a");
}

static void log_line(const char *fmt, ...)
{
    if (!g_log) return;
    EnterCriticalSection(&g_logLock);
    fprintf(g_log, "[%6lu] ", GetTickCount() - g_tick0);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);                                /* the game may die without warning */
    LeaveCriticalSection(&g_logLock);
    InterlockedIncrement(&g_logged);
}

/* who called us: resolve a return address to module+offset */
static void caller_name(void *retaddr, char *out, size_t cap)
{
    HMODULE m = NULL;
    out[0] = 0;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)retaddr, &m)) {
        char name[MAX_PATH] = { 0 };
        GetModuleFileNameA(m, name, MAX_PATH);
        char *base = strrchr(name, '\\');
        DWORD off = (DWORD)((BYTE *)retaddr - (BYTE *)m);
        _snprintf(out, cap, "%s+0x%lx", base ? base + 1 : name, off);
    } else {
        _snprintf(out, cap, "0x%08lx", (DWORD)(UINT_PTR)retaddr);
    }
}

/* ------------------------------------------------- the APIs we want to observe */

typedef HMODULE (WINAPI *PFN_LOADLIBRARYA)(LPCSTR);
typedef HMODULE (WINAPI *PFN_LOADLIBRARYEXA)(LPCSTR, HANDLE, DWORD);
typedef FARPROC (WINAPI *PFN_GETPROCADDRESS)(HMODULE, LPCSTR);
typedef HANDLE  (WINAPI *PFN_FINDFIRSTFILEA)(LPCSTR, LPWIN32_FIND_DATAA);
typedef DWORD   (WINAPI *PFN_GETPRIVATEPROFILESTRINGA)(LPCSTR, LPCSTR, LPCSTR, LPSTR, DWORD, LPCSTR);

static PFN_LOADLIBRARYA    pReal_LoadLibraryA;
static PFN_LOADLIBRARYEXA  pReal_LoadLibraryExA;
static PFN_GETPROCADDRESS  pReal_GetProcAddress;
static PFN_FINDFIRSTFILEA  pReal_FindFirstFileA;
static PFN_GETPRIVATEPROFILESTRINGA pReal_GetPrivateProfileStringA;

static const char *last_err_str(DWORD e, char *buf, size_t cap)
{
    if (e == ERROR_MOD_NOT_FOUND) strcpy(buf, "ERROR_MOD_NOT_FOUND");
    else if (e == ERROR_PROC_NOT_FOUND) strcpy(buf, "ERROR_PROC_NOT_FOUND");
    else if (e == 0) strcpy(buf, "ok");
    else _snprintf(buf, cap, "err=%lu", e);
    return buf;
}

/* SPB_RENDER_DLL=<path>: the game's LoadLibraryA("RenderD3D5.dll") loads that DLL
   instead (the oracle's proxy, later our renderer), so nothing is ever written into
   the game folder. Only the bare name is redirected: the proxy loads the original by
   its full path, and that must reach the real file. */
static LPCSTR render_redirect(LPCSTR name)
{
    static char target[MAX_PATH * 2];
    if (!name || strpbrk(name, "\\/") || stricmp(name, "RenderD3D5.dll")) return name;
    DWORD n = GetEnvironmentVariableA("SPB_RENDER_DLL", target, sizeof target);
    if (!n || n >= sizeof target) return name;
    log_line("redirect       %s -> %s", name, target);
    return target;
}

static HMODULE WINAPI My_LoadLibraryA(LPCSTR name)
{
    char who[80], err[40];
    caller_name(_ReturnAddress(), who, sizeof who);
    SetLastError(0);
    name = render_redirect(name);
    HMODULE h = pReal_LoadLibraryA(name);
    DWORD e = GetLastError();
    log_line("LoadLibraryA   %-42s -> %s   %s   from %s", name ? name : "(null)",
             h ? "OK" : "FAIL", last_err_str(e, err, sizeof err), who);
    SetLastError(e);
    return h;
}

static HMODULE WINAPI My_LoadLibraryExA(LPCSTR name, HANDLE file, DWORD flags)
{
    char who[80], err[40];
    caller_name(_ReturnAddress(), who, sizeof who);
    SetLastError(0);
    name = render_redirect(name);
    HMODULE h = pReal_LoadLibraryExA(name, file, flags);
    DWORD e = GetLastError();
    log_line("LoadLibraryExA %-42s -> %s   %s   flags=%#lx from %s", name ? name : "(null)",
             h ? "OK" : "FAIL", last_err_str(e, err, sizeof err), flags, who);
    SetLastError(e);
    return h;
}

/* ------------------------------------------------- renderer call profiler (SPB_PROF=1)
 *
 * To learn what the game asks of a renderer we count the calls going into the ORIGINAL
 * plugins: our GetProcAddress hook already sees every export the 1998 exe resolves, so we
 * know the exact addresses and can put a 5-byte jmp hook on them. The prologue is copied to
 * a trampoline with a small x86 length decoder (Watcom/MSC prologues only); relative
 * instructions in the copied bytes are fixed up. Anything the decoder does not recognise is
 * skipped and reported, never guessed at.
 */

static int g_prof_on;

typedef struct {
    char mod[32];
    char name[48];
    unsigned char *addr;
    void *tramp;
    long hits;
    int dump;                    /* log the arguments and the buffer they point at */
} ProfTarget;

static ProfTarget g_prof[96];
static int g_prof_count;
static CRITICAL_SECTION g_prof_lock;

static int prof_is_readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!p) return 0;
    if (VirtualQuery((char *)p, &mbi, sizeof mbi) != sizeof mbi) return 0;
    if (mbi.State != MEM_COMMIT) return 0;
    if (!(mbi.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                         PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY | PAGE_WRITECOMBINE)))
        return 0;
    return (char *)p + n <= (char *)mbi.BaseAddress + mbi.RegionSize;
}

static int prof_safe_read(void *dst, const void *src, size_t n)
{
    /* IsBadReadPtr proved worse than useless here: it faulted inside KERNEL32.DLL+0x1ca9e on
       pointers that were perfectly readable and then told us to skip them. Validate the region
       first, then still guard the copy: our VEH reported 312 first-chance faults from blind reads. */
    if (!prof_is_readable(src, n)) return 0;
    __try {
        memcpy(dst, src, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return 1;
}

static void prof_dump_args(ProfTarget *t, unsigned *frame)
{
    /* frame points at the hooked function's own stack: [0] is its return address, then its
       arguments. Dumping it is how we find which argument the input reads fill in. */
    log_line("     %s!%s stack %08x %08x %08x %08x %08x %08x %08x %08x", t->mod, t->name,
             frame[0], frame[1], frame[2], frame[3], frame[4], frame[5], frame[6], frame[7]);
    for (int a = 1; a < 5; ++a) {              /* skip the return address */
        unsigned char *p = (unsigned char *)frame[a];
        unsigned char buf[32];
        if (!prof_safe_read(buf, p, sizeof buf)) continue;
        char hex[32 * 3 + 1];
        for (int i = 0; i < 32; ++i) sprintf(hex + i * 3, "%02x ", buf[i]);
        hex[96] = 0;
        log_line("       [%d] @%p: %s", a - 1, p, hex);
    }
}

static void prof_log_stats(const char *why)
{
    EnterCriticalSection(&g_prof_lock);
    log_line("prof dump (%s):", why);
    for (int i = 0; i < g_prof_count; ++i) {
        if (g_prof[i].hits) log_line("  %9ld %s!%s", g_prof[i].hits, g_prof[i].mod, g_prof[i].name);
        g_prof[i].hits = 0;
    }
    LeaveCriticalSection(&g_prof_lock);
}

static void WINAPI prof_timer(PVOID unused)
{
    (void)unused;
    for (;;) {
        Sleep(5000);
        prof_log_stats("5s");
    }
}

static void __stdcall prof_hit(unsigned idx, void *esp_after_pushad)
{
    if (idx >= (unsigned)g_prof_count) return;
    ProfTarget *t = &g_prof[idx];
    /* above our pushad block and the return address sits the hooked function's own stack,
       so its arguments start there */
    unsigned *args = (unsigned *)((char *)esp_after_pushad + 32);
    EnterCriticalSection(&g_prof_lock);
    long n = ++t->hits;
    int do_dump = t->dump && (n % 60) == 1;          /* about once a second at 60 fps */
    LeaveCriticalSection(&g_prof_lock);
    if (n == 1 || n % 20000 == 0)
        log_line("prof first/20000 %-18s %-34s #%ld at %p", t->mod, t->name, n, t->addr);
    if (do_dump) prof_dump_args(t, args);
}

/* --- minimal x86 instruction lengths for the prologues we actually meet (0 = unknown) --- */

static int prof_modrm_len(const unsigned char *p)
{
    int mod = p[0] >> 6, base = p[0] & 7, len = 1;
    if (mod == 3) return 1;
    if (base == 4) len++;                        /* SIB follows */
    if (mod == 0 && base == 5) return len + 4;    /* disp32 with no base */
    if (mod == 1) len += 1;
    else if (mod == 2) len += 4;
    return len;
}

static int prof_ilen(const unsigned char *p)
{
    int i = 0;
    for (;;) {                                   /* prefixes we can skip */
        unsigned char b = p[i];
        if (b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
            b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26 || b == 0x64 || b == 0x65) { i++; continue; }
        break;
    }
    unsigned char op = p[i];
    int modrm = 1, imm = 0;

    if (op == 0x0F) {                            /* two-byte escape, small whitelist */
        unsigned char op2 = p[i + 1];
        if (op2 >= 0x80 && op2 <= 0x8F) return i + 6;
        if (op2 == 0x31 || op2 == 0xA2) return i + 2;
        if (op2 == 0xAF || op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF ||
            op2 == 0x0D || op2 == 0xB3 || op2 == 0xA4 || op2 == 0xA5 || op2 == 0xA3)
            return i + 2 + prof_modrm_len(p + i + 2);
        return 0;
    }
    if ((op >= 0x50 && op <= 0x5F) || op == 0x90 || op == 0xC3 || op == 0xC9 ||
        op == 0x9C || op == 0x9D || op == 0xFC || op == 0xFD || op == 0xF8 || op == 0xF9 ||
        op == 0x9B) modrm = 0;
    else if ((op >= 0x70 && op <= 0x7F) || op == 0xEB || op == 0xE2 || op == 0xE3 || op == 0x6A ||
             (op >= 0xB0 && op <= 0xB7) || op == 0xCD || op == 0xE4 || op == 0xE5 ||
             op == 0xE6 || op == 0xE7) { modrm = 0; imm = 1; }
    else if (op == 0xE8 || op == 0xE9 || (op >= 0xB8 && op <= 0xBF) ||
             op == 0xA0 || op == 0xA1 || op == 0xA2 || op == 0xA3) { modrm = 0; imm = 4; }
    else if (op == 0xC2) { modrm = 0; imm = 2; }
    else if (op == 0xC1 || op == 0xD3 || op == 0x83 || op == 0x6B) imm = 1;
    else if (op == 0x68) { modrm = 0; imm = 4; }             /* push imm32: no ModRM */
    else if (op == 0x69 || op == 0x81 || op == 0xC7) imm = 4;
    else if (op == 0xF7)                        /* /0,/1 take imm32; /2../5 take none */
        imm = ((p[i + 1] >> 3) & 7) <= 1 ? 4 : 0;
    else if (op == 0xF6)
        imm = ((p[i + 1] >> 3) & 7) <= 1 ? 1 : 0;
    else if ((op >= 0x40 && op <= 0x4F)) { modrm = 0; imm = 0; }   /* inc/dec reg, 1 byte */
    else if (op == 0xC6) { imm = 1; }                        /* mov r/m8, imm8 */
    else if (op == 0xD1) imm = 0;
    else if (op == 0x8D || op == 0x8B || op == 0x89 || op == 0x88 || op == 0xFF ||
             (op >= 0x00 && op <= 0x0E) || (op >= 0x18 && op <= 0x3F) ||
             (op >= 0x84 && op <= 0x8A) || op == 0xA8 || op == 0xA9)
        imm = 0;
    else return 0;                               /* unknown: caller skips the hook */

    return i + 1 + (modrm ? prof_modrm_len(p + i + 1) : 0) + imm;
}

static int prof_is_renderer(const char *mod, const char *name)
{
    if (!g_prof_on || !mod || !name) return 0;
    /* the CPA plugins that decide what the game does: the menu and the DirectInput wrapper.
       Profiling them shows who reads the keyboard/mouse (SendInput reached the game's own
       cursor but the menu never activated, 2025-11-26, so the input path is not what it seems) */
    if (!stricmp(mod, "menu.dll") || !stricmp(mod, "DXinput5.dll") || !stricmp(mod, "DXinput3.dll"))
        return !!(!strstr(name, "?") && (strstr(name, "fn_") || strstr(name, "Input") ||
                                          strstr(name, "Key") || strstr(name, "Clavier") ||
                                          strstr(name, "Souris") || strstr(name, "Joy") ||
                                          strstr(name, "Mouse") || strstr(name, "Effectif") ||
                                          strstr(name, "Message")));
    if (strnicmp(mod, "render", 6)) return 0;             /* render*.dll only */
    if (!stricmp(mod, "RenderVK.dll")) return 0;          /* ours counts itself internally */
    return !!(strstr(name, "Display") || strstr(name, "Affichage") || strstr(name, "Police") ||
              strstr(name, "Sprite") || strstr(name, "Texture") || strstr(name, "Fog") ||
              strstr(name, "Buffer") || strstr(name, "PageEcran") || strstr(name, "3DEngine") ||
              strstr(name, "Adapters") || strstr(name, "Trace"));
}

static void prof_install(const char *mod, const char *name, unsigned char *addr)
{
    if (!prof_is_renderer(mod, name) || g_prof_count >= 96) return;
    for (int i = 0; i < g_prof_count; ++i)
        if (g_prof[i].addr == addr) return;                 /* already hooked */

    int n = 0;
    while (n < 5) {
        int l = prof_ilen(addr + n);
        if (!l || n + l > 24) {
            log_line("prof skip %s!%s: op %02x at +%d not decoded", mod, name, addr[n], n);
            return;
        }
        n += l;
    }

    unsigned char *stub = VirtualAlloc(NULL, 96, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) return;
    unsigned char *p = stub;
    *p++ = 0x60;                                            /* pushad */
    *p++ = 0x54;                                            /* push esp (the pushad block) */
    *p++ = 0x68; memcpy(p, &g_prof_count, 4); p += 4;        /* push idx */
    *p++ = 0xE8; {                                          /* call prof_hit(idx, esp) */
        INT32 rel = (INT32)((char *)prof_hit - (char *)(p + 4));
        memcpy(p, &rel, 4); p += 4;
    }
    *p++ = 0x61;                                            /* popad */

    for (int off = 0; off < n; ) {                          /* copy prologue, fix rel branches */
        int l = prof_ilen(addr + off);
        const unsigned char *src = addr + off;
        unsigned char op0 = src[0];
        int rel8 = (l == 2) && (op0 == 0xEB || op0 == 0xE2 || op0 == 0xE3 ||
                                (op0 >= 0x70 && op0 <= 0x7F));
        if (rel8) {
            /* short branch: widen to jmp rel32 so it still points at the same place */
            signed char r8 = (signed char)src[1];
            char *to = (char *)addr + off + 2 + r8;
            *p++ = 0xE9;
            INT32 nr = (INT32)(to - (char *)(p + 4));
            memcpy(p, &nr, 4); p += 4;
        } else {
            memcpy(p, src, (size_t)l);
            if ((op0 == 0xE8 || op0 == 0xE9) && l == 5) {
                INT32 rel; memcpy(&rel, src + 1, 4);
                INT32 nr = (INT32)((char *)addr + off + 5 + rel - (char *)(p + 5));
                memcpy(p + 1, &nr, 4);
            } else if (op0 == 0x0F && src[1] >= 0x80 && src[1] <= 0x8F && l == 6) {
                INT32 rel; memcpy(&rel, src + 2, 4);
                INT32 nr = (INT32)((char *)addr + off + 6 + rel - (char *)(p + 6));
                memcpy(p + 2, &nr, 4);
            }
            p += l;
        }
        off += l;
    }
    *p++ = 0xE9;                                            /* jmp back to addr+n, the first byte we did not copy */
    { INT32 rel = (INT32)((char *)addr + n - (char *)(p + 4)); memcpy(p, &rel, 4); p += 4; }

    char hex[24 * 3 + 1];                       /* the ORIGINAL bytes, before we patch over them */
    for (int i = 0; i < n; ++i) sprintf(hex + i * 3, "%02x ", addr[i]);
    hex[n * 3] = 0;

    DWORD old;
    if (!VirtualProtect(addr, 5, PAGE_EXECUTE_READWRITE, &old)) { VirtualFree(stub, 0, MEM_RELEASE); return; }
    addr[0] = 0xE9;
    { INT32 rel = (INT32)((char *)stub - (char *)(addr + 5)); memcpy(addr + 1, &rel, 4); }
    VirtualProtect(addr, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), addr, 5);

    ProfTarget *t = &g_prof[g_prof_count];
    strncpy(t->mod, mod, sizeof t->mod - 1);
    strncpy(t->name, name, sizeof t->name - 1);
    t->addr = addr;
    t->tramp = stub;
    t->hits = 0;
    t->dump = !!strstr(name, "ReadKeyboardState");
    g_prof_count++;
    log_line("prof hook %s!%s at %p (prologue %d bytes)", mod, name, addr, n);
    log_line("     bytes: %s", hex);
}

static int api_on(void);
static int game_module(HMODULE mod);
static int system_module(HMODULE mod);
static void module_basename(HMODULE mod, char *out, size_t cap);
static void *api_stub(const char *dll, const char *name, const char *importer, void *real);

static FARPROC WINAPI My_GetProcAddress(HMODULE mod, LPCSTR name)
{
    char who[80], err[40], modname[80] = "?";
    caller_name(_ReturnAddress(), who, sizeof who);
    if (mod) {
        char path[MAX_PATH] = { 0 };
        GetModuleFileNameA(mod, path, MAX_PATH);
        char *base = strrchr(path, '\\');
        strcpy(modname, base ? base + 1 : path);
    }
    SetLastError(0);
    FARPROC p = pReal_GetProcAddress(mod, name);
    DWORD e = GetLastError();
    if (p && name && (UINT_PTR)name > 0xffff) prof_install(modname, name, (unsigned char *)p);
    /* only the interesting failures and our own plugin's names: the game resolves
       hundreds of sound/menu entries and they are all expected to be there */
    if (!p || (name && (strstr(name, "3DEngine") || strstr(name, "Buffer") ||
                        strstr(name, "Display") || strstr(name, "Texture") ||
                        strstr(name, "Adapters") || strstr(name, "Fog") ||
                        strstr(name, "Trace") || strstr(name, "Police") ||
                        strstr(name, "Sprite") || strstr(name, "PageEcran")))) {
        log_line("GetProcAddress %-20s %-34s -> %s  %s  from %s", modname,
                 (name && (UINT_PTR)name > 0xffff) ? name : "#ordinal",
                 p ? "OK" : "FAIL", last_err_str(e, err, sizeof err), who);
    }
    if (p && mod && api_on() && system_module(mod) && (UINT_PTR)name > 0xffff) {
        HMODULE from = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)_ReturnAddress(), &from);
        if (from && game_module(from)) {
            char importer[24];
            module_basename(from, importer, sizeof importer);
            strncat(importer, "*", sizeof importer - strlen(importer) - 1);     /* * = by GetProcAddress */
            p = (FARPROC)api_stub(modname, name, importer, (void *)p);
        }
    }
    SetLastError(e);
    return p;
}

static HANDLE WINAPI My_FindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA data)
{
    char who[80], err[40];
    caller_name(_ReturnAddress(), who, sizeof who);
    SetLastError(0);
    HANDLE h = pReal_FindFirstFileA(pattern, data);
    DWORD e = GetLastError();
    if (pattern && (strpbrk(pattern, "*?") || strstr(pattern, ".dll") || strstr(pattern, ".DLL")))
        log_line("FindFirstFileA %-42s -> %s   %s   from %s", pattern,
                 h != INVALID_HANDLE_VALUE ? "OK" : "FAIL", last_err_str(e, err, sizeof err), who);
    SetLastError(e);
    return h;
}

/* RenderD3D5.dll reads its [GRAPHICS] WINDOWED switch with GetPrivateProfileStringA(
   ..., "SPB.INI") (RenderD3D5.dll 0x100070c0). A bare file name makes Windows look in
   the Windows folder, not the game's, so the switch in the game's own SPB.ini was
   never seen. Give bare names the game's folder (the working directory). */
static DWORD WINAPI My_GetPrivateProfileStringA(LPCSTR app, LPCSTR key, LPCSTR def,
                                                LPSTR out, DWORD size, LPCSTR file)
{
    char path[MAX_PATH * 2];
    if (file && !strpbrk(file, "\\/:")) {
        GetCurrentDirectoryA(MAX_PATH, path);
        strncat(path, "\\", sizeof path - strlen(path) - 1);
        strncat(path, file, sizeof path - strlen(path) - 1);
        file = path;
    }
    DWORD n = pReal_GetPrivateProfileStringA(app, key, def, out, size, file);
    if (key && !stricmp(key, "WINDOWED"))
        log_line("ini            [%s] %s = %s  (%s)", app ? app : "", key, out, file);
    return n;
}

/* ---------------------------------------------- shared input (SPB_INPUT_SHARED)
 * The game takes the keyboard and the mouse for itself: DirectInput in exclusive
 * mode (CPA/DLL/DXinput5.dll) and ClipCursor. In a window that means the mouse
 * cannot leave it and Alt+Tab does nothing. With SPB_INPUT_SHARED set (the display
 * bridge sets it) every device is asked for in non-exclusive mode and ClipCursor
 * does nothing; the game still reads both while its window is in front.
 * DirectInput is COM: DirectInputCreateA is hooked in the imports, then the
 * CreateDevice and SetCooperativeLevel entries of the objects it hands out. */
typedef HRESULT (WINAPI *PFN_DICREATEA)(HINSTANCE, DWORD, void **, void *);
typedef HRESULT (WINAPI *PFN_CREATEDEVICE)(void *, const GUID *, void **, void *);
typedef HRESULT (WINAPI *PFN_SETCOOP)(void *, HWND, DWORD);
typedef BOOL    (WINAPI *PFN_CLIPCURSOR)(const RECT *);
static PFN_DICREATEA pReal_DirectInputCreateA;
static PFN_CLIPCURSOR pReal_ClipCursor;
static PFN_CREATEDEVICE g_real_create_device;
static PFN_SETCOOP g_real_set_coop;

static int input_shared(void)
{
    static int v = -1;
    if (v < 0) v = GetEnvironmentVariableA("SPB_INPUT_SHARED", NULL, 0) > 0;
    return v;
}

static void patch_slot(void **vt, int idx, void *mine, void **saved)
{
    DWORD old;
    if (vt[idx] == mine || !VirtualProtect(&vt[idx], sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) return;
    if (!*saved) *saved = vt[idx];
    vt[idx] = mine;
    VirtualProtect(&vt[idx], sizeof(void *), old, &old);
}

static HRESULT WINAPI My_SetCooperativeLevel(void *self, HWND hwnd, DWORD flags)
{
    DWORD f = flags;
    if (input_shared())   /* DISCL_EXCLUSIVE and DISCL_NOWINKEY off, DISCL_NONEXCLUSIVE on */
        f = (flags & ~(DWORD)(0x1 | 0x10)) | 0x2;
    log_line("dinput         SetCooperativeLevel %#lx -> %#lx", flags, f);
    return g_real_set_coop(self, hwnd, f);
}

/* SPB_INJECT=<file>: keys for unattended test runs, typed into the game's own
 * keyboard device instead of the desktop's (a test must not type into whatever
 * window someone is using). The harness appends "<scancode hex> <1 down|0 up>" lines;
 * they reach the game through GetDeviceState (the 256-byte key map) and
 * GetDeviceData (the buffered key events DXinput5.dll reads for the menus), even
 * when the game's window is not in front. */
typedef HRESULT (WINAPI *PFN_GETSTATE)(void *, DWORD, void *);
typedef HRESULT (WINAPI *PFN_GETDATA)(void *, DWORD, void *, DWORD *, DWORD);
static PFN_GETSTATE g_real_get_state;
static PFN_GETDATA g_real_get_data;
static void *g_keyboard, *g_keyboard2;   /* the device and its IDirectInputDevice2 */
static int is_keyboard(void *p) { return p && (p == g_keyboard || p == g_keyboard2); }
static BYTE g_inj_keys[256];
static struct { DWORD sc, down; } g_inj_queue[256];
static int g_inj_head, g_inj_tail;
/* the mouse, for menus that are only clicked (menu.dll reads GetCursorPos and
   GetAsyncKeyState): "m <x> <y> <buttons>" lines, x and y in the game window's
   640x480 screen, buttons 1 = left, 2 = right */
static int g_inj_mouse, g_inj_mx, g_inj_my, g_inj_mb;
/* ...and DXinput5.dll's DirectInput mouse, which moves the menus' cursor by
   relative steps: the first position goes to the top left corner first (the cursor
   stops there), then out by x, y; later ones by the difference */
static void *g_mouse, *g_mouse2;
static int is_mouse(void *p) { return p && (p == g_mouse || p == g_mouse2); }
static long g_pend_dx, g_pend_dy;
static int g_sent_mb;
static long g_inj_offset;
static DWORD g_inj_seq = 0x10000000;

static const char *inject_path(void)
{
    static char path[MAX_PATH * 2];
    static int checked;
    if (!checked) {
        checked = 1;
        if (!GetEnvironmentVariableA("SPB_INJECT", path, sizeof path)) path[0] = 0;
    }
    return path[0] ? path : NULL;
}

static HWND game_window(void);

static void inject_poll(void)
{
    static DWORD last;
    DWORD now = GetTickCount();
    if (now - last < 20) return;
    last = now;
    FILE *f = fopen(inject_path(), "rb");
    if (!f) return;
    fseek(f, g_inj_offset, SEEK_SET);
    char line[64];
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        if (!n || line[n - 1] != '\n') break;              /* half written: next time */
        g_inj_offset += (long)n;
        unsigned sc, down;
        int mx, my, mb;
        if (sscanf(line, "m %d %d %d", &mx, &my, &mb) == 3) {
            /* the menus' cursor moves by window pixels while it is drawn at 640x480:
               steps are scaled by the window's client width (the bridge enlarges it) */
            double k = 1.0;
            RECT rc;
            HWND gw = game_window();
            if (gw && GetClientRect(gw, &rc) && rc.right > 0) k = rc.right / 640.0;
            if (!g_inj_mouse) { g_pend_dx = (long)(-8000 + mx * k); g_pend_dy = (long)(-8000 + my * k); }
            else { g_pend_dx += (long)((mx - g_inj_mx) * k); g_pend_dy += (long)((my - g_inj_my) * k); }
            /* menu.dll follows the Windows cursor (GetCursorPos, hooked below) and takes
               clicks as window messages */
            if (gw) {
                LPARAM at = MAKELPARAM((int)(mx * k), (int)(my * k));
                PostMessageA(gw, WM_MOUSEMOVE, (mb & 1) ? MK_LBUTTON : 0, at);
                if ((mb & 1) && !(g_inj_mb & 1)) PostMessageA(gw, WM_LBUTTONDOWN, MK_LBUTTON, at);
                if (!(mb & 1) && (g_inj_mb & 1)) PostMessageA(gw, WM_LBUTTONUP, 0, at);
                if ((mb & 2) && !(g_inj_mb & 2)) PostMessageA(gw, WM_RBUTTONDOWN, MK_RBUTTON, at);
                if (!(mb & 2) && (g_inj_mb & 2)) PostMessageA(gw, WM_RBUTTONUP, 0, at);
            }
            g_inj_mouse = 1;
            g_inj_mx = mx;
            g_inj_my = my;
            g_inj_mb = mb;
            log_line("inject         mouse %d,%d buttons %d", mx, my, mb);
            continue;
        }
        if (sscanf(line, "%x %u", &sc, &down) != 2 || sc > 255) continue;
        int next = (g_inj_tail + 1) & 255;
        if (next != g_inj_head) {
            g_inj_queue[g_inj_tail].sc = sc;
            g_inj_queue[g_inj_tail].down = down;
            g_inj_tail = next;
        }
        g_inj_keys[sc] = down ? 0x80 : 0;
        log_line("inject         key %02x %s", sc, down ? "down" : "up");
    }
    fclose(f);
}

/* Acquire fails while the window is not in front (DISCL_FOREGROUND), and the game then
   reads nothing at all: for the injected keyboard it always succeeds */
typedef HRESULT (WINAPI *PFN_ACQUIRE)(void *);
static PFN_ACQUIRE g_real_acquire;
static long g_acquire_calls, g_state_calls, g_data_calls;

static HRESULT WINAPI My_Acquire(void *self)
{
    HRESULT r = g_real_acquire(self);
    if (is_keyboard(self) && ++g_acquire_calls <= 3)
        log_line("inject         Acquire -> %#lx%s", (unsigned long)r, r ? " (reported as ok)" : "");
    return (is_keyboard(self) || is_mouse(self)) ? 0 : r;
}

static HRESULT WINAPI My_GetDeviceState(void *self, DWORD size, void *data)
{
    if (is_keyboard(self) && ++g_state_calls == 1) log_line("inject         first GetDeviceState(%lu)", size);
    HRESULT r = g_real_get_state(self, size, data);
    if (is_mouse(self) && size >= 16 && data) {
        static int first = 1;
        static long calls;
        if (first) { first = 0; log_line("inject         mouse GetDeviceState(%lu)", size); }
        if (++calls % 1000 == 0) log_line("inject         mouse GetDeviceState: %ld calls, real %#lx", calls, (unsigned long)r);
        inject_poll();
        if (r != 0) memset(data, 0, size);
        if (g_inj_mouse) {
            LONG *m = (LONG *)data;
            m[0] = g_pend_dx; m[1] = g_pend_dy;
            g_pend_dx = g_pend_dy = 0;
            ((BYTE *)data)[12] = (g_inj_mb & 1) ? 0x80 : 0;
            ((BYTE *)data)[13] = (g_inj_mb & 2) ? 0x80 : 0;
            g_sent_mb = g_inj_mb;
        }
        return 0;
    }
    if (is_keyboard(self) && size == 256 && data) {
        inject_poll();
        if (r != 0) memset(data, 0, 256);                  /* not in front: only ours */
        for (int k = 0; k < 256; ++k) ((BYTE *)data)[k] |= g_inj_keys[k];
        return 0;
    }
    return r;
}

static HRESULT WINAPI My_GetDeviceData(void *self, DWORD stride, void *items, DWORD *inout, DWORD flags)
{
    if (is_mouse(self) && inout) {
        static int first = 1;
        if (first) { first = 0; log_line("inject         mouse GetDeviceData(stride %lu)", stride); }
        DWORD room = *inout;
        HRESULT r = g_real_get_data(self, stride, items, inout, flags);
        if (r != 0 && r != 1) *inout = 0;
        inject_poll();
        if (items && g_inj_mouse && !(flags & 1)) {
            DWORD ofs[4] = { 0, 4, 12, 13 };               /* DIMOFS_X, _Y, _BUTTON0, _BUTTON1 */
            for (int k = 0; k < 4 && *inout < room; ++k) {
                DWORD v;
                if (k == 0) { if (!g_pend_dx) continue; v = (DWORD)g_pend_dx; g_pend_dx = 0; }
                else if (k == 1) { if (!g_pend_dy) continue; v = (DWORD)g_pend_dy; g_pend_dy = 0; }
                else {
                    int bit = k == 2 ? 1 : 2;
                    if ((g_sent_mb & bit) == (g_inj_mb & bit)) continue;
                    v = (g_inj_mb & bit) ? 0x80 : 0;
                    g_sent_mb = (g_sent_mb & ~bit) | (g_inj_mb & bit);
                }
                DWORD *o = (DWORD *)((BYTE *)items + (size_t)*inout * stride);
                o[0] = ofs[k]; o[1] = v; o[2] = GetTickCount(); o[3] = g_inj_seq++;
                (*inout)++;
            }
        }
        return (r != 0 && r != 1) ? 0 : r;
    }
    if (!is_keyboard(self) || !inout) return g_real_get_data(self, stride, items, inout, flags);
    if (++g_data_calls == 1) log_line("inject         first GetDeviceData(stride %lu)", stride);
    DWORD room = *inout;
    HRESULT r = g_real_get_data(self, stride, items, inout, flags);
    if (r != 0 && r != 1 /* DI_BUFFEROVERFLOW */) *inout = 0;
    inject_poll();
    int queue = g_inj_head;
    while (items && *inout < room && queue != g_inj_tail) {
        DWORD *o = (DWORD *)((BYTE *)items + (size_t)*inout * stride);
        o[0] = g_inj_queue[queue].sc;                       /* dwOfs: the DIK_ scan code */
        o[1] = g_inj_queue[queue].down ? 0x80 : 0;          /* dwData */
        o[2] = GetTickCount();
        o[3] = g_inj_seq++;
        (*inout)++;
        queue = (queue + 1) & 255;
    }
    if (!(flags & 1 /* DIGDD_PEEK */)) g_inj_head = queue;
    return (r != 0 && r != 1) ? 0 : r;
}

/* DXinput5.dll reads through IDirectInputDevice2, which it asks the device for:
   that interface has its own method table, so it is patched when handed out */
typedef HRESULT (WINAPI *PFN_QI)(void *, const GUID *, void **);
static PFN_QI g_real_dev_qi;

static HRESULT WINAPI My_DeviceQueryInterface(void *self, const GUID *iid, void **out)
{
    HRESULT r = g_real_dev_qi(self, iid, out);
    if (r == 0 && out && *out && self == g_mouse) {
        g_mouse2 = *out;
        patch_slot(*(void ***)*out, 7, (void *)My_Acquire, (void **)&g_real_acquire);
        patch_slot(*(void ***)*out, 9, (void *)My_GetDeviceState, (void **)&g_real_get_state);
        patch_slot(*(void ***)*out, 10, (void *)My_GetDeviceData, (void **)&g_real_get_data);
        log_line("inject         mouse interface %p", *out);
    }
    if (r == 0 && out && *out && self == g_keyboard) {
        g_keyboard2 = *out;
        patch_slot(*(void ***)*out, 9, (void *)My_GetDeviceState, (void **)&g_real_get_state);
        patch_slot(*(void ***)*out, 10, (void *)My_GetDeviceData, (void **)&g_real_get_data);
        patch_slot(*(void ***)*out, 13, (void *)My_SetCooperativeLevel, (void **)&g_real_set_coop);
        log_line("inject         keyboard interface {%08lx-...} %p", iid ? iid->Data1 : 0, *out);
    }
    return r;
}

static HRESULT WINAPI My_CreateDevice(void *self, const GUID *guid, void **dev, void *outer)
{
    HRESULT r = g_real_create_device(self, guid, dev, outer);
    if (r == 0 && dev && *dev) {         /* IDirectInputDevice: SetCooperativeLevel is #13 */
        patch_slot(*(void ***)*dev, 13, (void *)My_SetCooperativeLevel, (void **)&g_real_set_coop);
        log_line("dinput         CreateDevice {%08lx-...} -> %p (inject %s)", guid ? guid->Data1 : 0,
                 *dev, inject_path() ? inject_path() : "off");
        if (inject_path() && guid && guid->Data1 == 0x6F1D2B61) {    /* GUID_SysKeyboard */
            g_keyboard = *dev;
            patch_slot(*(void ***)*dev, 9, (void *)My_GetDeviceState, (void **)&g_real_get_state);
            patch_slot(*(void ***)*dev, 10, (void *)My_GetDeviceData, (void **)&g_real_get_data);
            patch_slot(*(void ***)*dev, 0, (void *)My_DeviceQueryInterface, (void **)&g_real_dev_qi);
            patch_slot(*(void ***)*dev, 7, (void *)My_Acquire, (void **)&g_real_acquire);
            log_line("inject         keyboard %p, keys from %s", g_keyboard, inject_path());
        }
        if (inject_path() && guid && guid->Data1 == 0x6F1D2B60) {    /* GUID_SysMouse */
            g_mouse = *dev;
            patch_slot(*(void ***)*dev, 0, (void *)My_DeviceQueryInterface, (void **)&g_real_dev_qi);
            patch_slot(*(void ***)*dev, 7, (void *)My_Acquire, (void **)&g_real_acquire);
            patch_slot(*(void ***)*dev, 9, (void *)My_GetDeviceState, (void **)&g_real_get_state);
            patch_slot(*(void ***)*dev, 10, (void *)My_GetDeviceData, (void **)&g_real_get_data);
            log_line("inject         mouse %p", g_mouse);
        }
    }
    return r;
}

static HRESULT WINAPI My_DirectInputCreateA(HINSTANCE inst, DWORD version, void **di, void *outer)
{
    HRESULT r = pReal_DirectInputCreateA(inst, version, di, outer);
    log_line("dinput         DirectInputCreateA(version %#lx) -> %#lx", version, (unsigned long)r);
    if (r == 0 && di && *di && (input_shared() || inject_path()))   /* IDirectInput: CreateDevice is #3 */
        patch_slot(*(void ***)*di, 3, (void *)My_CreateDevice, (void **)&g_real_create_device);
    return r;
}

typedef BOOL (WINAPI *PFN_GETCURSORPOS)(POINT *);
typedef SHORT (WINAPI *PFN_GETASYNCKEYSTATE)(int);
static PFN_GETCURSORPOS pReal_GetCursorPos;
static PFN_GETASYNCKEYSTATE pReal_GetAsyncKeyState;

static HWND game_window(void)
{
    static HWND h;
    if (!h || !IsWindow(h)) {
        h = FindWindowA("Fenetre Speed Busters", NULL);
        DWORD pid = 0;
        if (h) GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId()) h = NULL;
    }
    return h;
}

static BOOL WINAPI My_GetCursorPos(POINT *p)
{
    if (inject_path()) inject_poll();
    HWND h = g_inj_mouse && p ? game_window() : NULL;
    if (h) {
        RECT rc;
        double k = GetClientRect(h, &rc) && rc.right > 0 ? rc.right / 640.0 : 1.0;
        p->x = (LONG)(g_inj_mx * k);
        p->y = (LONG)(g_inj_my * k);
        ClientToScreen(h, p);
        return TRUE;
    }
    return pReal_GetCursorPos(p);
}

static SHORT WINAPI My_GetAsyncKeyState(int vk)
{
    if (g_inj_mouse && (vk == VK_LBUTTON || vk == VK_RBUTTON)) {
        if (inject_path()) inject_poll();
        return (g_inj_mb & (vk == VK_LBUTTON ? 1 : 2)) ? (SHORT)0x8000 : 0;
    }
    return pReal_GetAsyncKeyState(vk);
}

/* SPB_KEEP_ACTIVE (with the bridge's window procedure, oracle/display_bridge.c): the
   exe, menu.dll and DXinput5.dll read no input unless GetActiveWindow is the game's */
typedef HWND (WINAPI *PFN_GETACTIVEWINDOW)(void);
static PFN_GETACTIVEWINDOW pReal_GetActiveWindow;

static HWND WINAPI My_GetActiveWindow(void)
{
    static int keep = -1;
    if (keep < 0) keep = GetEnvironmentVariableA("SPB_KEEP_ACTIVE", NULL, 0) > 0;
    HWND h = keep ? game_window() : NULL;
    return h ? h : pReal_GetActiveWindow();
}

static BOOL WINAPI My_ClipCursor(const RECT *r)
{
    if (input_shared() && r) return TRUE;
    return pReal_ClipCursor(r);
}

/* ------------------------------------------- what appeared since the last scan */

static void log_new_module(HMODULE mod)
{
    char path[MAX_PATH] = { 0 };
    if (GetModuleFileNameA(mod, path, MAX_PATH)) {
        char *base = strrchr(path, '\\');
        log_line("loaded module  %s%s", base ? base + 1 : path, "");
    } else {
        log_line("loaded module  0x%08lx (name unavailable)", (DWORD)(UINT_PTR)mod);
    }
}

/* ------------------------------------------------------------- IAT patching */

typedef struct { const char *name; FARPROC replacement; FARPROC *original; const char *dll; } Api;
static Api g_apis[] = {
    { "LoadLibraryA",    (FARPROC)My_LoadLibraryA,    (FARPROC *)&pReal_LoadLibraryA },
    { "LoadLibraryExA",  (FARPROC)My_LoadLibraryExA,  (FARPROC *)&pReal_LoadLibraryExA },
    { "GetProcAddress",  (FARPROC)My_GetProcAddress,  (FARPROC *)&pReal_GetProcAddress },
    { "FindFirstFileA",  (FARPROC)My_FindFirstFileA,  (FARPROC *)&pReal_FindFirstFileA },
    { "GetPrivateProfileStringA", (FARPROC)My_GetPrivateProfileStringA, (FARPROC *)&pReal_GetPrivateProfileStringA },
    { "DirectInputCreateA", (FARPROC)My_DirectInputCreateA, (FARPROC *)&pReal_DirectInputCreateA, "dinput.dll" },
    { "ClipCursor",      (FARPROC)My_ClipCursor,      (FARPROC *)&pReal_ClipCursor, "user32.dll" },
    { "GetActiveWindow", (FARPROC)My_GetActiveWindow, (FARPROC *)&pReal_GetActiveWindow, "user32.dll" },
    { "GetCursorPos",    (FARPROC)My_GetCursorPos,    (FARPROC *)&pReal_GetCursorPos, "user32.dll" },
    { "GetAsyncKeyState", (FARPROC)My_GetAsyncKeyState, (FARPROC *)&pReal_GetAsyncKeyState, "user32.dll" },
};

static void *real_address(const char *api, const char *dll)
{
    HMODULE m = GetModuleHandleA(dll ? dll : "kernel32.dll");   /* not loaded yet: later */
    return m ? (void *)GetProcAddress(m, api) : NULL;
}

static LONG g_patched_slots;

/* Windows' own DLLs and ours: only the game's modules are patched */
static int system_module(HMODULE mod)
{
    char path[MAX_PATH] = { 0 }, sys[MAX_PATH] = { 0 };
    if (mod == GetModuleHandleA("spbhook.dll")) return 1;
    GetModuleFileNameA(mod, path, MAX_PATH);
    GetWindowsDirectoryA(sys, MAX_PATH);
    return !strnicmp(path, sys, strlen(sys));
}

static void patch_module_unsafe(HMODULE mod);

/* A module can be unloaded between the scan that listed it and the walk of its
   imports (the driver's helper DLLs come and go while the 3D starts): that walk
   used to fault in our patcher thread and take the game down with 0xC0000005
   (tools/crashwatch.py, 2026-11-29). Such a module is simply skipped. */
static void patch_module(HMODULE mod)
{
    __try { patch_module_unsafe(mod); }
    __except (EXCEPTION_EXECUTE_HANDLER) { log_line("module %p went away while patching it", mod); }
}

static void patch_module_unsafe(HMODULE mod)
{
    if (!mod) return;
    BYTE *base = (BYTE *)mod;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_MAGIC) return;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    IMAGE_DATA_DIRECTORY imp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imp.VirtualAddress || !imp.Size) return;      /* nothing to patch in this one */

    IMAGE_IMPORT_DESCRIPTOR *desc = (IMAGE_IMPORT_DESCRIPTOR *)(base + imp.VirtualAddress);
    for (; desc->Name; ++desc) {
        const char *dllname = (const char *)(base + desc->Name);
        IMAGE_THUNK_DATA *thk = (IMAGE_THUNK_DATA *)(base + (desc->FirstThunk ? desc->FirstThunk : desc->OriginalFirstThunk));
        IMAGE_THUNK_DATA *orig = desc->OriginalFirstThunk
                                 ? (IMAGE_THUNK_DATA *)(base + desc->OriginalFirstThunk) : NULL;
        for (; thk->u1.AddressOfData; ++thk, ++orig) {
            const char *fname = NULL;
            IMAGE_THUNK_DATA src = orig ? *orig : *thk;
            if (!(src.u1.Ordinal & 0x80000000u))
                fname = (const char *)(base + src.u1.AddressOfData + sizeof(IMAGE_IMPORT_BY_NAME));
            for (unsigned i = 0; i < sizeof g_apis / sizeof g_apis[0]; ++i) {
                /* every module of the game gets its slots patched, not only the first one
                   found: RenderD3D5.dll reads its WINDOWED switch through its own import of
                   GetPrivateProfileStringA, and the exe was the only one patched before.
                   The system's own DLLs are left alone. */
                if (!g_apis[i].original || system_module(mod)) continue;
                void *want = real_address(g_apis[i].name, g_apis[i].dll);
                /* by address, or by name for an API the loader bound elsewhere (Windows 11's
                   user32!GetActiveWindow is not the address GetProcAddress gives) */
                int by_name = fname && g_apis[i].dll && !_stricmp(dllname, g_apis[i].dll)
                              && !strcmp(fname, g_apis[i].name)
                              && (void *)thk->u1.AddressOfData != (void *)g_apis[i].replacement;
                if (by_name) want = (void *)thk->u1.AddressOfData;
                if (!want || (void *)thk->u1.AddressOfData != want) continue;
                DWORD old;
                if (VirtualProtect(&thk->u1.AddressOfData, sizeof(void *), PAGE_READWRITE, &old)) {
                    thk->u1.AddressOfData = (DWORD_PTR)g_apis[i].replacement;
                    VirtualProtect(&thk->u1.AddressOfData, sizeof(void *), old, &old);
                    *g_apis[i].original = (FARPROC)want;
                    InterlockedIncrement(&g_patched_slots);
                    log_line("  hooked %-18s in %s", g_apis[i].name, dllname);
                }
            }
        }
    }
}


/* ------------------------------------------------- the API log (SPB_API_LOG=<file>)
 * What the game's modules call of Windows and DirectX, for step 5 (docs/phase5_plan.md):
 * every import slot of the exe and of the plug-ins in the game's folder, and what they
 * resolve from a system DLL with GetProcAddress, goes through a small stub that counts
 * the call and, the first few times, logs its first stack words (a pointer to text is
 * shown as the text). The totals are written to the file every couple of seconds: the
 * harness ends the game without notice. COM methods (DirectDraw, Direct3D, DirectInput,
 * DirectSound objects) are not imports and are not seen here. */
#define API_MAX 2048
#define API_FIRST 3                         /* calls logged with their arguments */
typedef struct {
    char dll[24], name[48], importer[24];
    volatile LONG count;
    void *real;                             /* where the slot pointed: the stub ends there */
} ApiEntry;
static ApiEntry g_api[API_MAX];
static volatile LONG g_napi;
static BYTE *g_api_code;
static char g_api_path[MAX_PATH * 2];
static int g_api_on = -1;
static char g_game_dir[MAX_PATH];

static int api_on(void)
{
    if (g_api_on < 0) {
        g_api_on = GetEnvironmentVariableA("SPB_API_LOG", g_api_path, sizeof g_api_path) > 0;
        GetModuleFileNameA(NULL, g_game_dir, MAX_PATH);
        char *s = strrchr(g_game_dir, '\\');
        if (s) s[1] = 0;
        if (g_api_on)
            g_api_code = (BYTE *)VirtualAlloc(NULL, API_MAX * 40, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!g_api_code) g_api_on = 0;
    }
    return g_api_on;
}

/* the exe and the plug-ins it brings: the modules under the game's folder */
static int game_module(HMODULE mod)
{
    char path[MAX_PATH] = { 0 };
    GetModuleFileNameA(mod, path, MAX_PATH);
    return api_on() && !strnicmp(path, g_game_dir, strlen(g_game_dir));
}

static void module_basename(HMODULE mod, char *out, size_t cap)
{
    char path[MAX_PATH] = { 0 };
    GetModuleFileNameA(mod, path, MAX_PATH);
    char *b = strrchr(path, '\\');
    _snprintf(out, cap, "%s", b ? b + 1 : path);
    out[cap - 1] = 0;
}

static void __stdcall api_first_calls(int i, DWORD *regs)
{
    /* regs: pushad's block; above it the return address, then the arguments */
    char who[80], line[400];
    caller_name((void *)(UINT_PTR)regs[8], who, sizeof who);
    int len = 0;
    for (int k = 0; k < 6 && len < (int)sizeof line - 80; ++k) {
        DWORD v = 0;
        if (!prof_safe_read(&v, &regs[9 + k], 4)) break;
        char text[41];
        int n = 0;
        if (v > 0x10000 && prof_safe_read(text, (void *)(UINT_PTR)v, 40)) {
            text[40] = 0;
            while (n < 40 && text[n] >= 0x20 && text[n] < 0x7f) ++n;
            if (n < 40 && text[n] != 0) n = 0;      /* text ends in a 0, or is too long to tell */
            text[n] = 0;
        }
        if (n >= 3) len += _snprintf(line + len, sizeof line - len, " \"%s\"", text);
        else len += _snprintf(line + len, sizeof line - len, " %08lx", v);
    }
    line[len] = 0;
    log_line("api %s!%s (%s) from %s:%s", g_api[i].dll, g_api[i].name, g_api[i].importer, who, line);
}

/* a stub for one function: count, log the first calls, go on to the real one */
static void *api_stub(const char *dll, const char *name, const char *importer, void *real)
{
    /* the same function asked for again (GetProcAddress in a loop): its first stub */
    for (LONG k = 0, n = g_napi < API_MAX ? g_napi : API_MAX; k < n; ++k)
        if (g_api[k].real == real && !strcmp(g_api[k].importer, importer) && !strcmp(g_api[k].name, name))
            return g_api_code + k * 40;
    LONG i = InterlockedIncrement(&g_napi) - 1;
    if (i >= API_MAX) return real;
    ApiEntry *e = &g_api[i];
    _snprintf(e->dll, sizeof e->dll - 1, "%s", dll);
    _snprintf(e->name, sizeof e->name - 1, "%s", name);
    _snprintf(e->importer, sizeof e->importer - 1, "%s", importer);
    e->real = real;
    DWORD count_at = (DWORD)(UINT_PTR)&e->count, real_at = (DWORD)(UINT_PTR)&e->real;
    BYTE *c = g_api_code + i * 40, *q = c;
    *q++ = 0xF0; *q++ = 0xFF; *q++ = 0x05; memcpy(q, &count_at, 4); q += 4;        /* lock inc [count] */
    *q++ = 0x83; *q++ = 0x3D; memcpy(q, &count_at, 4); q += 4; *q++ = API_FIRST;   /* cmp [count], n */
    *q++ = 0x77; *q++ = 13;                                                        /* ja the jump */
    *q++ = 0x60;                                                                   /* pushad */
    *q++ = 0x54;                                                                   /* push esp */
    *q++ = 0x68; memcpy(q, &i, 4); q += 4;                                         /* push i */
    *q++ = 0xE8;                                                                   /* call api_first_calls */
    { INT32 rel = (INT32)((BYTE *)api_first_calls - (q + 4)); memcpy(q, &rel, 4); q += 4; }
    *q++ = 0x61;                                                                   /* popad */
    *q++ = 0xFF; *q++ = 0x25; memcpy(q, &real_at, 4); q += 4;                      /* jmp [real] */
    return c;
}

/* every import slot of one of the game's modules */
static void api_module_unsafe(HMODULE mod)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_MAGIC) return;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    IMAGE_DATA_DIRECTORY imp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imp.VirtualAddress || !imp.Size) return;
    char importer[24];
    module_basename(mod, importer, sizeof importer);
    int n = 0;
    IMAGE_IMPORT_DESCRIPTOR *desc = (IMAGE_IMPORT_DESCRIPTOR *)(base + imp.VirtualAddress);
    for (; desc->Name; ++desc) {
        const char *dllname = (const char *)(base + desc->Name);
        HMODULE target = GetModuleHandleA(dllname);
        if (target && game_module(target)) continue;        /* one plug-in importing another: the game's own */
        IMAGE_THUNK_DATA *thk = (IMAGE_THUNK_DATA *)(base + (desc->FirstThunk ? desc->FirstThunk : desc->OriginalFirstThunk));
        IMAGE_THUNK_DATA *orig = desc->OriginalFirstThunk
                                 ? (IMAGE_THUNK_DATA *)(base + desc->OriginalFirstThunk) : NULL;
        for (; thk->u1.AddressOfData; ++thk, orig = orig ? orig + 1 : NULL) {
            char fname[48];
            IMAGE_THUNK_DATA src = orig ? *orig : *thk;
            if (!orig) _snprintf(fname, sizeof fname, "slot_%p", (void *)thk);       /* bound: no names left */
            else if (src.u1.Ordinal & 0x80000000u) _snprintf(fname, sizeof fname, "#%lu", (DWORD)(src.u1.Ordinal & 0xffff));
            else _snprintf(fname, sizeof fname, "%s", (const char *)(base + src.u1.AddressOfData + sizeof(WORD)));
            fname[sizeof fname - 1] = 0;
            void *stub = api_stub(dllname, fname, importer, (void *)thk->u1.AddressOfData);
            DWORD old;
            if (stub != (void *)thk->u1.AddressOfData &&
                VirtualProtect(&thk->u1.AddressOfData, sizeof(void *), PAGE_READWRITE, &old)) {
                thk->u1.AddressOfData = (DWORD_PTR)stub;
                VirtualProtect(&thk->u1.AddressOfData, sizeof(void *), old, &old);
                n++;
            }
        }
    }
    log_line("api log: %d imports of %s counted", n, importer);
}

static void api_module(HMODULE mod)
{
    if (!mod || !game_module(mod)) return;
    __try { api_module_unsafe(mod); }
    __except (EXCEPTION_EXECUTE_HANDLER) { log_line("module %p went away while its imports were listed", mod); }
}

/* the totals, most called first */
static void api_write(void)
{
    static LONG last = -1;
    LONG n = g_napi < API_MAX ? g_napi : API_MAX, sum = 0;
    for (LONG i = 0; i < n; ++i) sum += g_api[i].count;
    if (!api_on() || sum == last) return;
    last = sum;
    char tmp[MAX_PATH * 2 + 8];
    _snprintf(tmp, sizeof tmp, "%s.tmp", g_api_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    static int order[API_MAX];
    for (LONG i = 0; i < n; ++i) order[i] = (int)i;
    for (LONG i = 1; i < n; ++i)
        for (LONG j = i; j > 0 && g_api[order[j - 1]].count < g_api[order[j]].count; --j) {
            int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
        }
    fprintf(f, "# calls\timporter\tdll\tfunction\n");
    for (LONG i = 0; i < n; ++i) {
        const ApiEntry *e = &g_api[order[i]];
        fprintf(f, "%ld\t%s\t%s\t%s\n", e->count, e->importer, e->dll, e->name);
    }
    fclose(f);
    MoveFileExA(tmp, g_api_path, MOVEFILE_REPLACE_EXISTING);
}

/* ------------------------------------------- late loads: ntdll notifications */

typedef struct _SPB_LDR_NOTIFY_DATA {
    ULONG Length;
    SPB_UNICODE_STRING DllName;
    SPB_UNICODE_STRING DllPath;
    PVOID DllBase;
} SPB_LDR_NOTIFY_DATA, *PSPB_LDR_NOTIFY_DATA;
typedef const SPB_LDR_NOTIFY_DATA *PCONST_SPB_NOTIFY;
typedef VOID (WINAPI *PFN_LDR_NOTIFY)(ULONG, PCONST_SPB_NOTIFY, PVOID);
typedef NTSTATUS (WINAPI *PFN_REGISTER)(ULONG, PFN_LDR_NOTIFY, PVOID, PVOID *);
static PFN_REGISTER unused_register_typedef_check_;
static PVOID g_notifyCookie;
static HANDLE g_event;

static VOID WINAPI on_dll(ULONG reason, PCONST_SPB_NOTIFY ctx, PVOID cookie)
{
    (void)cookie;
    if (reason == 1 /* LDR_DLL_LOADED_NOTIFICATION */ && ctx && ctx->DllBase) {
        /* queue it: we are inside the loader lock here, so only wake the patcher */
        SetEvent(g_event);
    }
}

static void watch_late_loads(void)
{
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    PFN_REGISTER reg = (PFN_REGISTER)GetProcAddress(ntdll, "LdrRegisterDllNotification");
    if (!reg) { log_line("LdrRegisterDllNotification missing: late loads not hooked"); return; }
    g_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    /* the real prototype has FOUR parameters (flags, function, context, cookie); calling it
       with three is exactly the "ESP was not properly saved" the debug CRT reported from
       inside the game (seen on screen 2025-11-25, spbhook.dll) */
    if (reg(0, on_dll, NULL, &g_notifyCookie) == 0)
        log_line("late-load notifications armed");
}

/* the game asks for render*.dll through FindFirstFile and then LoadLibrary: re-scan
   the module list whenever a new module appears so new IATs get hooked too */
static HMODULE seen[512];
static int n_seen;

static void patch_all(void)
{
    HMODULE mods[512];
    DWORD needed = 0;
    if (EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed)) {
        int n = (int)(needed / sizeof(HMODULE));
        for (int i = 0; i < n && i < 512; ++i) {
            int known = 0;
            for (int j = 0; j < n_seen; ++j) if (seen[j] == mods[i]) { known = 1; break; }
            if (known) continue;
            if (n_seen < 512) seen[n_seen++] = mods[i];
            char path[MAX_PATH] = { 0 };
            GetModuleFileNameA(mods[i], path, MAX_PATH);
            char *base = strrchr(path, '\\');
            const char *name = base ? base + 1 : path;
            /* our own modules and the system ones are noise; the game's plugins are the story */
            if (stricmp(name, "spbhook.dll") && stricmp(name, "ntdll.dll") &&
                stricmp(name, "kernel32.dll") && stricmp(name, "kernel.appcore.dll") &&
                stricmp(name, "msvcrt.dll") && stricmp(name, "wow64.dll") &&
                stricmp(name, "win32u.dll") && stricmp(name, "gdi32.dll") &&
                stricmp(name, "user32.dll") && stricmp(name, "RPCRT4.dll") &&
                stricmp(name, "sechost.dll") && stricmp(name, "msvcrt.dll"))
                log_new_module(mods[i]);
            patch_module(mods[i]);
            api_module(mods[i]);                 /* after our hooks: the stub goes on to them */
        }
    }
}

/* ------------------------------------------------ crash reporter
 * A vectored handler sees the exception first, before the game's own handler turns it
 * into a dialog. Logging module+offset of the faulting instruction is what lets us go
 * and read that code in Ghidra. We always continue the search, so the game behaves as
 * it does without us.                                                   */
static LONG CALLBACK crash_reporter(EXCEPTION_POINTERS *ep)
{
    EXCEPTION_RECORD *r = ep ? ep->ExceptionRecord : NULL;
    if (!r) return EXCEPTION_CONTINUE_SEARCH;
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
        r->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION ||
        r->ExceptionCode == EXCEPTION_PRIV_INSTRUCTION ||
        r->ExceptionCode == EXCEPTION_STACK_OVERFLOW ||
        r->ExceptionCode == EXCEPTION_INT_DIVIDE_BY_ZERO) {
        char who[96];
        caller_name(r->ExceptionAddress, who, sizeof who);
        log_line("!! %s at %s  fault=%p  args=%p,%p  (continuing)",
                 r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ? "ACCESS VIOLATION" :
                 r->ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION ? "ILLEGAL INSTRUCTION" :
                 r->ExceptionCode == EXCEPTION_STACK_OVERFLOW ? "STACK OVERFLOW" :
                 r->ExceptionCode == EXCEPTION_INT_DIVIDE_BY_ZERO ? "DIVIDE BY ZERO" : "EXCEPTION",
                 who, (void *)(UINT_PTR)r->ExceptionInformation[1],
                 (void *)(UINT_PTR)r->ExceptionInformation[0],
                 (void *)(UINT_PTR)r->NumberParameters);
        /* what is on the stack that points into a module: the callers, when the fault
           itself is a jump to nowhere (0x00000006, own3d's first race, 2026-11-29) */
        if (ep->ContextRecord && (UINT_PTR)r->ExceptionAddress < 0x10000) {
            const DWORD *sp = (const DWORD *)(UINT_PTR)ep->ContextRecord->Esp;
            char line[1024];
            int len = 0;
            for (int i = 0; i < 48 && len < (int)sizeof line - 100; ++i) {
                DWORD v = 0;
                __try { v = sp[i]; } __except (EXCEPTION_EXECUTE_HANDLER) { break; }
                HMODULE m = NULL;
                if (v > 0x10000 && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(UINT_PTR)v, &m)) {
                    char who2[96];
                    caller_name((void *)(UINT_PTR)v, who2, sizeof who2);
                    len += _snprintf(line + len, sizeof line - len, " [%d]%s", i, who2);
                }
            }
            log_line("   stack:%s", line);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI patcher_thread(LPVOID arg)
{
    (void)arg;
    if (GetEnvironmentVariableA("SPB_PROF", NULL, 0) > 0) {
        InitializeCriticalSection(&g_prof_lock);
        g_prof_on = 1;
        log_line("prof: renderer call profiler ON");
        CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)prof_timer, NULL, 0, NULL);
    }
    AddVectoredExceptionHandler(1, crash_reporter);
    if (getenv("SPB_HOOK_NOHOOK") && getenv("SPB_HOOK_NOHOOK")[0] == '1') {
        log_line("SPB_HOOK_NOHOOK=1: crash reporter only, IAT untouched");
        return 0;
    }
    Sleep(150);                     /* let the 1998 code finish its own startup */
    patch_all();
    watch_late_loads();
    log_line("spbhook ready: %ld slots hooked", (long)g_patched_slots);
    for (;;) {
        WaitForSingleObject(g_event, 500);
        patch_all();
        api_write();
    }
    return 0;
}

/* --------------------------------------------------------------- entry point */

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        InitializeCriticalSection(&g_logLock);
        g_tick0 = GetTickCount();
        log_open();
        log_line("--- spbhook attached to pid %lu ---", GetCurrentProcessId());
        /* the API log wants the exe's imports from its very first call: the game is
           still suspended (spbloader), so its slots are changed here, before it runs */
        if (api_on() && !(getenv("SPB_HOOK_NOHOOK") && getenv("SPB_HOOK_NOHOOK")[0] == '1')) {
            HMODULE exe = GetModuleHandleA(NULL);
            patch_module(exe);
            api_module(exe);
            seen[n_seen++] = exe;
        }
        HANDLE t = CreateThread(NULL, 0, patcher_thread, NULL, 0, NULL);
        if (t) CloseHandle(t);
    } else if (reason == DLL_PROCESS_DETACH) {
        log_line("--- spbhook detaching, %ld lines logged ---", (long)g_logged);
        if (g_log) { fclose(g_log); g_log = NULL; }
    }
    return TRUE;
}
