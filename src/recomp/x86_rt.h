/* Runtime of the C that tools/x86recomp.py generates from SpeedBusters.exe:
 * the registers, the lazy flags and memory access (docs/recomp_plan.md).
 *
 * Built two ways: 32-bit inside the original game (the oracle, oracle/recomp_rt.c),
 * where a guest address is a real address; and later 64-bit in our own program,
 * where it is an offset into the region that holds the guest's address space
 * (SPB_GUEST_BASE). The generated code only goes through RD and WR. */
#ifndef SPB_X86_RT_H
#define SPB_X86_RT_H

#include <stdint.h>
#include <string.h>
#if defined(_MSC_VER)
#include <intrin.h>                  /* __rdtsc, __cpuidex, _Interlocked*, __readfsdword */
/* C4733: the CRT's SEH frames (mov fs:[0], esp) set through __writefsdword; the
   handlers are the original's, registered in the original's own SAFESEH table */
#pragma warning(disable: 4733)
#elif defined(_WIN32)
#include <intrin.h>                  /* the same, with llvm-mingw (NicoLauncher's builds) */
#endif

typedef struct {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t eip;                    /* where a ret went */
    /* lazy flags: the last instruction that set them */
    uint32_t fl_a, fl_b, fl_r;
    uint8_t fl_kind, fl_size, fl_cf;  /* fl_cf: CF kept across inc/dec, or a shift's */
    uint8_t fl_of;                    /* a shift's or a multiply's OF */
    uint32_t host_esp;                /* the oracle's native calls: where its own stack was */
    /* the x87: an 8-deep stack of doubles, its top, status and control words */
    double fp[8];
    uint32_t ftop;
    uint32_t fsw, fcw;
    /* the oracle's native calls: the FPU stack handed over (deepest first) and the
       FPU as the callee left it (fnsave's image) */
    uint32_t nat_n;
    double nat_in[8];
    uint8_t fsave[108];
    /* which of the 8 registers (physical, as ftop counts) hold a value: ffree empties
       one without moving the top, and 0x48521d (a hand-written dot product) leaves
       the stack with ffree and fincstp. Counting the depth from ftop alone, each of
       its calls handed one stale value back to the native caller, the real FPU stack
       filled up, and its next loads came out as NaN: the selection screen's 3D drew
       flat on one row (2026-11-30). */
    uint32_t ftag;
    /* the oracle's native calls and thunks: EFLAGS in and out. The C runtime's
       acos (0x486fd0) calls 0x48c018, which answers in ZF, then jumps on ZF in
       0x486fed, which stays native: without the flags crossing, acos took the
       wrong branch and every car stuck by the start at 120 frames a second
       (a 120 Hz PC, 2026-11-30). */
    uint32_t eflags_io;
    /* EFLAGS beyond the arithmetic ones that the program sets itself: DF (std, cld;
       the string instructions go down with it) and AC, ID (the CPUID check at
       0x4a03d0 toggles ID with pushfd/popfd) */
    uint32_t efl_sys;
    /* the 64-bit program: where this thread's TEB is in the guest's memory (fs:) */
    uint32_t fs_base;
} Ctx;

/* field offsets the oracle's assembly uses (oracle/recomp_rt.c) */
#define CTX_EAX 0
#define CTX_ECX 4
#define CTX_EDX 8
#define CTX_EBX 12
#define CTX_ESP 16
#define CTX_EBP 20
#define CTX_ESI 24
#define CTX_EDI 28

enum { F_ADD, F_SUB, F_LOGIC, F_INC, F_DEC, F_SHIFT, F_MUL, F_SAHF };

#ifdef SPB_GUEST_BASE
extern uint8_t *g_guest;
#define GUEST(a) (g_guest + (uint32_t)(a))
#else
#define GUEST(a) ((uint8_t *)(uintptr_t)(uint32_t)(a))
#endif

static inline uint32_t RD8(uint32_t a) { return *GUEST(a); }
static inline uint32_t RD16(uint32_t a) { uint16_t v; memcpy(&v, GUEST(a), 2); return v; }
static inline uint32_t RD32(uint32_t a) { uint32_t v; memcpy(&v, GUEST(a), 4); return v; }
static inline void WR8(uint32_t a, uint32_t v) { *GUEST(a) = (uint8_t)v; }
static inline void WR16(uint32_t a, uint32_t v) { uint16_t x = (uint16_t)v; memcpy(GUEST(a), &x, 2); }
static inline void WR32(uint32_t a, uint32_t v) { memcpy(GUEST(a), &v, 4); }

