/* tl_capture.c: see tl_capture.h.
 *
 * Hooks (method-table entries, like the bridge's Blt):
 *   IDirect3DDevice2  SetRenderState (#23)       the current state
 *                     DrawPrimitive (#29),
 *                     DrawIndexedPrimitive (#30)  the polygons, still passed on
 *   IDirectDrawSurface QueryInterface (#0)       to meet each IDirect3DTexture2
 *   IDirect3DTexture2  GetHandle (#3)            handle -> texture -> surface
 *                     Load (#5)                  that texture's pixels changed
 * The device is the original's D3D_gpD3DDevice (RVA 0xac644, GOG build).
 */
#include "tl_capture.h"
#include "vk_present.h"

#include <stdlib.h>
#include <string.h>

#define RVA_D3D_DEVICE 0xac644

static TLLogFn LOG;
static BYTE *g_base;

/* ------------------------------------------------------------- textures */
typedef struct {
    void *tex;                 /* IDirect3DTexture2 */
    void *surface;             /* its IDirectDrawSurface */
    DWORD handle;
    int slot;                  /* vk_present's, 0 = not uploaded yet */
    int dirty, has_alpha;
} TexEntry;

#define MAX_TEX 4096
static TexEntry g_tex[MAX_TEX];
static int g_ntex, g_next_slot = 1;

static TexEntry *tex_by_iface(void *tex)
{
    for (int i = 0; i < g_ntex; ++i) if (g_tex[i].tex == tex) return &g_tex[i];
    return NULL;
}

static TexEntry *tex_by_handle(DWORD h)
{
    for (int i = g_ntex - 1; i >= 0; --i) if (g_tex[i].handle == h) return &g_tex[i];
    return NULL;
}

typedef long (__stdcall *PFN_LOCK)(void *, RECT *, BYTE *, DWORD, HANDLE);
typedef long (__stdcall *PFN_UNLOCK)(void *, void *);
typedef long (__stdcall *PFN_GETPAL)(void *, void **);
typedef long (__stdcall *PFN_GETCK)(void *, DWORD, DWORD *);
typedef long (__stdcall *PFN_PALENTRIES)(void *, DWORD, DWORD, DWORD, BYTE *);
typedef unsigned long (__stdcall *PFN_RELEASE)(void *);

static int upload_unsafe(TexEntry *e);

/* A texture's surface can be gone by the time a polygon names it (the race's first
   frame read a freed one, 2026-11-29): the entry is dropped instead of crashing. */
static int upload(TexEntry *e)
{
    __try { return upload_unsafe(e); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        if (LOG) LOG("tl: texture %p's surface %p is gone", e->tex, e->surface);
        e->surface = NULL;
        e->handle = 0;
        return 0;
    }
}

/* the surface's pixels as 0xAARRGGBB, with the colour key made transparent */
static int upload_unsafe(TexEntry *e)
{
    if (!e->surface) return 0;
    void **vt = *(void ***)e->surface;
    BYTE desc[0x6c] = { 0 };
    *(DWORD *)desc = sizeof desc;
    if (((PFN_LOCK)vt[25])(e->surface, NULL, desc, 1 | 0x10 /* WAIT | READONLY */, NULL) != 0) return 0;
    int h = *(int *)(desc + 0x08), w = *(int *)(desc + 0x0c), pitch = *(int *)(desc + 0x10);
    const BYTE *bits = *(const BYTE **)(desc + 0x24);
    DWORD pfflags = *(DWORD *)(desc + 0x4c), bpp = *(DWORD *)(desc + 0x54);
    DWORD rm = *(DWORD *)(desc + 0x58), gm = *(DWORD *)(desc + 0x5c), bm = *(DWORD *)(desc + 0x60);
    DWORD am = (pfflags & 1) ? *(DWORD *)(desc + 0x64) : 0;
    DWORD key[2];
    int has_key = ((PFN_GETCK)vt[16])(e->surface, 8 /* DDCKEY_SRCBLT */, key) == 0;
    unsigned pal[256];
    int paletted = (pfflags & 0x20) != 0;              /* DDPF_PALETTEINDEXED8 */
    if (paletted) {
        void *p = NULL;
        memset(pal, 0, sizeof pal);
        if (((PFN_GETPAL)vt[20])(e->surface, &p) == 0 && p) {
            BYTE entries[256 * 4];
            if (((PFN_PALENTRIES)(*(void ***)p)[4])(p, 0, 0, 256, entries) == 0)
                for (int i = 0; i < 256; ++i)
                    pal[i] = 0xff000000u | entries[i * 4] << 16 | entries[i * 4 + 1] << 8 | entries[i * 4 + 2];
            ((PFN_RELEASE)(*(void ***)p)[2])(p);
        }
    }
    TLPixels px = { bits, w, h, pitch, (int)bpp, rm, gm, bm, am, pal, has_key, key[0], key[1] };
    unsigned *out = (unsigned *)malloc((size_t)w * h * 4);
    if (out) tl_pixels(&px, out);
    ((PFN_UNLOCK)vt[32])(e->surface, (void *)bits);
    if (!out) return 0;
    e->has_alpha = am != 0;
    if (!e->slot) e->slot = g_next_slot++;
    int ok = vkp_texture(e->slot, w, h, out);
    free(out);
    e->dirty = 0;
    return ok;
}

