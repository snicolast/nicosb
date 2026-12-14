// DirectDraw, as far as the game uses it: the graphics card, the surfaces, and
// the picture's way to the screen.
//
// There is one card, ours, and one screen: 16 bits (R5G6B5) and as big as the
// picture. The game runs in its windowed mode (GetPrivateProfileStringA says
// so, winapi_files.cpp): there it draws in a back buffer and copies that to the
// screen (0x100108c0), and that copy is where the picture is drawn in the real
// window (d3d_present). The numbers are the ones Windows gives the game on the
// PC the translation was checked on (oracle/ddprobe.c, Windows 11, 2026-12-04).
// Addresses are RenderD3D5.dll's at its own base, 0x10000000.
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "window.h"
#include "winapi_ddraw.h"

namespace spb {
namespace {

constexpr const char* CARD = "Speed Busters Native";
// less than 512 MB: the game keeps 29 bits of what it is told (0x10010fe0)
constexpr uint32_t VIDEO_MEMORY = 0x1f000000;
constexpr uint32_t RGB565[8] = {0x20, 0x40, 0, 16, 0xf800, 0x7e0, 0x1f, 0};
constexpr uint32_t DEPTH16[8] = {0x20, 0x400, 0, 16, 0, 0xffff, 0, 0};

// DDSURFACEDESC's words, and bits of its first (which of them mean something)
enum { DESC_SIZE = 0, DESC_FLAGS = 4, DESC_H = 8, DESC_W = 12, DESC_PITCH = 16, DESC_PIXELS = 36, DESC_FORMAT = 72, DESC_CAPS = 104, DESC_BYTES = 108 };
enum { HAS_CAPS = 1, HAS_H = 2, HAS_W = 4, HAS_PITCH = 8, HAS_DEPTH = 0x40, HAS_FORMAT = 0x1000 };
enum { CAPS_BACK = 4, CAPS_PLAIN = 0x40, CAPS_PRIMARY = 0x200, CAPS_3D = 0x2000, CAPS_TEXTURE = 0x1000, CAPS_Z = 0x20000 };

std::mutex g_surfaces_mutex;
std::unordered_map<uint32_t, std::unique_ptr<Surface>> g_surfaces;
uint32_t g_next_surface;

}  // namespace

uint32_t new_object(const char* interface_name, const std::vector<Method>& methods, uint32_t* table, uint32_t surface) {
    if (!*table) {
        *table = guest_malloc(4 * (uint32_t)methods.size(), false);
        for (size_t i = 0; i < methods.size(); i++)
            WR32(*table + 4 * (uint32_t)i,
                 host_thunk((std::string(interface_name) + "::" + methods[i].name).c_str(), methods[i].nargs, methods[i].fn));
    }
    uint32_t o = guest_malloc(12, true);
    WR32(o, *table);
    WR32(o + 4, 1);
    WR32(o + 8, surface);
    return o;
}

void com_AddRef(Ctx* c) {
    c->eax = RD32(ARG(0) + 4) + 1;
    WR32(ARG(0) + 4, c->eax);
}
void com_Release(Ctx* c) {
    c->eax = RD32(ARG(0) + 4) - 1;
    WR32(ARG(0) + 4, c->eax);
    if (!c->eax) guest_free(ARG(0));
}
void com_ok(Ctx* c) { c->eax = DD_OK_; }

Surface* surface_get(uint32_t id) {
    std::lock_guard<std::mutex> lock(g_surfaces_mutex);
    auto it = g_surfaces.find(id);
    return it == g_surfaces.end() ? nullptr : it->second.get();
}
Surface* surface_of(uint32_t object) { return object ? surface_get(RD32(object + 8)) : nullptr; }

TLPixels Surface::view() const {
    TLPixels p = {};
    p.bits = g_guest + pixels;
    p.w = w;
    p.h = h;
    p.pitch = pitch;
    p.bpp = bpp();
    p.rmask = format[4];
    p.gmask = format[5];
    p.bmask = format[6];
    p.amask = format[1] & 1 ? format[7] : 0;            // DDPF_ALPHAPIXELS
    p.has_key = has_key;
    p.key_low = key_low;
    p.key_high = key_high;
    return p;
}

namespace {

// ---- surfaces -------------------------------------------------------------------------
Surface& self(Ctx* c) {
    Surface* s = surface_of(ARG(0));
    if (!s) throw GuestStop(false, "a surface that is not there");
    return *s;
}

void describe(const Surface& s, uint32_t p) {
    // a DDSURFACEDESC, its size already in it
    uint32_t size = RD32(p);
    if (size != DESC_BYTES) throw GuestStop(false, "a surface description of " + std::to_string(size) + " bytes");
    std::memset(ptr(p + 4), 0, size - 4);
    bool z = (s.caps & CAPS_Z) != 0;
    WR32(p + DESC_FLAGS, HAS_CAPS | HAS_H | HAS_W | HAS_FORMAT | (z ? HAS_DEPTH : HAS_PITCH));
    WR32(p + DESC_H, (uint32_t)s.h);
    WR32(p + DESC_W, (uint32_t)s.w);
    if (!z) WR32(p + DESC_PITCH, (uint32_t)s.pitch);
    else WR32(p + 24, 16);                              // its bits
    std::memcpy(ptr(p + DESC_FORMAT), s.format, sizeof s.format);
    WR32(p + DESC_CAPS, s.caps);
}

void Surface_Release(Ctx* c) {
    // Of either interface: they are the same thing, counted once
    Surface& s = self(c);
    uint32_t left = RD32(s.object + 4) - 1;
    WR32(s.object + 4, left);
    c->eax = left;
    if (left) return;
    d3d_forget(s);
    guest_free(s.pixels);
    guest_free(s.object);
    guest_free(s.texture);
    uint32_t id = s.id, depth = s.depth;
    {
        std::lock_guard<std::mutex> lock(g_surfaces_mutex);
        g_surfaces.erase(id);
    }
    if (Surface* z = surface_of(depth)) {               // AddAttachedSurface had counted it
        uint32_t n = RD32(z->object + 4);
        if (n > 1) WR32(z->object + 4, n - 1);
    }
}
void Surface_AddRef(Ctx* c) {
    uint32_t o = self(c).object;
    c->eax = RD32(o + 4) + 1;
    WR32(o + 4, c->eax);
}

void Texture2_GetHandle(Ctx* c) {
    // (this, device, where it goes): what SetRenderState(TEXTUREHANDLE) is given
    WR32(ARG(2), self(c).id);
    c->eax = DD_OK_;
}
void Texture2_Load(Ctx* c) {
    // (this, the texture whose pixels it takes), the same size and format
    Surface &to = self(c), *from = surface_of(ARG(1));
    if (!from || from->w != to.w || from->h != to.h || from->bpp() != to.bpp() || !from->pixels || !to.pixels)
        throw GuestStop(false, "IDirect3DTexture2::Load between two different surfaces");
    std::memcpy(ptr(to.pixels), ptr(from->pixels), (size_t)to.pitch * to.h);
    to.changed = true;
    c->eax = DD_OK_;
}

void Surface_QueryInterface(Ctx* c) {
    // (this, interface, where it goes)
    Surface& s = self(c);
    uint32_t made = 0;
    switch (RD32(ARG(1))) {
    case 0x6c14db81:            // IDirectDrawSurface
    case 0x57805885:            // IDirectDrawSurface2
    case 0xda044e00:            // IDirectDrawSurface3
    case 0x0b2b8630:            // IDirectDrawSurface4: only to see that it is there (0x10011250)
        made = s.object;
        break;
    case 0x93281502: {          // IDirect3DTexture2
        static uint32_t table;
        static const std::vector<Method> METHODS = {
            {"QueryInterface", 3, Surface_QueryInterface}, {"AddRef", 1, Surface_AddRef}, {"Release", 1, Surface_Release},
            {"GetHandle", 3, Texture2_GetHandle}, {"PaletteChanged", 3, nullptr}, {"Load", 2, Texture2_Load},
        };
        if (!s.texture) s.texture = new_object("IDirect3DTexture2", METHODS, &table, s.id);
        made = s.texture;
        break;
    }
    }
    WR32(ARG(2), made);
    if (made) WR32(s.object + 4, RD32(s.object + 4) + 1);
    c->eax = made ? DD_OK_ : E_NOINTERFACE_;
}

void Surface_AddAttachedSurface(Ctx* c) {
    // (this, the depth buffer)
    Surface &s = self(c), *z = surface_of(ARG(1));
    if (!z || !(z->caps & CAPS_Z)) throw GuestStop(false, "AddAttachedSurface of something else than a depth buffer");
    s.depth = ARG(1);
    WR32(z->object + 4, RD32(z->object + 4) + 1);
    c->eax = DD_OK_;
}
void Surface_Blt(Ctx* c) {
    // (this, rectangle, from, its rectangle, flags, more): only the back buffer to the screen
    Surface &to = self(c), *from = surface_of(ARG(2));
    if (!(to.caps & CAPS_PRIMARY) || !from || !from->pixels)
        throw GuestStop(false, "Blt between surfaces other than the back buffer and the screen is not implemented");
    d3d_present(*from);
    c->eax = DD_OK_;
}
void Surface_GetPixelFormat(Ctx* c) {
    std::memcpy(ptr(ARG(1)), self(c).format, 32);
    c->eax = DD_OK_;
}
void Surface_GetSurfaceDesc(Ctx* c) {
    describe(self(c), ARG(1));
    c->eax = DD_OK_;
}
void Surface_Lock(Ctx* c) {
    // (this, rectangle, where its description goes, flags, 0)
    Surface& s = self(c);
    if (ARG(1) || !s.pixels) throw GuestStop(false, "Lock of a part of a surface, or of one nothing reads, is not implemented");
    describe(s, ARG(2));
    WR32(ARG(2) + DESC_PIXELS, s.pixels);
    c->eax = DD_OK_;
}
void Surface_Unlock(Ctx* c) {
    Surface& s = self(c);
    s.changed = true;
    if (s.caps & CAPS_3D) d3d_page(true);
    c->eax = DD_OK_;
}
void Surface_SetColorKey(Ctx* c) {
    // (this, DDCKEY_SRCBLT, the lowest and the highest): those pixels are not drawn
    Surface& s = self(c);
    s.has_key = ARG(2) != 0;
    if (s.has_key) {
        s.key_low = RD32(ARG(2));
        s.key_high = RD32(ARG(2) + 4);
    }
    s.changed = true;
    c->eax = DD_OK_;
}

void DirectDraw_CreateSurface(Ctx* c) {
    // (this, description, where it goes, 0)
    uint32_t d = ARG(1);
    if (RD32(d) != DESC_BYTES) throw GuestStop(false, "CreateSurface with a description of " + std::to_string(RD32(d)) + " bytes");
    uint32_t flags = RD32(d + DESC_FLAGS);
    auto s = std::make_unique<Surface>();
    s->caps = RD32(d + DESC_CAPS);
    if (flags & HAS_H) s->h = (int)RD32(d + DESC_H);
    if (flags & HAS_W) s->w = (int)RD32(d + DESC_W);
    std::memcpy(s->format, s->caps & CAPS_Z ? DEPTH16 : RGB565, sizeof s->format);
    if (flags & HAS_FORMAT) std::memcpy(s->format, ptr(d + DESC_FORMAT), sizeof s->format);
    if (s->caps & CAPS_PRIMARY) {
        SIZE screen = window_picture();
        s->w = screen.cx;
        s->h = screen.cy;
    }
    if (s->w <= 0 || s->h <= 0 || s->w > 16384 || s->h > 16384) { c->eax = DDERR_INVALIDPARAMS_; return; }
    // Without anything after each row: the game fills its 16-bit textures as if there were
    // nothing (0x1000f160), and Windows' surfaces in memory have nothing either
    s->pitch = s->w * s->bpp() / 8;
    if (!(s->caps & (CAPS_PRIMARY | CAPS_Z))) {
        if (s->bpp() != 16 && s->bpp() != 32)
            throw GuestStop(false, "a surface of " + std::to_string(s->bpp()) + " bits is not implemented");
        s->pixels = guest_malloc((uint32_t)(s->pitch * s->h), true);
        if (!s->pixels) throw GuestStop(false, "no memory for a surface");
    }
    if (s->caps & CAPS_3D) {
        window_picture(s->w, s->h);                     // the back buffer: the picture is this big
        d3d_page(false);
    }
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, Surface_QueryInterface}, {"AddRef", 1, Surface_AddRef}, {"Release", 1, Surface_Release},
        {"AddAttachedSurface", 2, Surface_AddAttachedSurface}, {"AddOverlayDirtyRect", 2, nullptr}, {"Blt", 6, Surface_Blt},
        {"BltBatch", 4, nullptr}, {"BltFast", 6, nullptr}, {"DeleteAttachedSurface", 3, nullptr},
        {"EnumAttachedSurfaces", 3, nullptr}, {"EnumOverlayZOrders", 4, nullptr}, {"Flip", 3, nullptr},
        {"GetAttachedSurface", 3, nullptr}, {"GetBltStatus", 2, nullptr}, {"GetCaps", 2, nullptr},
        {"GetClipper", 2, nullptr}, {"GetColorKey", 3, nullptr}, {"GetDC", 2, nullptr}, {"GetFlipStatus", 2, nullptr},
        {"GetOverlayPosition", 3, nullptr}, {"GetPalette", 2, nullptr}, {"GetPixelFormat", 2, Surface_GetPixelFormat},
        {"GetSurfaceDesc", 2, Surface_GetSurfaceDesc}, {"Initialize", 3, nullptr}, {"IsLost", 1, com_ok},
        {"Lock", 5, Surface_Lock}, {"ReleaseDC", 2, nullptr}, {"Restore", 1, com_ok}, {"SetClipper", 2, com_ok},
        {"SetColorKey", 3, Surface_SetColorKey}, {"SetOverlayPosition", 3, nullptr}, {"SetPalette", 2, nullptr},
        {"Unlock", 2, Surface_Unlock}, {"UpdateOverlay", 6, nullptr}, {"UpdateOverlayDisplay", 2, nullptr},
        {"UpdateOverlayZOrder", 3, nullptr},
    };
    std::lock_guard<std::mutex> lock(g_surfaces_mutex);
    s->id = ++g_next_surface;
    s->object = new_object("IDirectDrawSurface", METHODS, &table, s->id);
    WR32(ARG(2), s->object);
    g_surfaces[s->id] = std::move(s);
    c->eax = DD_OK_;
}