/* fs:[off], the thread's TEB (the C runtime's SEH frames at fs:[0]): the real one
   inside the original process, the guest's own in the 64-bit program */
#ifdef SPB_GUEST_BASE
#define FS_RD32(off) RD32(c->fs_base + (uint32_t)(off))
#define FS_WR32(off, v) WR32(c->fs_base + (uint32_t)(off), (v))
#else
#define FS_RD32(off) __readfsdword(off)
#define FS_WR32(off, v) __writefsdword((off), (v))
#endif

static inline uint32_t sz_mask(int size) { return size == 4 ? 0xffffffffu : (1u << (size * 8)) - 1; }
static inline uint32_t sz_sign(int size) { return 1u << (size * 8 - 1); }

static inline int flag_cf(const Ctx *c)
{
    uint32_t m = sz_mask(c->fl_size), a = c->fl_a & m, b = c->fl_b & m, r = c->fl_r & m;
    switch (c->fl_kind) {
    case F_ADD: return r < a;
    case F_SUB: return a < b;
    case F_INC: case F_DEC: case F_SHIFT: case F_MUL: case F_SAHF: return c->fl_cf;
    default: return 0;
    }
}

static inline int flag_of(const Ctx *c)
{
    uint32_t s = sz_sign(c->fl_size), a = c->fl_a, b = c->fl_b, r = c->fl_r;
    switch (c->fl_kind) {
    case F_ADD: return (((a ^ r) & (b ^ r)) & s) != 0;
    case F_SUB: return (((a ^ b) & (a ^ r)) & s) != 0;
    case F_INC: return (r & sz_mask(c->fl_size)) == s;
    case F_DEC: return (r & sz_mask(c->fl_size)) == s - 1;
    case F_SHIFT: case F_MUL: case F_SAHF: return c->fl_of;
    default: return 0;
    }
}

static inline int flag_pf(const Ctx *c)
{
    if (c->fl_kind == F_SAHF) return (c->fl_a >> 2) & 1;
    uint32_t v = c->fl_r & 0xff;
    v ^= v >> 4; v ^= v >> 2; v ^= v >> 1;
    return !(v & 1);
}

#define CC_Z (c->fl_kind == F_SAHF ? (c->fl_a & 0x40) != 0 : (c->fl_r & sz_mask(c->fl_size)) == 0)
#define CC_S (c->fl_kind == F_SAHF ? (c->fl_a & 0x80) != 0 : (c->fl_r & sz_sign(c->fl_size)) != 0)
#define CC_C flag_cf(c)
#define CC_O flag_of(c)
#define CC_P flag_pf(c)

/* The flags as EFLAGS (CF, PF, ZF, SF, OF; IF and bit 1 set), and back. AF is not kept. */
#define EFL_SYS 0x240400u            /* ID, AC, DF */
static inline uint32_t flags_get(const Ctx *c)
{
    return 0x202u | (c->efl_sys & EFL_SYS) | (uint32_t)flag_cf(c) | ((uint32_t)flag_pf(c) << 2) | ((uint32_t)CC_Z << 6) |
           ((uint32_t)CC_S << 7) | ((uint32_t)flag_of(c) << 11);
}
static inline void flags_set(Ctx *c, uint32_t f)
{
    c->fl_kind = F_SAHF; c->fl_size = 1; c->fl_a = f & 0xff;
    c->fl_cf = (uint8_t)(f & 1); c->fl_of = (uint8_t)((f >> 11) & 1);
    c->efl_sys = f & EFL_SYS;
}
/* rotates and bit tests: only CF (and OF) change, the rest of the flags stay */
static inline void flags_cf_of(Ctx *c, int cf, int of)
{
    flags_set(c, (flags_get(c) & ~0x801u) | (uint32_t)(cf & 1) | ((uint32_t)(of & 1) << 11));
}
static inline void flags_cf(Ctx *c, int cf)
{
    flags_set(c, (flags_get(c) & ~0x1u) | (uint32_t)(cf & 1));
}
/* a string instruction's step: down when DF is set */
#define DF_STEP(n) ((c->efl_sys & 0x400u) ? (uint32_t)-(int32_t)(n) : (uint32_t)(n))


#define FLAGS(kind, size, a, b, r) \
    do { c->fl_kind = (kind); c->fl_size = (size); c->fl_a = (a); c->fl_b = (b); c->fl_r = (r); } while (0)
/* inc and dec leave CF as it was */
#define FLAGS_KEEPCF(kind, size, a, b, r) \
    do { c->fl_cf = (uint8_t)flag_cf(c); FLAGS(kind, size, a, b, r); } while (0)

