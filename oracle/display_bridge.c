/* display_bridge.c: the original renderer draws, we show it in a proper window.
 *
 * With SPB_RENDER_BRIDGE=1 the proxy turns RenderD3D5.dll's own windowed mode on
 * (spbhook gives it WINDOWED=1, docs/render_abi.md) and takes over the last step of
 * every frame: in windowed mode the original copies its back buffer to the screen
 * with the primary surface's Blt (RenderD3D5.dll 0x100108c0). We replace that Blt
 * in the surface's method table: the back buffer is read, and vk_present.c draws it
 * scaled into the game's window, made a normal resizable one. So the whole game
 * works, drawn by the original, while our own renderer takes over piece by piece.
 *
 * GOG build only (tools/game.py checks the hashes): the two surface pointers are
 * the original's globals D3D_gpBackBuffer (RVA 0xac62c) and D3D_gpFrontBuffer
 * (RVA 0xac630), named by its own error strings.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

#include "display_bridge.h"
#include "tl_capture.h"
#include "vk_present.h"

#define RVA_BACK_BUFFER  0xac62c
#define RVA_FRONT_BUFFER 0xac630

typedef long (__stdcall *PFN_BLT)(void *self, RECT *dst, void *src, RECT *src_rect, DWORD flags, void *fx);
typedef long (__stdcall *PFN_LOCK)(void *self, RECT *r, BYTE *desc, DWORD flags, HANDLE ev);
typedef long (__stdcall *PFN_UNLOCK)(void *self, void *bits);

static BridgeLogFn LOG;
static BYTE *g_orig;               /* RenderD3D5.dll's base */
static HWND g_hwnd;
static int g_on, g_ready;
static PFN_BLT g_real_blt;
static void **g_vtable;
static unsigned *g_pixels;
static int g_pixels_size;
static long g_frames;
static void **g_d3d_vtable;        /* the Direct3D device's methods, once counted */

static void *front(void) { return *(void **)(g_orig + RVA_FRONT_BUFFER); }
static void *back(void) { return *(void **)(g_orig + RVA_BACK_BUFFER); }

/* SPB_FRAME_DUMP=<file>: every 30th frame as the game drew it (two ints, width and
   height, then 0x00RRGGBB pixels), for the test harness to see the screen without
   a screenshot of the desktop. Written aside and renamed, so it is never half read. */
static void dump_frame(int w, int h, long n)
{
    static char path[MAX_PATH * 2];
    static int checked;
    if (!checked) { checked = 1; if (!GetEnvironmentVariableA("SPB_FRAME_DUMP", path, sizeof path)) path[0] = 0; }
    if (!path[0] || !g_pixels || n % 30) return;
    char tmp[MAX_PATH * 2 + 8];
    _snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    fwrite(&w, 4, 1, f);
    fwrite(&h, 4, 1, f);
    fwrite(g_pixels, 4, (size_t)w * h, f);
    fclose(f);
    MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING);
}

/* The back buffer, read into g_pixels as 0x00RRGGBB. 0 when it cannot be locked. */
static int read_back_buffer(void *bb, int *pw, int *ph, int *pbpp)
{
    BYTE desc[0x6c] = { 0 };                     /* DDSURFACEDESC */
    *(DWORD *)desc = sizeof desc;
    void **vt = *(void ***)bb;
    if (((PFN_LOCK)vt[25])(bb, NULL, desc, 1 /* DDLOCK_WAIT */, NULL) != 0) return 0;
    int h = *(int *)(desc + 0x08), w = *(int *)(desc + 0x0c), pitch = *(int *)(desc + 0x10);
    const BYTE *bits = *(const BYTE **)(desc + 0x24);
    int bpp = *(int *)(desc + 0x54);
    DWORD gmask = *(DWORD *)(desc + 0x5c);
    if (w * h > g_pixels_size) {
        free(g_pixels);
        g_pixels = (unsigned *)malloc((size_t)w * h * 4);
        g_pixels_size = g_pixels ? w * h : 0;
    }
    if (g_pixels) {
        for (int y = 0; y < h; ++y) {
            const BYTE *row = bits + (size_t)y * pitch;
            unsigned *out = g_pixels + (size_t)y * w;
            if (bpp == 32) {
                for (int x = 0; x < w; ++x) out[x] = ((const unsigned *)row)[x] & 0xffffff;
            } else if (gmask == 0x7e0) {           /* RGB565 */
                for (int x = 0; x < w; ++x) {
                    unsigned p = ((const unsigned short *)row)[x];
                    unsigned r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
                    out[x] = ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
                }
            } else {                               /* RGB555 */
                for (int x = 0; x < w; ++x) {
                    unsigned p = ((const unsigned short *)row)[x];
                    unsigned r = (p >> 10) & 31, g = (p >> 5) & 31, b = p & 31;
                    out[x] = ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
                }
            }
        }
    }
    ((PFN_UNLOCK)vt[32])(bb, (void *)bits);
    *pw = w; *ph = h; *pbpp = bpp;
    return g_pixels != NULL;
}

