/* spb_recomp.dll: translated functions (tools/x86recomp.py) put to work inside the
 * running original game, one by one (docs/recomp_plan.md, "How it is checked").
 *
 * spbloader.exe injects it while the game is still suspended (SPB_RECOMP set), so
 * nothing runs yet when each translated function's entry is overwritten with a jump
 * to its thunk. The thunk saves the registers, moves its own stack 64 KB down (the
 * translated code pushes onto the guest's stack, which is this same stack, above),
 * and calls rt_run, which fills a Ctx, runs the C, and hands back the registers and
 * the return address the C's "ret" left; the thunk loads them and returns there.
 *
 * SPB_RECOMP_CHECK=1: before each translated run, the original runs too (its first
 * instructions copied into a trampoline that jumps back after them), with the same
 * arguments copied from the stack, and both eax are compared: for the pure
 * functions the first steps translate (strlen first, 0x48aa30). Mismatches are
 * logged; the translated result is the one the game gets.
 *
 * Log: %SPB_RECOMP_LOG%, else <repository>\out\trace\recomp.log.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <math.h>

#include "x86_rt.h"

typedef struct { DWORD edi, esi, ebp, esp, ebx, edx, ecx, eax; } Pushad;          /* pushad's order */
/* the thunk reads these: the registers, then the FPU stack to load (deepest first)
   and the control word (offsets 0x28, 0x2c, 0x30 in its assembly) */
typedef struct { DWORD edi, esi, ebp, pad, ebx, edx, ecx, eax, esp, eip; DWORD nfp, fcw; double fp[8];
                 DWORD eflags; } Exit;                     /* eflags at 0x70 */

/* ------------------------------------------------------------ the FPU stack across
 * MSVC's __ftol takes its argument in st(0), and float functions return in st(0): the
 * whole x87 stack crosses between native and translated code, both ways. The thunk
 * and the native calls take it with fnsave (which also empties the real FPU) and
 * give it back with fld. (The 98.9% build lost the menu's cursor: the translated
 * __ftol found an empty stack, 2026-11-29.) */
static double ext80(const BYTE *p)
{
    uint64_t mant;
    uint16_t se;
    memcpy(&mant, p, 8);
    memcpy(&se, p + 8, 2);
    int sign = se >> 15, e = se & 0x7fff;
    double v;
    if (!e && !mant) v = 0.0;
    else if (e == 0x7fff) v = (mant << 1) ? NAN : INFINITY;
    else v = ldexp((double)mant, e - 16383 - 63);
    return sign ? -v : v;
}

/* the values in an fnsave image, ST(0) first; how many */
static int fsave_values(const BYTE *img, double *out, uint32_t *cw)
{
    DWORD sw, tw;
    WORD w;
    memcpy(&w, img, 2);
    memcpy(&sw, img + 4, 4);
    memcpy(&tw, img + 8, 4);
    *cw = w;
    int top = (sw >> 11) & 7, n = 0;
    for (int i = 0; i < 8; ++i) {
        int phys = (top + i) & 7;
        if (((tw >> (phys * 2)) & 3) == 3) break;       /* empty */
        out[n++] = ext80(img + 28 + i * 10);
    }
    return n;
}

static void fpu_in(Ctx *c, const BYTE *img)
{
    double v[8];
    int n = fsave_values(img, v, &c->fcw);
    c->ftop = 0;
    c->ftag = 0;
    for (int i = n - 1; i >= 0; --i) fpush(c, v[i]);
}

/* the Ctx's stack, deepest first, and how many; the Ctx's stack left empty */
static int fpu_out(Ctx *c, double *out)
{
    int n = fdepth(c);
    for (int k = 0; k < n; ++k) out[k] = ST(n - 1 - k);
    c->ftop = 0;
    c->ftag = 0;
    return n;
}

static __declspec(thread) Exit t_exit;
static FILE *g_log;
static CRITICAL_SECTION g_lock;
static int g_check;
static void *g_tramp[4096];
static volatile LONG g_calls[4096], g_mismatch[4096];