#define SHIFT_SHL(a, n, size) ((uint32_t)(a) << (n))
#define SHIFT_SHR(a, n, size) (((uint32_t)(a) & sz_mask(size)) >> (n))
#define SHIFT_SAR(a, n, size) ((uint32_t)((int32_t)(a) >> (n)))
/* CF: the last bit shifted out; OF: only defined for a 1-bit shift */
#define FLAGS_SHIFT(size, a, n, r, which) \
    do { \
        uint32_t bits_ = (size) * 8; \
        c->fl_cf = (uint8_t)((which) == 0 ? (((uint32_t)(a) >> (bits_ - (n))) & 1) \
                                         : (((uint32_t)(a) >> ((n) - 1)) & 1)); \
        c->fl_of = (uint8_t)((which) == 0 ? ((((r) >> (bits_ - 1)) ^ c->fl_cf) & 1) \
                                         : (which) == 1 ? (((uint32_t)(a) >> (bits_ - 1)) & 1) : 0); \
        FLAGS(F_SHIFT, size, a, n, r); \
    } while (0)
#define FLAGS_MUL(p) \
    do { c->fl_cf = c->fl_of = (uint8_t)((p) != (int64_t)(int32_t)(p)); \
         FLAGS(F_MUL, 4, 0, 0, (uint32_t)(p)); } while (0)

/* adc, sbb: the carry in counts, CF and OF worked out at once */
#define FLAGS_CARRY(kind, size, a, b, cf, r) \
    do { \
        uint32_t m_ = sz_mask(size), s_ = sz_sign(size); \
        if ((kind) == F_ADD) { \
            c->fl_cf = (uint8_t)((uint64_t)((a) & m_) + ((b) & m_) + (cf) > m_); \
            c->fl_of = (uint8_t)((((a) ^ (r)) & ((b) ^ (r)) & s_) != 0); \
        } else { \
            c->fl_cf = (uint8_t)((uint64_t)((a) & m_) < (uint64_t)((b) & m_) + (cf)); \
            c->fl_of = (uint8_t)((((a) ^ (b)) & ((a) ^ (r)) & s_) != 0); \
        } \
        FLAGS(F_MUL, size, a, b, r); /* F_MUL: CF and OF as stored */ \
    } while (0)

/* ------------------------------------------------------------ x87
   MSVC 6 has no SSE: the floats of SpeedBusters.exe are x87 (184 functions). The
   stack is kept as doubles: the game's own precision is at most that (Direct3D sets
   the FPU to 24 bits for it). */
#include <math.h>
#define ST(i) c->fp[(c->ftop + (i)) & 7]
/* An arithmetic result (+ - * / sqrt) at the control word's precision: PC = 0 (24
   bits, what Direct3D leaves when it is not told FPU_PRESERVE) rounds it to a float's
   mantissa. Rounding the double result again to float is exact for these
   operations (53 >= 2 * 24 + 2). Loads, stores and the transcendentals are not
   affected by PC, as on the x87. Translated with full doubles, Hollywood's studio
   came out without walls and King Kong and the T-rex appeared at the wrong
   times (Sergi, a 120 Hz PC, 2026-11-30). */
