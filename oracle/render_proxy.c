/* spb_render_proxy.dll: the oracle's recorder of the renderer ABI.
 *
 * The game loads it instead of RenderD3D5.dll (spbhook.c redirects the
 * LoadLibraryA, nothing is written into the game folder) and it forwards every
 * one of the 46 exports to the player's original RenderD3D5.dll, so the game
 * looks and plays exactly as without us. On the way it records what the game
 * asks: how often each export is called, the arguments of the first calls of
 * each one, and, with SPB_RENDER_SEQ=N, every call with its arguments for two
 * frames from the Nth _Affichage3D@28 on. That is what our own renderer has to
 * do, measured instead of guessed (docs/ARCHITECTURE.md, phase 1).
 *
 * Each export is a naked stub that records the call, calls the original with the
 * arguments where the game left them, and records what it returned (FWD below).
 * The registers, the stack and the x87 stack reach the original untouched and its
 * return (eax or st0) reaches the game untouched, so a forwarded call cannot
 * change what the game sees. One exception, only with our own picture: the view's
 * planes (g_idx_planes). The recorder itself uses no floating point.
 * SPB_RENDER_PAGE=N dumps the Nth 2D page (out/trace/page.raw).
 *
 * Log: %SPB_RENDER_LOG%, else <this dll's folder>\..\..\..\out\trace\render.log.
 * Original: %SPB_RENDER_ORIG%, else RenderD3D5.dll next to SpeedBusters.exe.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "display_bridge.h"

typedef struct { const char *name; int nbytes; } AbiEntry;

static const AbiEntry g_abi[] = {
#define ABI(i, name, nbytes) { name, nbytes },
#include "abi_table.h"
#undef ABI
};

/* the original's entry points, indexed as g_abi; the stubs jump through it */
void *g_real[SPB_ABI_COUNT];

static CRITICAL_SECTION g_lock;
static FILE *g_log;
static DWORD g_tick0, g_last_dump;
static HMODULE g_orig;                   /* the player's RenderD3D5.dll */
static DWORD g_init_args[8];             /* the last _Init3DEngine@32, for the bridge */
static int g_ready;                      /* the original is loaded (under g_lock) */
static long g_calls[SPB_ABI_COUNT], g_total[SPB_ABI_COUNT];
static long g_frames;                    /* _Affichage3D@28 calls */
static long g_seq_from = -1;             /* SPB_RENDER_SEQ */
static int g_idx_frame = -1;
#define FIRST_CALLS_LOGGED 3

static void log_line(const char *fmt, ...)
{
    if (!g_log) return;
    fprintf(g_log, "[%7lu] ", GetTickCount() - g_tick0);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);                        /* the game may die without warning */
}

static void self_dir(char *dir, size_t cap)
{
    HMODULE self = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&self_dir, &self);
    GetModuleFileNameA(self, dir, (DWORD)cap);
    char *slash = strrchr(dir, '\\');
    if (slash) *slash = 0;
}