static void log_line(const char *fmt, ...)
{
    if (!g_log) return;
    EnterCriticalSection(&g_lock);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_lock);
}

/* The original, called on a copy of the call's first 8 stack words, with its ecx
   and edx (thiscall, fastcall): eax and edx come back, and st(0) when it returns a
   float. esp is put back from ebp, whatever the callee popped (stdcall). */
__declspec(naked) static void __cdecl call_orig(void *tramp, const DWORD *args, int is_float,
                                                DWORD *out, double *fout, DWORD ecx_in, DWORD edx_in)
{
    __asm {
        push ebp
        mov ebp, esp
        push ebx
        push esi
        push edi
        sub esp, 32
        mov esi, [ebp+12]
        mov edi, esp
        mov ecx, 8
        rep movsd
        mov ecx, [ebp+28]
        mov edx, [ebp+32]
        call dword ptr [ebp+8]
        mov esi, [ebp+20]
        mov [esi], eax
        mov [esi+4], edx
        cmp dword ptr [ebp+16], 0
        je not_float
        mov esi, [ebp+24]
        fstp qword ptr [esi]
    not_float:
        lea esp, [ebp-12]
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret
    }
}

static volatile LONG g_checked;

/* ------------------------------------------------------------ calls out of the C
 * A translated target is called as C. Anything else runs natively: the guest's
 * registers are loaded, esp becomes the guest's (this same thread stack, above the
 * C's frames), the target is called, and the registers go back into the Ctx. The
 * Ctx is found again after the call through a TLS slot (TlsAlloc): fs:[0xE10+4n]. */
static DWORD g_tls;
/* The lowest of this thread's frames of ours, while native code runs on the guest's
   stack above them: a translated function it calls (a thunk) must put its own frames
   below it, not 64 KB under the guest's esp, which can be above (the first try with
   every function in place overwrote rt_run's own return address, 2026-11-29). */
static DWORD g_floor;
static RecompEntry g_sorted[4096];
static int g_nsorted;