static inline double fprec(const Ctx *c, double v)
{
    return ((c->fcw >> 8) & 3) == 0 ? (double)(float)v : v;
}
static inline void fpush(Ctx *c, double v) { c->ftop = (c->ftop - 1) & 7; c->fp[c->ftop] = v; c->ftag |= 1u << c->ftop; }
static inline double fpop(Ctx *c) { double v = c->fp[c->ftop]; c->ftag &= ~(1u << c->ftop); c->ftop = (c->ftop + 1) & 7; return v; }
static inline void ffree(Ctx *c, int i) { c->ftag &= ~(1u << ((c->ftop + i) & 7)); }
/* the values on the stack: from the top down, up to the first empty register */
static inline int fdepth(const Ctx *c) { int n = 0; while (n < 8 && (c->ftag >> ((c->ftop + n) & 7) & 1)) ++n; return n; }
static inline float f32(uint32_t bits) { float f; memcpy(&f, &bits, 4); return f; }
static inline uint32_t bits32(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
static inline double RDF64(uint32_t a) { double d; memcpy(&d, GUEST(a), 8); return d; }
static inline void WRF64(uint32_t a, double d) { memcpy(GUEST(a), &d, 8); }
static inline int64_t RD64(uint32_t a) { int64_t v; memcpy(&v, GUEST(a), 8); return v; }
static inline void WR64(uint32_t a, int64_t v) { memcpy(GUEST(a), &v, 8); }

/* to an integer as fist does: the control word's rounding; out of range gives the
   "integer indefinite" (the lowest value) */
static inline int64_t fround(const Ctx *c, double v)
{
    switch ((c->fcw >> 10) & 3) {
    case 1: v = floor(v); break;
    case 2: v = ceil(v); break;
    case 3: v = trunc(v); break;
    default: v = nearbyint(v); break;           /* the default: to nearest, ties to even */
    }
    return (int64_t)v;
}
static inline uint32_t fist32(const Ctx *c, double v)
{
    if (!(v >= -2147483648.5 && v < 2147483647.5)) return 0x80000000u;
    return (uint32_t)(int32_t)fround(c, v);
}
static inline uint32_t fist16(const Ctx *c, double v)
{
    if (!(v >= -32768.5 && v < 32767.5)) return 0x8000u;
    return (uint32_t)(uint16_t)(int16_t)fround(c, v);
}

/* 80-bit extended values in memory (fld/fstp tbyte), as doubles */
static inline double RDF80(uint32_t a)
{
    uint64_t mant; uint16_t se;
    memcpy(&mant, GUEST(a), 8); memcpy(&se, GUEST(a + 8), 2);
    int e = se & 0x7fff;
    double v;
    if (!e && !mant) v = 0.0;
    else if (e == 0x7fff) v = (mant << 1) ? NAN : INFINITY;
    else v = ldexp((double)mant, e - 16383 - 63);
    return (se >> 15) ? -v : v;
}
static inline void WRF80(uint32_t a, double v)
{
    uint64_t mant = 0; uint16_t se = 0;
    if (v != v) { se = 0x7fff; mant = 0xc000000000000000ull; }
    else {
        if (signbit(v)) { se = 0x8000; v = -v; }
        if (isinf(v)) { se |= 0x7fff; mant = 0x8000000000000000ull; }
        else if (v != 0.0) {
            int e;
            double m = frexp(v, &e);                    /* v = m * 2^e, m in [0.5, 1) */
            mant = (uint64_t)ldexp(m, 64);
            se |= (uint16_t)(e - 1 + 16383);
        }
    }
    memcpy(GUEST(a), &mant, 8); memcpy(GUEST(a + 8), &se, 2);
}

/* fcom: C3 equal, C0 below, C2 unordered (status bits 14, 8, 10) */
static inline void fcompare(Ctx *c, double a, double b)
{
    c->fsw &= ~0x4500u;
    if (a != a || b != b) c->fsw |= 0x4500u;
    else if (a < b) c->fsw |= 0x0100u;
    else if (a == b) c->fsw |= 0x4000u;
}
static inline uint32_t fstatus(const Ctx *c) { return (c->fsw & ~0x3800u) | ((c->ftop & 7) << 11); }

/* cpuid's features: without MMX (bit 23) in the 64-bit program, so that the game takes the ADPCM
   decoder that does not use it, APMP5BVR.dll, which is the one translated. Its test (0x4a03d0) is
   the only cpuid in the game */
#ifdef SPB_GUEST_BASE
#define CPUID_EDX(v) ((uint32_t)(v) & ~0x800000u)
#else
#define CPUID_EDX(v) ((uint32_t)(v))
#endif

typedef void (*RecompFn)(Ctx *c);

/* A call from translated code: a translated target runs as C (the return address
   pushed as the x86 would), any other runs as it is, natively, with the Ctx's
   registers and stack (oracle/recomp_rt.c; in the 64-bit program, the port's own) */
void rt_call(Ctx *c, uint32_t target, uint32_t ret);
/* A jump out of the function (a tail call through a pointer): the target returns
   straight to our caller */
void rt_jump(Ctx *c, uint32_t target);
/* A switch went to a case its table did not list: reported, never guessed */
void rt_bad_jump(Ctx *c, uint32_t target, uint32_t where);
/* prologue: how many bytes of the original's first instructions can be copied as
   they are (none relative), 0 if not: the oracle needs it to call the original */
/* pure: no calls and no writes outside its own frame, so the oracle can run the
   original and the translation on the same call and compare */
typedef struct { uint32_t addr; RecompFn fn; int prologue; int pure; } RecompEntry;
extern const RecompEntry g_recomp_table[];
/* the module's base the generated addresses assume (its preferred image base) */
extern const uint32_t g_recomp_base;
/* where it is instead: loaded at g_recomp_base + g_rb (oracle/recomp_rt.c) */
extern uint32_t g_rb;

#endif