/* The back buffer shown as it is (the menus' 2D pages, or everything without SPB_OWN3D) */
static void show_back_buffer(void *bb)
{
    int w, h, bpp;
    if (!read_back_buffer(bb, &w, &h, &bpp)) return;
    dump_frame(w, h, g_frames);
    if (++g_frames == 1) LOG("bridge: first frame %dx%d, %d bits", w, h, bpp);
    vkp_present(g_pixels, w, h, w);
}

/* F9 (with the game's window in front): a snapshot in out/snaps/ to look at or send,
   as F9 is in the Nico arcade ports. <time>_game.bmp is the frame as the original
   drew it; with our own 3D, <time>_frame.bin also keeps that frame's polygons,
   textures' slots and states (tl_frame.h's TLFrame: counts, then the arrays). */
static void snapshot(void *bb, const TLFrame *f)
{
    char dir[MAX_PATH], path[MAX_PATH * 2], stamp[32];
    HMODULE self = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&snapshot, &self);
    GetModuleFileNameA(self, dir, MAX_PATH);
    char *slash = strrchr(dir, '\\');
    if (slash) *slash = 0;
    _snprintf(path, sizeof path, "%s\\..\\..\\..\\out\\snaps", dir);
    CreateDirectoryA(path, NULL);
    SYSTEMTIME t;
    GetLocalTime(&t);
    _snprintf(stamp, sizeof stamp, "%04d%02d%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    int w, h, bpp;
    if (read_back_buffer(bb, &w, &h, &bpp)) {
        char file[MAX_PATH * 3];
        _snprintf(file, sizeof file, "%s\\%s_game.bmp", path, stamp);
        FILE *o = fopen(file, "wb");
        if (o) {
            BITMAPFILEHEADER fh = { 0 };
            BITMAPINFOHEADER ih = { 0 };
            fh.bfType = 0x4d42;
            fh.bfOffBits = sizeof fh + sizeof ih;
            fh.bfSize = fh.bfOffBits + (DWORD)w * h * 4;
            ih.biSize = sizeof ih;
            ih.biWidth = w;
            ih.biHeight = -h;                       /* top-down */
            ih.biPlanes = 1;
            ih.biBitCount = 32;
            fwrite(&fh, sizeof fh, 1, o);
            fwrite(&ih, sizeof ih, 1, o);
            fwrite(g_pixels, 4, (size_t)w * h, o);
            fclose(o);
            LOG("snapshot: %s", file);
        }
    }
    if (f) {
        char file[MAX_PATH * 3];
        _snprintf(file, sizeof file, "%s\\%s_ours.bmp", path, stamp);
        vkp_snapshot_next(file);                    /* the picture we draw, at the window's size */
        _snprintf(file, sizeof file, "%s\\%s_frame.bin", path, stamp);
        FILE *o = fopen(file, "wb");
        if (o) {
            int counts[3] = { f->nverts, f->nidx, f->nbatches };
            fwrite(counts, sizeof counts, 1, o);
            fwrite(f->verts, sizeof(TLVert), f->nverts, o);
            fwrite(f->idx, 4, f->nidx, o);
            fwrite(f->batches, sizeof(TLBatch), f->nbatches, o);
            fclose(o);
            LOG("snapshot: %s (%d vertices, %d batches)", file, f->nverts, f->nbatches);
        }
    }
}

