/* ddprobe.exe: what Windows' own DirectDraw and Direct3D say of themselves, as
 * RenderD3D5.dll asks them in its windowed mode: the card's capabilities, the
 * Direct3D device's, the surfaces' and textures' formats, the video memory and
 * the display modes. The host's answers (src/runtime/winapi_ddraw.cpp and
 * winapi_d3d.cpp) are compared with these; only what the game looks at matters.
 *
 *   set __COMPAT_LAYER=16BITCOLOR      (as the bridge runs the game, docs/render_abi.md)
 *   build\oracle\bin\ddprobe.exe
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

/* method i of a COM object with one to four arguments (a stdcall has a fixed number) */
typedef const void *A;
typedef long (__stdcall *M1)(void *, A);
typedef long (__stdcall *M2)(void *, A, A);
typedef long (__stdcall *M3)(void *, A, A, A);
typedef long (__stdcall *M4)(void *, A, A, A, A);
#define CALL1(o, i, a) ((M1)(*(void ***)(o))[i])(o, (A)(a))
#define CALL2(o, i, a, b) ((M2)(*(void ***)(o))[i])(o, (A)(a), (A)(b))
#define CALL3(o, i, a, b, c) ((M3)(*(void ***)(o))[i])(o, (A)(a), (A)(b), (A)(c))
#define CALL4(o, i, a, b, c, d) ((M4)(*(void ***)(o))[i])(o, (A)(a), (A)(b), (A)(c), (A)(d))

static const GUID IID_DD2 = { 0xB3A6F3E0, 0x2B43, 0x11CF, { 0xA2, 0xDE, 0x00, 0xAA, 0x00, 0xB9, 0x33, 0x56 } };
static const GUID IID_D3D2 = { 0x6aae1ec1, 0x662a, 0x11d0, { 0x88, 0x9d, 0x00, 0xaa, 0x00, 0xbb, 0xb7, 0x6a } };
static const GUID IID_HAL = { 0x84e63de0, 0x46aa, 0x11cf, { 0x81, 0x6f, 0x00, 0x00, 0xc0, 0x20, 0x15, 0x6e } };

static void words(const char *what, const void *p, int bytes)
{
    printf("%s:", what);
    for (int i = 0; i < bytes / 4; ++i) {
        if (i % 8 == 0) printf("\n  +%03x ", i * 4);
        printf(" %08lx", ((const DWORD *)p)[i]);
    }
    printf("\n");
}

static long __stdcall on_device(GUID *id, char *desc, char *name, DWORD *hw, DWORD *hel, void *ctx)
{
    printf("device %08lx %s / %s\n", id->Data1, name, desc);
    words("  hardware's", hw, hw[0] ? (int)hw[0] : 252);
    words("  emulation's", hel, hel[0] ? (int)hel[0] : 252);
    return 1;
}

static void format(const DWORD *pf)
{
    printf("flags %lx fourcc %lx bits %lu masks %lx %lx %lx %lx\n", pf[1], pf[2], pf[3], pf[4], pf[5], pf[6], pf[7]);
}

static long __stdcall on_texture(DWORD *desc, void *ctx)
{
    printf("texture format: desc flags %lx, ", desc[1]);
    format(desc + 0x48 / 4);
    return 1;
}

static long __stdcall on_mode(DWORD *desc, void *ctx)
{
    printf("mode %lux%lu pitch %lu, ", desc[3], desc[2], desc[4]);
    format(desc + 0x48 / 4);
    return 1;
}

static int bad(const char *what, long r) { if (r) printf("%s: %08lx\n", what, r); return r != 0; }