// ---- the card -------------------------------------------------------------------------------
void DirectDraw_QueryInterface(Ctx* c);

void DirectDraw_GetCaps(Ctx* c) {
    // (this, the card's DDCAPS, the emulation's): the size is already in each
    for (int i = 1; i <= 2; i++) {
        uint32_t p = ARG(i);
        if (!p) continue;
        std::memset(ptr(p + 4), 0, RD32(p) - 4);
        if (i == 2) continue;
        WR32(p + 4, 0x85d007c1);
        WR32(p + 8, 0xa06ab200);
        WR32(p + 12, 0x00000200);                       // DDCKEYCAPS_SRCBLT
        WR32(p + 16, 0x000154e0);
    }
    c->eax = DD_OK_;
}
void DirectDraw_GetDeviceIdentifier(Ctx* c) {
    // (this, DDDEVICEIDENTIFIER, flags): driver[512], description[512], numbers
    uint32_t p = ARG(1);
    std::memset(ptr(p), 0, 1068);
    std::strcpy(ptr<char>(p), "vulkan");
    std::strcpy(ptr<char>(p + 512), CARD);
    c->eax = DD_OK_;
}
void DirectDraw_GetAvailableVidMem(Ctx* c) {
    // (this, what for, where the total goes, where what is left goes)
    if (ARG(2)) WR32(ARG(2), VIDEO_MEMORY);
    if (ARG(3)) WR32(ARG(3), VIDEO_MEMORY);
    c->eax = DD_OK_;
}
void DirectDraw_EnumDisplayModes(Ctx* c) {
    // (this, flags, which, context, callback(description, context)): the 16-bit ones the
    // game knows (0x100111a0), which are the sizes its options offer
    static const int SIZES[][2] = {{640, 480}, {800, 600}, {1024, 768}, {1280, 1024}, {1600, 1200}};
    uint32_t callback = ARG(4), context = ARG(3), d = guest_malloc(DESC_BYTES, false);
    for (auto& size : SIZES) {
        Surface mode;
        mode.w = size[0];
        mode.h = size[1];
        mode.pitch = 2 * mode.w;
        std::memcpy(mode.format, RGB565, sizeof RGB565);
        WR32(d, DESC_BYTES);
        describe(mode, d);
        WR32(d + DESC_FLAGS, HAS_H | HAS_W | HAS_PITCH | HAS_FORMAT);
        if (!guest_call(c, callback, {d, context})) break;
    }
    guest_free(d);
    c->eax = DD_OK_;
}