static int f9_pressed(void)
{
    static int was;
    /* any window of the game's process in front counts (the window itself was not, at
       times, while it was plainly the one being played: 2026-11-29) */
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    int down = (GetAsyncKeyState(VK_F9) & 0x8000) != 0 && pid == GetCurrentProcessId();
    int edge = down && !was;
    was = down;
    return edge;
}

/* SPB_OWN3D=1: frames with 3D are drawn by us from the polygons tl_capture.c kept,
   at the window's resolution; frames without (the menus' 2D pages) as before */
static int own3d(void)
{
    static int v = -1;
    if (v < 0) v = GetEnvironmentVariableA("SPB_OWN3D", NULL, 0) > 0;
    return v;
}

static long g_own_frames;

/* The 2D page of this frame (the selection screen's panels, the menus): drawn first,
   our 3D over it, as the original does in its back buffer. 640x480 0x00RRGGBB. */
static unsigned g_bg[640 * 480];
static int g_bg_valid;

void bridge_page(const DWORD *args)
{
    const unsigned short *page = (const unsigned short *)(UINT_PTR)args[0];
    int x0 = (int)args[1], y0 = (int)args[2], w = (int)args[3], h = (int)args[4];
    DWORD flags = args[5];
    int flip = args[6] != 0;
    if (!page || !own3d()) return;                       /* (args[0] 0: the screen is left as it is) */
    if (flags & 0x80000000) h /= 2;                      /* every other line (interlaced video) */
    __try {
        for (int y = 0; y < h; ++y) {
            int dy = y0 + y;
            if (dy < 0 || dy >= 480) continue;
            const unsigned short *row = page + (size_t)(flip ? h - 1 - y : y) * w;
            for (int x = 0; x < w; ++x) {
                int dx = x0 + x;
                if (dx < 0 || dx >= 640) continue;
                unsigned p = row[x], r, g, b;
                if (flags & 1) { r = (p >> 11) & 31; g = (p >> 5) & 63; g = g << 2 | g >> 4; }   /* RGB565 */
                else { r = (p >> 10) & 31; g = (p >> 5) & 31; g = g << 3 | g >> 2; }          /* RGB555 */
                b = p & 31;
                g_bg[dy * 640 + dx] = (r << 3 | r >> 2) << 16 | g << 8 | (b << 3 | b >> 2);
            }
        }
        g_bg_valid = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
}

/* A health line for test runs (tools/recomp_bisect.py --flat): how many of the frame's
   triangles have all three corners on one screen row. A few are normal; nearly all
   means the game's 3D came out squashed flat (the recompiled build's selection
   screen, 2026-11-30: every vertex at the viewport's centre row). */
static void flat_check(const TLFrame *f)
{
    int tris = 0, flat = 0;
    for (int i = 0; i + 2 < f->nidx; i += 3) {
        float a = f->verts[f->idx[i]].y, b = f->verts[f->idx[i + 1]].y, c = f->verts[f->idx[i + 2]].y;
        ++tris;
        if (a == b && b == c) ++flat;
    }
    LOG("tl check: frame %ld, %d triangles, %d flat", g_own_frames, tris, flat);
}

/* Every surface of that class calls this: only the original's present goes to us */
static long __stdcall my_blt(void *self, RECT *dst, void *src, RECT *src_rect, DWORD flags, void *fx)
{
    if (g_ready && self == front() && src && src == back()) {
        const TLFrame *f = own3d() ? tl_frame_take() : NULL;
        if (f9_pressed()) snapshot(src, f);
        if (f) {
            BYTE desc[0x6c] = { 0 };               /* the game's frame size */
            *(DWORD *)desc = sizeof desc;
            ((long (__stdcall *)(void *, BYTE *))(*(void ***)src)[22])(src, desc);
            int h = *(int *)(desc + 0x08), w = *(int *)(desc + 0x0c);
            if (++g_own_frames == 1)
                LOG("bridge: first frame of our own 3D, %d polygons' worth of indices, %d batches, %dx%d",
                    f->nidx, f->nbatches, w, h);
            if (g_own_frames % 120 == 0) flat_check(f);
            /* the harness sees our 3D frames too: the back buffer the original drew
               (the autopilot stopped at the menu's last frame and never saw the
               selection screen or a race, 2026-11-30) */
            if (g_own_frames % 30 == 0 && GetEnvironmentVariableA("SPB_FRAME_DUMP", NULL, 0) > 0) {
                int dw, dh, dbpp;
                if (read_back_buffer(src, &dw, &dh, &dbpp)) dump_frame(dw, dh, 0);
            }
            vkp_present_tl(f, w > 0 ? w : 640, h > 0 ? h : 480, g_bg_valid ? g_bg : NULL);
        } else {
            show_back_buffer(src);
        }
        tl_frame_reset();
        g_bg_valid = 0;
        return 0;                                  /* DD_OK: nothing goes to the desktop */
    }
    return g_real_blt(self, dst, src, src_rect, flags, fx);
}

static void hook_blt(void)
{
    void *fb = front();
    if (!fb) return;
    void **vt = *(void ***)fb;
    if (vt[5] == (void *)my_blt) return;
    DWORD old;
    if (!VirtualProtect(&vt[5], sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) return;
    if (vt != g_vtable || !g_real_blt) g_real_blt = (PFN_BLT)vt[5];
    vt[5] = (void *)my_blt;
    VirtualProtect(&vt[5], sizeof(void *), old, &old);
    g_vtable = vt;
    LOG("bridge: primary surface %p, Blt hooked", fb);
}

/* The game hides the cursor for its whole thread (ShowCursor(FALSE)) and draws its
   own pointer inside the picture, so over the title bar and the borders there was
   no cursor at all. Our window procedure shows it there and gives the game back
   its hidden cursor over the picture. ShowCursor keeps a count per thread, and the
   window's messages arrive on the game's thread, so the counts add up. */
static WNDPROC g_game_proc;
static int g_shown;                  /* our ShowCursor(TRUE) calls not yet undone */

/* SPB_KEEP_ACTIVE: the game stops (it waits in GetMessage, SpeedBusters.exe+0x48334c)
   whenever its window is not in front. For test runs on a PC someone is using, it is
   told it never lost the focus. */
static int g_keep_active;

static LRESULT CALLBACK bridge_wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (g_keep_active) {
        if (m == WM_ACTIVATEAPP && !w) w = TRUE;
        if (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) w = WA_ACTIVE;
        if (m == WM_KILLFOCUS) return 0;
    }
    if (m == WM_SETCURSOR) {
        if (LOWORD(l) != HTCLIENT) {
            if (!g_shown) {                        /* entering the frame: show it once */
                int c;
                do { c = ShowCursor(TRUE); g_shown++; } while (c < 0);
            }
            return DefWindowProcA(h, m, w, l);     /* the arrow, the resize arrows */
        }
        for (; g_shown > 0; g_shown--) ShowCursor(FALSE);   /* back over the picture */
    }
    return CallWindowProcA(g_game_proc, h, m, w, l);
}

/* A normal window: title bar, borders, resizable, centred, about twice the
   game's size unless SPB_WINDOW=WxH says otherwise. */
static void make_window_normal(int game_w, int game_h)
{
    int cw = game_w * 2, ch = game_h * 2;
    char env[32];
    if (GetEnvironmentVariableA("SPB_WINDOW", env, sizeof env)) {
        int w = 0, h = 0;
        if (sscanf(env, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) { cw = w; ch = h; }
    }
    RECT work;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
    int ww = work.right - work.left, wh = work.bottom - work.top;
    while ((cw > ww * 9 / 10 || ch > wh * 9 / 10) && cw > game_w) { cw = cw * 3 / 4; ch = ch * 3 / 4; }
    DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    SetWindowLongA(g_hwnd, GWL_STYLE, (LONG)style);
    SetWindowLongA(g_hwnd, GWL_EXSTYLE, WS_EX_APPWINDOW);
    RECT r = { 0, 0, cw, ch };
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_APPWINDOW);
    int fw = r.right - r.left, fh = r.bottom - r.top;
    SetWindowPos(g_hwnd, HWND_NOTOPMOST, work.left + (ww - fw) / 2, work.top + (wh - fh) / 2, fw, fh,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    g_keep_active = GetEnvironmentVariableA("SPB_KEEP_ACTIVE", NULL, 0) > 0;
    if (!g_game_proc)
        g_game_proc = (WNDPROC)SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC, (LONG_PTR)bridge_wndproc);
    if (g_keep_active) {
        PostMessageA(g_hwnd, WM_ACTIVATEAPP, TRUE, 0);
        PostMessageA(g_hwnd, WM_ACTIVATE, WA_ACTIVE, 0);
        PostMessageA(g_hwnd, WM_SETFOCUS, 0, 0);
    }
    LOG("bridge: window %dx%d (client)", cw, ch);
}

/* ------------------------------------------------ what reaches Direct3D
 * Step one of our own 3D: see which IDirect3DDevice2 methods the original uses
 * to draw (D3D_gpD3DDevice, RVA 0xac644; BeginScene is its +0x28 and
 * SetRenderState its +0x5c in Affichage3D, which is IDirect3DDevice2's layout).
 * Every method of the device is counted per second (SPB_D3D_STATS=1). */
#define RVA_D3D_DEVICE 0xac644
#define D3D_METHODS 33
static const char *const d3d_names[D3D_METHODS] = {
    "QueryInterface", "AddRef", "Release", "GetCaps", "SwapTextureHandles", "GetStats",
    "AddViewport", "DeleteViewport", "NextViewport", "EnumTextureFormats", "BeginScene",
    "EndScene", "GetDirect3D", "SetCurrentViewport", "GetCurrentViewport", "SetRenderTarget",
    "GetRenderTarget", "Begin", "BeginIndexed", "Vertex", "Index", "End", "GetRenderState",
    "SetRenderState", "GetLightState", "SetLightState", "SetTransform", "GetTransform",
    "MultiplyTransform", "DrawPrimitive", "DrawIndexedPrimitive", "SetClipStatus", "GetClipStatus" };
static void *g_d3d_real[D3D_METHODS];
static long g_d3d_count[D3D_METHODS];
static DWORD g_d3d_last;
static DWORD g_prim_types[8];          /* DrawPrimitive's D3DPRIMITIVETYPE */
static DWORD g_vertex_types[4];        /* D3DVERTEXTYPE: 1 vertex, 2 lvertex, 3 tlvertex */

void __stdcall d3d_count(int i, DWORD *args)
{
    g_d3d_count[i]++;
    if ((i == 29 || i == 30) && args[1] < 8) g_prim_types[args[1]]++;
    if ((i == 29 || i == 30) && args[2] < 4) g_vertex_types[args[2]]++;
    DWORD now = GetTickCount();
    if (now - g_d3d_last >= 1000) {
        char line[1024];
        int len = 0;
        for (int k = 0; k < D3D_METHODS; ++k)
            if (g_d3d_count[k] && len < (int)sizeof line - 48) {
                len += _snprintf(line + len, sizeof line - len, " %s=%ld", d3d_names[k], g_d3d_count[k]);
                g_d3d_count[k] = 0;
            }
        LOG("d3d per second:%s", line);
        LOG("d3d primitive types 1..6: %lu %lu %lu %lu %lu %lu, vertex types 1..3: %lu %lu %lu",
            g_prim_types[1], g_prim_types[2], g_prim_types[3], g_prim_types[4], g_prim_types[5],
            g_prim_types[6], g_vertex_types[1], g_vertex_types[2], g_vertex_types[3]);
        g_d3d_last = now;
    }
}

/* one stub per method: count, then jump to the real one with everything as it was
   (args: [esp+4] is "this", the method's own arguments follow) */
#define D3DSTUB(i)                                                         \
    static __declspec(naked) void d3d_stub_##i(void) {                     \
        __asm pushad                                                       \
        __asm lea eax, [esp + 36]                                          \
        __asm push eax                                                     \
        __asm push i                                                       \
        __asm call d3d_count                                               \
        __asm popad                                                        \
        __asm jmp dword ptr g_d3d_real[4 * i]                              \
    }