static RecompFn lookup(uint32_t a)
{
    int lo = 0, hi = g_nsorted - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (g_sorted[mid].addr == a) return g_sorted[mid].fn;
        if (g_sorted[mid].addr < a) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

static void __cdecl trail_dump(const Ctx *c);

__declspec(naked) static void __cdecl rt_native(Ctx *c, uint32_t target)
{
    __asm {
        push ebp
        push ebx
        push esi
        push edi
        mov edx, g_tls
        push dword ptr fs:[0E10h + edx*4]   ; the slot's previous value (nested calls)
        mov edx, g_floor
        push dword ptr fs:[0E10h + edx*4]   ; and the floor's
        mov fs:[0E10h + edx*4], esp         ; our frames end here
        mov edx, g_tls
        mov eax, [esp+28]                   ; c
        mov ecx, [esp+32]                   ; target
        mov [eax]Ctx.host_esp, esp
        mov fs:[0E10h + edx*4], eax
        mov edx, [eax]Ctx.esp
        mov [edx-8], ecx                    ; the target, just below the guest's stack
        mov esp, edx
        fldcw word ptr [eax]Ctx.fcw
        mov ecx, [eax]Ctx.nat_n             ; the FPU stack the callee may take (st(0) for __ftol)
        lea esi, [eax]Ctx.nat_in
        test ecx, ecx
        jz nat_done
    nat_load:
        fld qword ptr [esi]
        add esi, 8
        dec ecx
        jnz nat_load
    nat_done:
        mov ecx, [eax]Ctx.ecx
        mov edx, [eax]Ctx.edx
        mov ebx, [eax]Ctx.ebx
        mov ebp, [eax]Ctx.ebp
        mov esi, [eax]Ctx.esi
        mov edi, [eax]Ctx.edi
        push dword ptr [eax]Ctx.eflags_io   ; the flags the callee may read (0x486fed)
        popfd
        mov eax, [eax]Ctx.eax
        call dword ptr [esp-8]
        pushfd
        push eax
        push edx
        mov edx, g_tls
        mov eax, fs:[0E10h + edx*4]
        pop dword ptr [eax]Ctx.edx
        pop dword ptr [eax]Ctx.eax
        pop dword ptr [eax]Ctx.eflags_io
        mov [eax]Ctx.ecx, ecx
        mov [eax]Ctx.ebx, ebx
        mov [eax]Ctx.ebp, ebp
        mov [eax]Ctx.esi, esi
        mov [eax]Ctx.edi, edi
        mov [eax]Ctx.esp, esp
        fnsave [eax]Ctx.fsave               ; the FPU as the callee left it (then empty)
        mov ecx, [eax]Ctx.ecx
        cmp dword ptr [eax]Ctx.host_esp, 0
        jne fine
        push eax                            ; still on the guest's stack: say what happened
        call trail_dump
    fine:
        mov esp, [eax]Ctx.host_esp
        mov edx, g_floor
        pop dword ptr fs:[0E10h + edx*4]
        mov edx, g_tls
        pop dword ptr fs:[0E10h + edx*4]
        pop edi
        pop esi
        pop ebx
        pop ebp
        ret
    }
}

/* The last calls in and out of the C, every thread mixed, dumped when the game
   faults: which native call came back to a Ctx that was no longer there */
typedef struct { DWORD tid, what, target, ctx, esp; } Trail;
static Trail g_trail[256];
static volatile LONG g_trail_n;

static void trail(DWORD what, DWORD target, const Ctx *c)
{
    LONG i = InterlockedIncrement(&g_trail_n) & 255;
    g_trail[i].tid = GetCurrentThreadId();
    g_trail[i].what = what;
    g_trail[i].target = target;
    g_trail[i].ctx = (DWORD)(UINT_PTR)c;
    g_trail[i].esp = c ? c->esp : 0;
}

static void __cdecl trail_dump(const Ctx *c)
{
    log_line("!! a native call came back to Ctx %p, whose frames are gone (host esp %08lx), thread %lu;"
             " the last calls (oldest first):", (void *)c, c ? c->host_esp : 0, GetCurrentThreadId());
    LONG n = g_trail_n;
    for (LONG k = n - 63; k <= n; ++k) {
        const Trail *t = &g_trail[k & 255];
        if (!t->tid) continue;
        log_line("   thread %5lu %-7s %08lx  ctx %08lx  guest esp %08lx", t->tid,
                 t->what == 1 ? "native" : t->what == 2 ? "back" : "enter", t->target, t->ctx, t->esp);
    }
    TerminateProcess(GetCurrentProcess(), 0xDEAD);
}

void rt_jump(Ctx *c, uint32_t target)
{
    RecompFn f = lookup(target);
    if (f) {                                /* the return address is already there */
        f(c);
        return;
    }
    /* natively: the return address comes off first, so the target sees its arguments
       where they are; its own ret (with the stdcall pop) comes back here */
    uint32_t ret = RD32(c->esp);
    c->esp += 4;
    trail(1, target, c);
    c->nat_n = (uint32_t)fpu_out(c, c->nat_in);
    c->eflags_io = flags_get(c);
    rt_native(c, target);
    flags_set(c, c->eflags_io);
    fpu_in(c, c->fsave);
    trail(2, target, c);
    c->eip = ret;
}

void rt_bad_jump(Ctx *c, uint32_t target, uint32_t where)
{
    log_line("!! switch at %08x went to %08x, not in its table", where, target);
    rt_jump(c, target);                     /* still taken: natively, a tail call */
}

void rt_call(Ctx *c, uint32_t target, uint32_t ret)
{
    RecompFn f = lookup(target);
    if (f) {
        c->esp -= 4;
        WR32(c->esp, ret);
        f(c);
    } else {
        trail(1, target, c);
        c->nat_n = (uint32_t)fpu_out(c, c->nat_in);
        c->eflags_io = flags_get(c);
        rt_native(c, target);
        flags_set(c, c->eflags_io);
        fpu_in(c, c->fsave);
        trail(2, target, c);
    }
}

Exit *__cdecl rt_run(BYTE *block)
{
    Pushad *r = (Pushad *)(block + 108);  /* after the FPU's image */
    Ctx c;
    /* the stub pushed the index over the return address, the thunk the caller's flags */
    int i = (int)RD32(r->esp + 4);
    memset(&c, 0, sizeof c);
    c.eax = r->eax; c.ecx = r->ecx; c.edx = r->edx; c.ebx = r->ebx;
    c.esp = r->esp + 8;                   /* at entry: the return address */
    c.ebp = r->ebp; c.esi = r->esi; c.edi = r->edi;
    fpu_in(&c, block);
    flags_set(&c, RD32(r->esp));          /* what the caller left in EFLAGS (see eflags_io) */
    int fpu_args = fdepth(&c) != 0;      /* floats handed in on the FPU stack (__ftol) */
    LONG n = InterlockedIncrement(&g_calls[i]);
    trail(0, g_recomp_table[i].addr, &c);

    DWORD in_ecx = c.ecx, in_edx = c.edx, in_esp = c.esp;
    g_recomp_table[i].fn(&c);
    /* SPB_RECOMP_CHECK: a pure function's original runs on the same call, after, and
       the results must agree (a float to 1 part in 10^5: the game runs the FPU at
       24 bits, the translation at 53) */
    /* (not with floats handed in on the FPU stack: the original would need them there) */
    if (g_check && g_tramp[i] && g_recomp_table[i].pure && !fpu_args) {
        DWORD got[2];
        double fgot = 0;
        int is_float = fdepth(&c) != 0;      /* (before fpu_out empties it) */
        call_orig(g_tramp[i], (const DWORD *)(UINT_PTR)(in_esp + 4), is_float, got, &fgot, in_ecx, in_edx);
        double fmine = c.fp[c.ftop & 7];
        int bad = is_float ? !(fabs(fgot - fmine) <= 1e-5 * (fabs(fgot) + 1e-3) || (fgot != fgot && fmine != fmine))
                           : got[0] != c.eax;
        InterlockedIncrement(&g_checked);
        if (bad && InterlockedIncrement(&g_mismatch[i]) <= 10) {
            if (is_float)
                log_line("MISMATCH %08x call %ld: original %.9g, translated %.9g", g_recomp_table[i].addr, n, fgot, fmine);
            else
                log_line("MISMATCH %08x call %ld: original eax %08lx, translated %08lx",
                         g_recomp_table[i].addr, n, got[0], c.eax);
        }
    }
    if ((n & (n - 1)) == 0 && n >= 1024)            /* 1024, 2048... calls */
        log_line("%08x: %ld calls, %ld mismatches (%ld checks in all)", g_recomp_table[i].addr, n,
                 g_mismatch[i], g_checked);

    t_exit.eax = c.eax; t_exit.ecx = c.ecx; t_exit.edx = c.edx; t_exit.ebx = c.ebx;
    t_exit.ebp = c.ebp; t_exit.esi = c.esi; t_exit.edi = c.edi;
    t_exit.esp = c.esp;
    t_exit.eip = c.eip;
    t_exit.fcw = c.fcw;
    t_exit.eflags = flags_get(&c);
    t_exit.nfp = (DWORD)fpu_out(&c, t_exit.fp);
    return &t_exit;
}

/* Where our frames go when a translated function is entered: a stack of our own
   per thread (1 MB, made on the thread's first call), or, when native code called
   from our C called back into translated code, just below our frames already in use
   (g_floor). Our frames once sat 64 KB under the guest's esp, on the thread's own
   stack: native code called from the C grew down into them (the display bridge's
   Vulkan present, through the original renderer, 2026-11-29). */
static DWORD g_hosttop;

static DWORD __cdecl host_sp(void)
{
    DWORD floor = (DWORD)(UINT_PTR)TlsGetValue(g_floor);
    if (floor) return floor - 64;
    DWORD top = (DWORD)(UINT_PTR)TlsGetValue(g_hosttop);
    if (!top) {
        BYTE *base = (BYTE *)VirtualAlloc(NULL, 1 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!base) return 0;
        top = (DWORD)(UINT_PTR)(base + (1 << 20) - 64);
        TlsSetValue(g_hosttop, (void *)(UINT_PTR)top);
    }
    return top;
}

/* What every translated function's entry jumps to, after its stub pushed its index:
   the registers saved, our stack (host_sp), rt_run, then the registers and the
   return the translated code left. */
__declspec(naked) static void common_thunk(void)
{
    __asm {
        pushfd                              ; the caller's flags (Ctx.eflags_io)
        pushad
        sub esp, 108
        fnsave [esp]                        ; the FPU's stack (the real FPU is left empty)
        mov ebx, esp                        ; the FPU image, the Pushad block, the index
        call host_sp                        ; (still on the guest's stack, shallow)
        mov esp, eax
        push ebx
        call rt_run
        mov esp, [eax+20h]                  ; the guest's esp after its ret
        push dword ptr [eax+24h]            ; where it returns
        mov edi, [eax]
        mov esi, [eax+4]
        mov ebp, [eax+8]
        fldcw word ptr [eax+2Ch]
        mov ecx, [eax+28h]                  ; the FPU stack, deepest first
        lea esi, [eax+30h]
        test ecx, ecx
        jz fpu_done
    fpu_load:
        fld qword ptr [esi]
        add esi, 8
        dec ecx
        jnz fpu_load
    fpu_done:
        mov esi, [eax+4]
        mov ebx, [eax+10h]
        mov edx, [eax+14h]
        mov ecx, [eax+18h]
        push dword ptr [eax+70h]            ; the flags the translation left
        popfd
        mov eax, [eax+1Ch]
        ret
    }
}

/* a function's stub: push its index, jump to the common thunk */
static BYTE *make_thunk(BYTE *p, int index)
{
    *p++ = 0x68;                            /* push imm32 */
    memcpy(p, &index, 4); p += 4;
    *p++ = 0xE9;                            /* jmp common_thunk */
    INT32 rel = (INT32)((BYTE *)common_thunk - (p + 4));
    memcpy(p, &rel, 4); p += 4;
    return p;
}

/* SPB_RECOMP: "all", a list of addresses, or @file with the list (a command line
   is too short for thousands; the first lists of 4096 characters were cut short) */
static int wanted(DWORD addr)
{
    static char list[65536];
    static int loaded;
    if (!loaded) {
        loaded = 1;
        if (!GetEnvironmentVariableA("SPB_RECOMP", list, sizeof list)) list[0] = 0;
        if (list[0] == '@') {
            FILE *f = fopen(list + 1, "rb");
            size_t n = f ? fread(list, 1, sizeof list - 1, f) : 0;
            if (f) fclose(f);
            list[n] = 0;
        }
    }
    if (!list[0]) return 0;
    if (!_stricmp(list, "all") || !strcmp(list, "1")) return 1;
    char hex[16];
    _snprintf(hex, sizeof hex, "%x", addr);
    return strstr(list, hex) != NULL;
}

/* SPB_RECOMP_MODULE: the module these translated functions belong to, put in place
   when it is loaded (spb_recomp_render.dll, loaded by spb_render_proxy.dll after the
   original RenderD3D5.dll); without it, the game's exe */
#ifndef SPB_RECOMP_MODULE
#define SPB_RECOMP_MODULE NULL
#endif

uint32_t g_rb;                              /* the module's distance from its own base */

static void install(void)
{
    /* The generated code's addresses are the module's own (Ghidra's); loaded elsewhere
       (RenderD3D5.dll usually is: menu.dll takes 0x10000000 first) they all move by
       g_rb, which the code adds where the loader fixed up an address (RB) */
    HMODULE mod = GetModuleHandleA(SPB_RECOMP_MODULE);
    if (!mod) {
        log_line("!! %s is not loaded: nothing put in place", SPB_RECOMP_MODULE ? SPB_RECOMP_MODULE : "the exe");
        return;
    }
    g_rb = (uint32_t)(UINT_PTR)mod - g_recomp_base;
    g_tls = TlsAlloc();
    g_floor = TlsAlloc();
    g_hosttop = TlsAlloc();
    if (g_tls >= 64 || g_floor >= 64 || g_hosttop == TLS_OUT_OF_INDEXES) {
        log_line("!! TLS slots %lu, %lu are not among the first 64: nothing put in place", g_tls, g_floor);
        return;
    }
    /* Only the functions in SPB_RECOMP: a translated function calls the others
       natively. With every translated function here, SPB_RECOMP=419fd0 also ran
       0x446260, 0x44ae20, 0x444470... translated (its calls), and the bisection of
       the squashed 3D blamed the top of that tree, not the function at fault
       (2026-11-30). */
    for (int i = 0; g_recomp_table[i].fn && g_nsorted < 4096; ++i)
        if (wanted(g_recomp_table[i].addr)) {
            g_sorted[g_nsorted] = g_recomp_table[i];
            g_sorted[g_nsorted++].addr += g_rb;         /* where the module is */
        }
    for (int i = 1; i < g_nsorted; ++i)                 /* insertion sort, by address */
        for (int j = i; j > 0 && g_sorted[j - 1].addr > g_sorted[j].addr; --j) {
            RecompEntry t = g_sorted[j]; g_sorted[j] = g_sorted[j - 1]; g_sorted[j - 1] = t;
        }
    BYTE *code = (BYTE *)VirtualAlloc(NULL, 4096 * 160, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!code) return;
    int n = 0, on = 0;
    for (int i = 0; g_recomp_table[i].fn && i < 4096; ++i, ++n) {
        BYTE *entry = (BYTE *)(UINT_PTR)(g_recomp_table[i].addr + g_rb);
        if (!wanted(g_recomp_table[i].addr)) continue;
        int pro = g_recomp_table[i].prologue;
        /* A function the translator found through a pointer (prologue -1) is not
           patched: translated code that calls it finds the translation (lookup), and
           its bytes are left alone, in case that pointer was not to a function. Native
           callers (Windows calling back) still run the original. */
        if (pro < 0) continue;
        if (g_check && pro >= 5) {          /* the original, kept callable */
            BYTE *t = code + i * 160 + 96;
            memcpy(t, entry, pro);
            t[pro] = 0xE9;
            INT32 rel = (INT32)((entry + pro) - (t + pro + 5));
            memcpy(t + pro + 1, &rel, 4);
            g_tramp[i] = t;
        }
        BYTE *thunk = code + i * 160;
        make_thunk(thunk, i);
        DWORD old;
        VirtualProtect(entry, 5, PAGE_EXECUTE_READWRITE, &old);
        entry[0] = 0xE9;
        INT32 rel = (INT32)(thunk - (entry + 5));
        memcpy(entry + 1, &rel, 4);
        VirtualProtect(entry, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), entry, 5);
        on++;
    }
    log_line("--- spb_recomp%s%s: %d translated functions, %d put in place, check %s ---",
             SPB_RECOMP_MODULE ? " " : "", SPB_RECOMP_MODULE ? SPB_RECOMP_MODULE : "", n, on, g_check ? "on" : "off");
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        InitializeCriticalSection(&g_lock);
        char path[MAX_PATH * 2];
        if (!GetEnvironmentVariableA("SPB_RECOMP_LOG", path, sizeof path)) {
            char dir[MAX_PATH];
            GetModuleFileNameA(h, dir, MAX_PATH);
            char *s = strrchr(dir, '\\');
            if (s) *s = 0;
            _snprintf(path, sizeof path, "%s\\..\\..\\..\\out\\trace\\recomp.log", dir);
        }
        g_log = fopen(path, "a");
        g_check = GetEnvironmentVariableA("SPB_RECOMP_CHECK", NULL, 0) > 0;
        install();                          /* the game is still suspended */
    }
    return TRUE;
}