// IDirectDraw, IDirectDraw2 and IDirectDraw4: each is the one before and some more
uint32_t new_directdraw() {
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, DirectDraw_QueryInterface}, {"AddRef", 1, com_AddRef}, {"Release", 1, com_Release},
        {"Compact", 1, nullptr}, {"CreateClipper", 4, nullptr}, {"CreatePalette", 5, nullptr},
        {"CreateSurface", 4, DirectDraw_CreateSurface}, {"DuplicateSurface", 3, nullptr},
        {"EnumDisplayModes", 5, DirectDraw_EnumDisplayModes}, {"EnumSurfaces", 5, nullptr},
        {"FlipToGDISurface", 1, nullptr}, {"GetCaps", 3, DirectDraw_GetCaps},
        {"GetDisplayMode", 2, nullptr}, {"GetFourCCCodes", 3, nullptr}, {"GetGDISurface", 2, nullptr},
        {"GetMonitorFrequency", 2, nullptr}, {"GetScanLine", 2, nullptr}, {"GetVerticalBlankStatus", 2, nullptr},
        {"Initialize", 2, nullptr}, {"RestoreDisplayMode", 1, com_ok}, {"SetCooperativeLevel", 3, com_ok},
        {"SetDisplayMode", 6, nullptr}, {"WaitForVerticalBlank", 3, nullptr},
        {"GetAvailableVidMem", 4, DirectDraw_GetAvailableVidMem},                                   // 2
        {"GetSurfaceFromDC", 3, nullptr}, {"RestoreAllSurfaces", 1, com_ok},                        // 4
        {"TestCooperativeLevel", 1, com_ok}, {"GetDeviceIdentifier", 3, DirectDraw_GetDeviceIdentifier},
    };
    return new_object("IDirectDraw", METHODS, &table);
}