D3DSTUB(0) D3DSTUB(1) D3DSTUB(2) D3DSTUB(3) D3DSTUB(4) D3DSTUB(5) D3DSTUB(6) D3DSTUB(7)
D3DSTUB(8) D3DSTUB(9) D3DSTUB(10) D3DSTUB(11) D3DSTUB(12) D3DSTUB(13) D3DSTUB(14) D3DSTUB(15)
D3DSTUB(16) D3DSTUB(17) D3DSTUB(18) D3DSTUB(19) D3DSTUB(20) D3DSTUB(21) D3DSTUB(22) D3DSTUB(23)
D3DSTUB(24) D3DSTUB(25) D3DSTUB(26) D3DSTUB(27) D3DSTUB(28) D3DSTUB(29) D3DSTUB(30) D3DSTUB(31)
D3DSTUB(32)
static void (*const d3d_stubs[D3D_METHODS])(void) = {
    d3d_stub_0, d3d_stub_1, d3d_stub_2, d3d_stub_3, d3d_stub_4, d3d_stub_5, d3d_stub_6,
    d3d_stub_7, d3d_stub_8, d3d_stub_9, d3d_stub_10, d3d_stub_11, d3d_stub_12, d3d_stub_13,
    d3d_stub_14, d3d_stub_15, d3d_stub_16, d3d_stub_17, d3d_stub_18, d3d_stub_19, d3d_stub_20,
    d3d_stub_21, d3d_stub_22, d3d_stub_23, d3d_stub_24, d3d_stub_25, d3d_stub_26, d3d_stub_27,
    d3d_stub_28, d3d_stub_29, d3d_stub_30, d3d_stub_31, d3d_stub_32 };