static void open_log(void)
{
    char path[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableA("SPB_RENDER_LOG", path, sizeof path);
    if (!n || n >= sizeof path) {
        char dir[MAX_PATH];
        self_dir(dir, sizeof dir);       /* build\oracle\bin -> out\trace */
        _snprintf(path, sizeof path, "%s\\..\\..\\..\\out\\trace\\render.log", dir);
    }
    g_log = fopen(path, "a");
}

/* Loads the original and resolves the 46 names. Runs on the first forwarded
   call, on the game's thread and outside the loader lock. */
static int load_original(void)
{
    char path[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableA("SPB_RENDER_ORIG", path, sizeof path);
    if (!n || n >= sizeof path) {
        GetModuleFileNameA(NULL, path, MAX_PATH);
        char *slash = strrchr(path, '\\');
        strcpy(slash ? slash + 1 : path, "RenderD3D5.dll");
    }
    /* a full path, which spbhook does not redirect back to us */
    HMODULE h = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    g_orig = h;
    if (!h) {
        log_line("!! cannot load the original %s (err %lu)", path, GetLastError());
        return 0;
    }
    int missing = 0;
    for (int i = 0; i < SPB_ABI_COUNT; ++i) {
        g_real[i] = (void *)GetProcAddress(h, g_abi[i].name);
        if (!g_real[i]) { log_line("!! the original lacks %s", g_abi[i].name); missing++; }
        if (!strcmp(g_abi[i].name, "_Affichage3D@28")) g_idx_frame = i;
    }
    log_line("original %s: %d/%d exports", path, SPB_ABI_COUNT - missing, SPB_ABI_COUNT);
    /* SPB_RECOMP: the renderer's translated functions too (spb_recomp_render.dll, next
       to us), put over the original's now that it is loaded */
    if (GetEnvironmentVariableA("SPB_RECOMP", NULL, 0) > 0) {
        char rec[MAX_PATH * 2];
        HMODULE self = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&load_original, &self);
        GetModuleFileNameA(self, rec, MAX_PATH);
        char *s = strrchr(rec, '\\');
        strcpy(s ? s + 1 : rec, "spb_recomp_render.dll");
        if (!LoadLibraryA(rec)) log_line("!! cannot load %s (err %lu)", rec, GetLastError());
    }
    return missing == 0;
}

static void log_args(const char *tag, int i, const DWORD *args)
{
    char line[512];
    int len = _snprintf(line, sizeof line, "%s %-38s", tag, g_abi[i].name);
    for (int k = 0; k < g_abi[i].nbytes / 4 && len < (int)sizeof line - 12; ++k)
        len += _snprintf(line + len, sizeof line - len, " %08lx", args[k]);
    log_line("%s", line);
}

static void dump_counts(void)
{
    char line[2048];
    int len = _snprintf(line, sizeof line, "per second (frames %ld):", g_frames);
    for (int i = 0; i < SPB_ABI_COUNT; ++i)
        if (g_calls[i] && len < (int)sizeof line - 64) {
            len += _snprintf(line + len, sizeof line - len, " %s=%ld", g_abi[i].name, g_calls[i]);
            g_calls[i] = 0;
        }
    log_line("%s", line);
}

/* What the stubs keep between the call into the original and its return, for each
   thread: the window's thread calls _fn_WMFOCUS, _fn_WMACTIVATE and _fn_WMMOVE from
   the window procedure while the game's thread is inside _Init3DEngine or drawing a
   frame. One stack for both once gave each thread the other's return address: the
   game closed while starting, now and then, on the test PC (2026-12-03). Nesting is
   shallow. */
#define SPB_DEPTH 64
typedef struct { DWORD ret, arg1; int idx, logged; } Call;   /* the game's return address, its second argument, the export */
static __declspec(thread) Call t_call[SPB_DEPTH];
static __declspec(thread) int t_depth;

/* SPB_RENDER_PAGE=N: the Nth _AffichePageEcran@32's page, 640x480 at 16 bits
   (unverified: the format is what this dump is for), to out/trace/page.raw */
static long g_page_dump = -1, g_pages;
static int g_idx_page = -1;

/* _fn_vCalculNormalesPyramideVisionDll@8 hands the game the four side planes of the
   view, and the game leaves out every object whose sphere is outside one of them
   (0x44afa0). The original gets them wrong: they are noise whose size depends on the
   address where Windows loaded RenderD3D5.dll, another one in each start. Small, and
   nothing is left out; larger, and King Kong's parts and far buildings come and go
   from frame to frame, translated or not (docs/render_abi.md, "The view's planes").
   With our own picture the planes are zero: nothing is outside a side, and the game
   still leaves out what is behind the camera. SPB_ORIG_PLANES=1 keeps the original's. */
static int g_idx_planes = -1, g_orig_planes;

static void dump_page(const void *page)
{
    char path[MAX_PATH * 2], dir[MAX_PATH];
    self_dir(dir, sizeof dir);
    _snprintf(path, sizeof path, "%s\\..\\..\\..\\out\\trace\\page.raw", dir);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    __try { fwrite(page, 2, 640 * 480, f); }
    __except (EXCEPTION_EXECUTE_HANDLER) { log_line("!! page %p not readable", page); }
    fclose(f);
    log_line("page %ld (%p) dumped to %s", g_pages, page, path);
}

/* Called by every stub before the original, with the pushad block: the game's
   return address sits right above it, then the arguments. */
void __stdcall spb_record(int i, DWORD *regs)
{
    const DWORD *args = regs + 9;
    EnterCriticalSection(&g_lock);
    if (!g_ready) {
        load_original();
        g_ready = 1;
        for (int k = 0; k < SPB_ABI_COUNT; ++k)
            if (!strcmp(g_abi[k].name, "_AffichePageEcran@32")) g_idx_page = k;
            else if (!strcmp(g_abi[k].name, "_fn_vCalculNormalesPyramideVisionDll@8")) g_idx_planes = k;
    }
    g_calls[i]++;
    g_total[i]++;
    if (i == g_idx_frame) g_frames++;
    int logged = 0;
    if (g_total[i] <= FIRST_CALLS_LOGGED) { log_args("first", i, args); logged = 1; }
    if (g_seq_from >= 0 && g_frames >= g_seq_from && g_frames < g_seq_from + 2) { log_args("seq  ", i, args); logged = 1; }
    if (i == g_idx_page && ++g_pages == g_page_dump) dump_page((const void *)args[0]);
    if (!strcmp(g_abi[i].name, "_Init3DEngine@32")) memcpy(g_init_args, args, sizeof g_init_args);
    if (i == g_idx_page && bridge_enabled()) bridge_page(args);
    if (t_depth >= SPB_DEPTH) {             /* never seen: without the address there is no way back */
        log_line("!! %d calls into the renderer inside one another", t_depth);
        TerminateProcess(GetCurrentProcess(), 0xDEAD);
    }
    t_call[t_depth].ret = regs[8];
    t_call[t_depth].arg1 = args[1];         /* only read back for an export that has it */
    t_call[t_depth].idx = i;
    t_call[t_depth].logged = logged;
    t_depth++;
    DWORD now = GetTickCount();
    if (now - g_last_dump >= 1000) { dump_counts(); g_last_dump = now; }
    LeaveCriticalSection(&g_lock);
}

/* Called by every stub after the original returned, with the pushad block of
   that moment: eax (and edx) are what the game is about to receive, and the word
   above the block is where the stub returns, filled in here. A float result stays
   on the x87 stack, which nothing here touches. */
void __stdcall spb_after(DWORD *regs)
{
    EnterCriticalSection(&g_lock);
    const Call *call = &t_call[--t_depth];
    regs[8] = call->ret;
    if (bridge_enabled()) {
        const char *done = g_abi[call->idx].name;
        if (call->idx == g_idx_planes && !g_orig_planes)
            memset((void *)(UINT_PTR)call->arg1, 0, 4 * 3 * sizeof(int));
        if (!strcmp(done, "_Init3DEngine@32") && regs[7])
            bridge_after_init(g_orig, (HWND)(UINT_PTR)g_init_args[0], (int)g_init_args[3],
                              (int)g_init_args[4], log_line);
        else if (!strcmp(done, "_ShutDown3DEngine@0"))
            bridge_shutdown();
        else
            bridge_tick();
    }
    if (call->logged) {
        const char *name = g_abi[call->idx].name;
        log_line("      -> %08lx  (%s)", regs[7], name);
        /* the blocks a stand-in must hand back the same way */
        if (regs[7] && (!strcmp(name, "_Init3DEngine@32") || !strcmp(name, "_GetAvailableAdaptersDLL@0"))) {
            const BYTE *b = (const BYTE *)(UINT_PTR)regs[7];
            char hex[3 * 64 + 1];
            __try {
                for (int k = 0; k < 64; ++k) sprintf(hex + 3 * k, "%02x ", b[k]);
                log_line("         %s", hex);
                if (b[0] && b[0] < 8 && name[1] == 'G') log_line("         \"%s\"", (const char *)b + 1);
            } __except (EXCEPTION_EXECUTE_HANDLER) { log_line("         (not readable)"); }
        }
    }
    LeaveCriticalSection(&g_lock);
}

/* The 46 stubs, exported under the original names by abi.def. Each takes the
   same argument bytes as the original so its symbol is _spb_fwd_<i>@<N>; naked,
   so the parameters are only there for that decoration.

   Entry: record (spb_record keeps the game's return address), then take that address
   off the stack and call the original with the arguments where they are (it pops
   them, __stdcall). Exit: room for the return address, which spb_after puts back,
   and go home. The registers (eax and edx carry the result) and st0 are untouched;
   the flags are volatile anyway. */
#define FWD(i, params)                                                        \
    __declspec(naked) void __stdcall spb_fwd_##i params {                     \
        __asm pushad                                                          \
        __asm push esp                                                        \
        __asm push i                                                          \
        __asm call spb_record                                                 \
        __asm popad                                                           \
        __asm lea esp, [esp + 4]                                              \
        __asm call dword ptr g_real[4 * i]                                    \
        __asm push eax                                                        \
        __asm pushad                                                          \
        __asm push esp                                                        \
        __asm call spb_after                                                  \
        __asm popad                                                           \
        __asm ret                                                             \
    }