/* ------------------------------------------------------------- the hooks */
typedef long (__stdcall *PFN_SETRS)(void *, DWORD, DWORD);
typedef long (__stdcall *PFN_DIP)(void *, DWORD, DWORD, void *, DWORD, WORD *, DWORD, DWORD);
typedef long (__stdcall *PFN_QI)(void *, const GUID *, void **);
typedef long (__stdcall *PFN_GETHANDLE)(void *, void *, DWORD *);
typedef long (__stdcall *PFN_LOAD)(void *, void *);
/* The method each hooked entry replaced, per method table: two classes (system and
   video memory surfaces, say) may share our hook but not their original. */
typedef struct { void **vt; int slot; void *orig; } Saved;
static Saved g_saved[64];
static int g_nsaved;

static void *orig_of(void *self, int slot)
{
    void **vt = *(void ***)self;
    for (int i = 0; i < g_nsaved; ++i)
        if (g_saved[i].vt == vt && g_saved[i].slot == slot) return g_saved[i].orig;
    return NULL;
}

static long __stdcall my_setrs(void *self, DWORD type, DWORD value)
{
    tl_frame_state(type, value);
    return ((PFN_SETRS)orig_of(self, 23))(self, type, value);
}

/* One call's polygons into the frame, with the texture set now */
static void capture(DWORD ptype, DWORD vtype, void *verts, DWORD nv, const WORD *idx, DWORD ni)
{
    if (vtype != 3) return;                             /* D3DVT_TLVERTEX */
    TLTexture t = { 0 };
    DWORD handle = tl_frame_state_now(1);               /* TEXTUREHANDLE */
    TexEntry *e = handle ? tex_by_handle(handle) : NULL;
    if (e) {
        if (e->dirty || !e->slot) upload(e);
        t.slot = e->slot;
        t.has_alpha = e->has_alpha;
    }
    tl_frame_draw(ptype, (const TLVert *)verts, nv, idx, ni, &t);
}

static long __stdcall my_dip(void *self, DWORD ptype, DWORD vtype, void *verts, DWORD nv,
                             WORD *idx, DWORD ni, DWORD flags)
{
    capture(ptype, vtype, verts, nv, idx, ni);
    return ((PFN_DIP)orig_of(self, 30))(self, ptype, vtype, verts, nv, idx, ni, flags);
}

/* DrawPrimitive (#29): the same without indexes. RenderD3D5.dll draws some of its
   polygons as triangle fans this way (0x10002f96, 0x1000300d), which our own 3D
   left out: through Hollywood's studio gate the street was missing and other
   polygons came and went (Sergi's F9, 2026-11-30). */
typedef long (__stdcall *PFN_DP)(void *, DWORD, DWORD, void *, DWORD, DWORD);
static long __stdcall my_dp(void *self, DWORD ptype, DWORD vtype, void *verts, DWORD nv, DWORD flags)
{
    capture(ptype, vtype, verts, nv, NULL, nv);
    return ((PFN_DP)orig_of(self, 29))(self, ptype, vtype, verts, nv, flags);
}

typedef unsigned long (__stdcall *PFN_REL)(void *);

/* Release of a surface or a texture interface: at zero the object is gone, and so
   are the entries that name it */