static void hook_d3d_stats(void)
{
    void *dev = *(void **)(g_orig + RVA_D3D_DEVICE);
    if (!dev) return;
    void **vt = *(void ***)dev;
    if (vt == g_d3d_vtable) return;
    DWORD old;
    if (!VirtualProtect(vt, D3D_METHODS * sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) return;
    char range[32] = "3-32";                          /* IUnknown's three left alone */
    int lo = 3, hi = D3D_METHODS - 1;
    if (GetEnvironmentVariableA("SPB_D3D_STATS", range, sizeof range)) sscanf(range, "%d-%d", &lo, &hi);
    if (lo < 3) lo = 3;
    if (hi > D3D_METHODS - 1) hi = D3D_METHODS - 1;
    LOG("bridge: counting device methods %d..%d", lo, hi);
    for (int k = lo; k <= hi; ++k) {
        if (vt[k] != (void *)d3d_stubs[k]) g_d3d_real[k] = vt[k];
        vt[k] = (void *)d3d_stubs[k];
    }
    VirtualProtect(vt, D3D_METHODS * sizeof(void *), old, &old);
    g_d3d_vtable = vt;
    LOG("bridge: Direct3D device %p counted", dev);
}

int bridge_enabled(void)
{
    static int checked;
    if (!checked) { checked = 1; g_on = GetEnvironmentVariableA("SPB_RENDER_BRIDGE", NULL, 0) > 0; }
    return g_on;
}

void bridge_after_init(HMODULE original, HWND game_window, int w, int h, BridgeLogFn log)
{
    if (!bridge_enabled()) return;
    LOG = log;
    g_orig = (BYTE *)original;
    g_hwnd = game_window;
    if (!IsWindow(g_hwnd)) { LOG("bridge: %p is not a window", g_hwnd); return; }
    if (!front()) { LOG("bridge: the original has no primary surface (not in windowed mode?)"); return; }
    make_window_normal(w, h);
    if (!vkp_init(g_hwnd, log)) return;
    hook_blt();
    g_ready = 1;
}

void bridge_tick(void)
{
    static int stats = -1;
    if (stats < 0) stats = GetEnvironmentVariableA("SPB_D3D_STATS", NULL, 0) > 0;
    if (g_ready) hook_blt();        /* the original recreates its surfaces on a mode change */
    if (g_ready && own3d()) tl_capture_hook(g_orig, front(), LOG);
    if (g_ready && stats) hook_d3d_stats();
}

void bridge_shutdown(void)
{
    if (!g_ready) return;
    g_ready = 0;
    vkp_shutdown();
}