void DirectDraw_QueryInterface(Ctx* c) {
    // (this, interface, where it goes), by the first 4 bytes of each interface's id
    uint32_t made = 0;
    switch (RD32(ARG(1))) {
    case 0x6c14db80:            // IDirectDraw
    case 0xb3a6f3e0:            // IDirectDraw2
    case 0x9c59509a:            // IDirectDraw4
        made = new_directdraw();
        break;
    case 0x6aae1ec1:            // IDirect3D2
        made = new_direct3d2();
        break;
    }
    WR32(ARG(2), made);
    c->eax = made ? DD_OK_ : E_NOINTERFACE_;
}

void DirectDrawCreate_(Ctx* c) {
    // (card, where it goes, 0)
    WR32(ARG(1), new_directdraw());
    c->eax = DD_OK_;
}
void DirectDrawEnumerateA_(Ctx* c) {
    // (callback(guid, description, name, context), context): the main card, guid 0
    uint32_t callback = ARG(0), context = ARG(1);
    uint32_t what = guest_strdup("Primary Display Driver"), name = guest_strdup("display");
    guest_call(c, callback, {0, what, name, context});
    guest_free(what);
    guest_free(name);
    c->eax = DD_OK_;
}
void DirectDrawCreateClipper_(Ctx* c) {
    // (0, where it goes, 0): what keeps the copy to the screen inside the window. Ours is
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, nullptr}, {"AddRef", 1, com_AddRef}, {"Release", 1, com_Release},
        {"GetClipList", 4, nullptr}, {"GetHWnd", 2, nullptr}, {"Initialize", 3, nullptr},
        {"IsClipListChanged", 2, nullptr}, {"SetClipList", 3, nullptr}, {"SetHWnd", 3, com_ok},
    };
    WR32(ARG(1), new_object("IDirectDrawClipper", METHODS, &table));
    c->eax = DD_OK_;
}

const ApiDef DDRAW[] = {
    {"DDRAW", "DirectDrawCreate", 3, DirectDrawCreate_},
    {"DDRAW", "DirectDrawCreateClipper", 3, DirectDrawCreateClipper_},
    {"DDRAW", "DirectDrawEnumerateA", 2, DirectDrawEnumerateA_},
};

}  // namespace

void winapi_ddraw_register() { api_register(DDRAW, (int)(sizeof DDRAW / sizeof DDRAW[0])); }

}  // namespace spb