int main(void)
{
    void *dd = NULL, *dd2 = NULL, *d3d = NULL, *front = NULL, *back = NULL, *z = NULL, *dev = NULL;
    HMODULE lib = LoadLibraryA("ddraw.dll");
    long (__stdcall *create)(GUID *, void **, void *) = (void *)GetProcAddress(lib, "DirectDrawCreate");
    HWND w = CreateWindowA("STATIC", "ddprobe", WS_POPUP, 0, 0, 640, 480, NULL, NULL, NULL, NULL);
    if (bad("DirectDrawCreate", create(NULL, &dd, NULL)) || bad("DD2", CALL2(dd, 0, &IID_DD2, &dd2))) return 1;
    static DWORD hw[380 / 4], hel[380 / 4];
    hw[0] = hel[0] = 380;
    bad("GetCaps", CALL2(dd2, 11, hw, hel));
    words("DDCAPS, hardware", hw, 380);
    words("DDCAPS, emulation", hel, 380);
    bad("SetCooperativeLevel", CALL2(dd2, 20, w, 8));
    bad("EnumDisplayModes", CALL4(dd2, 8, 0, NULL, NULL, on_mode));
    for (int i = 0; i < 4; ++i) {
        static const DWORD caps[4] = { 0x1000, 0x4000 /* VIDEOMEMORY */, 0x10000000 | 0x4000, 0x20000000 };
        DWORD c = caps[i], total = 0, freed = 0;
        long r = CALL3(dd2, 23, &c, &total, &freed);
        printf("video memory, caps %08lx: %08lx, total %lu free %lu\n", c, r, total, freed);
    }
    DWORD sd[0x6c / 4] = { 0x6c, 1 };                         /* the primary surface */
    sd[0x68 / 4] = 0x200;
    if (bad("primary", CALL3(dd2, 6, sd, &front, NULL))) return 1;
    DWORD got[0x6c / 4] = { 0x6c };
    bad("GetSurfaceDesc", CALL1(front, 22, got));
    words("primary's description", got, 0x6c);
    memset(sd, 0, sizeof sd);                                 /* the back buffer: 0x10007ad0 */
    sd[0] = 0x6c; sd[1] = 7; sd[2] = 480; sd[3] = 640;
    sd[0x68 / 4] = 0x2040;                                    /* OFFSCREENPLAIN | 3DDEVICE */
    if (bad("back", CALL3(dd2, 6, sd, &back, NULL))) return 1;
    memset(got, 0, sizeof got);
    got[0] = 0x6c;
    bad("GetSurfaceDesc", CALL1(back, 22, got));
    words("back buffer's description", got, 0x6c);
    sd[1] = 0x47; sd[6] = 16;
    sd[0x68 / 4] = 0x20000 | 0x4000;
    if (!bad("z", CALL3(dd2, 6, sd, &z, NULL))) {
        memset(got, 0, sizeof got);
        got[0] = 0x6c;
        bad("GetSurfaceDesc", CALL1(z, 22, got));
        words("z buffer's description", got, 0x6c);
        bad("AddAttachedSurface", CALL1(back, 3, z));
    }
    if (bad("D3D2", CALL2(dd2, 0, &IID_D3D2, &d3d))) return 1;
    bad("EnumDevices", CALL2(d3d, 3, on_device, NULL));
    if (bad("CreateDevice", CALL3(d3d, 8, &IID_HAL, back, &dev))) return 1;
    static DWORD a[252 / 4], b[252 / 4];
    a[0] = b[0] = 252;
    bad("device GetCaps", CALL2(dev, 3, a, b));
    words("the HAL device's capabilities", a, 252);
    words("emulated", b, 252);
    bad("EnumTextureFormats", CALL2(dev, 9, on_texture, NULL));
    static const DWORD rs[] = { 1, 2, 3, 4, 5, 7, 8, 9, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29,
                                30, 33, 34, 35, 36, 37, 38, 39, 40, 41, 44, 45, 46, 47 };
    printf("render states at the start:");
    for (int i = 0; i < (int)(sizeof rs / 4); ++i) {
        DWORD v = 0xdeadbeef;
        if (CALL2(dev, 22, rs[i], &v) == 0) printf(" %lu=%lx", rs[i], v);
    }
    printf("\n");
    return 0;
}