static unsigned long __stdcall my_release(void *self)
{
    unsigned long n = ((PFN_REL)orig_of(self, 2))(self);
    /* only the surface's own count: each DirectDraw interface counts for itself, and
       the game lets go of the texture interface right after GetHandle while the
       surface lives on (the race came out untextured, 2026-11-29) */
    if (n == 0)
        for (int i = 0; i < g_ntex; ++i)
            if (g_tex[i].surface == self) {
                g_tex[i].surface = NULL;
                g_tex[i].tex = NULL;
                g_tex[i].handle = 0;
            }
    return n;
}

static const GUID IID_Surface = { 0x6c14db81, 0xa733, 0x11ce, { 0xa5, 0x21, 0x00, 0x20, 0xaf, 0x0b, 0xe5, 0x60 } };

static long __stdcall my_gethandle(void *self, void *device, DWORD *handle)
{
    long r = ((PFN_GETHANDLE)orig_of(self, 3))(self, device, handle);
    TexEntry *e = tex_by_iface(self);
    /* The race's textures come from surfaces of another interface than the one whose
       QueryInterface is hooked (the race came out untextured, 2026-11-29): a texture
       first seen here asks for its own surface. */
    if (r == 0 && !e && g_ntex < MAX_TEX) {
        void *surface = NULL;
        if (((PFN_QI)(*(void ***)self)[0])(self, &IID_Surface, &surface) == 0 && surface) {
            ((PFN_REL)(*(void ***)surface)[2])(surface);     /* the texture keeps it alive */
            e = &g_tex[g_ntex++];
            memset(e, 0, sizeof *e);
            e->tex = self;
            e->surface = surface;
        }
    }
    if (r == 0 && handle && e) {
        for (int i = 0; i < g_ntex; ++i)                /* a handle names one texture at a time */
            if (g_tex[i].handle == *handle) g_tex[i].handle = 0;
        e->handle = *handle;
        e->dirty = 1;
    }
    return r;
}

static long __stdcall my_load(void *self, void *src)
{
    long r = ((PFN_LOAD)orig_of(self, 5))(self, src);
    TexEntry *e = tex_by_iface(self);
    if (e) e->dirty = 1;
    return r;
}

static void patch(void **vt, int i, void *mine)
{
    DWORD old;
    if (vt[i] == mine || g_nsaved >= 64 ||
        !VirtualProtect(&vt[i], sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) return;
    g_saved[g_nsaved].vt = vt;
    g_saved[g_nsaved].slot = i;
    g_saved[g_nsaved].orig = vt[i];
    g_nsaved++;
    vt[i] = mine;
    VirtualProtect(&vt[i], sizeof(void *), old, &old);
    if (LOG) LOG("tl: hooked method %d of table %p", i, (void *)vt);
}

static const GUID IID_Texture2 = { 0x93281502, 0x8cf8, 0x11d0, { 0x89, 0xab, 0x00, 0xa0, 0xc9, 0x05, 0x41, 0x29 } };

static long __stdcall my_surface_qi(void *self, const GUID *iid, void **out)
{
    long r = ((PFN_QI)orig_of(self, 0))(self, iid, out);
    if (r == 0 && iid && out && *out && !memcmp(iid, &IID_Texture2, sizeof(GUID))) {
        void **vt = *(void ***)*out;
        patch(vt, 2, (void *)my_release);
        patch(vt, 3, (void *)my_gethandle);
        patch(vt, 5, (void *)my_load);
        /* A texture freed and a new one made at the same address (every screen makes
           its own: the selection screen's car showed another texture's pixels,
           2026-11-29): the entry follows the new surface. Its Vulkan slot is kept. */
        TexEntry *e = tex_by_iface(*out);
        if (!e && g_ntex < MAX_TEX) {
            e = &g_tex[g_ntex++];
            memset(e, 0, sizeof *e);
            e->tex = *out;
        }
        if (e) {
            e->surface = self;
            e->handle = 0;
            e->dirty = 1;
        }
    }
    return r;
}

void tl_capture_hook(BYTE *renderer_base, void *any_surface, TLLogFn log)
{
    LOG = log;
    g_base = renderer_base;
    void *dev = *(void **)(g_base + RVA_D3D_DEVICE);
    if (dev) {
        void **vt = *(void ***)dev;
        patch(vt, 23, (void *)my_setrs);
        patch(vt, 29, (void *)my_dp);
        patch(vt, 30, (void *)my_dip);
    }
    if (any_surface) {
        patch(*(void ***)any_surface, 0, (void *)my_surface_qi);
        patch(*(void ***)any_surface, 2, (void *)my_release);
    }
}