#include "abi_stubs.h"
#undef FWD

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        InitializeCriticalSection(&g_lock);
        g_tick0 = g_last_dump = GetTickCount();
        open_log();
        char seq[32];
        if (GetEnvironmentVariableA("SPB_RENDER_SEQ", seq, sizeof seq)) g_seq_from = atol(seq);
        g_orig_planes = GetEnvironmentVariableA("SPB_ORIG_PLANES", NULL, 0) > 0;
        if (GetEnvironmentVariableA("SPB_RENDER_PAGE", seq, sizeof seq)) g_page_dump = atol(seq);
        log_line("--- spb_render_proxy attached, %d exports, sequence from frame %ld ---",
                 SPB_ABI_COUNT, g_seq_from);
    } else if (reason == DLL_PROCESS_DETACH) {
        char line[4096];
        int len = _snprintf(line, sizeof line, "totals (frames %ld):", g_frames);
        for (int i = 0; i < SPB_ABI_COUNT; ++i)
            if (g_total[i] && len < (int)sizeof line - 64)
                len += _snprintf(line + len, sizeof line - len, " %s=%ld", g_abi[i].name, g_total[i]);
        log_line("%s", line);
        log_line("--- spb_render_proxy detached ---");
        if (g_log) fclose(g_log);
    }
    return TRUE;
}
