// What DirectDraw (winapi_ddraw.cpp) and Direct3D (winapi_d3d.cpp) share.
// An object's number (winapi_com.h) is its surface's.
#pragma once
#include "tl_frame.h"
#include "winapi_com.h"

namespace spb {

constexpr uint32_t DD_OK_ = 0, E_NOINTERFACE_ = 0x80004002, DDERR_INVALIDPARAMS_ = 0x80070057;

// A DirectDraw surface: the screen, the back buffer, the depth buffer or a texture
struct Surface {
    uint32_t id = 0;            // never used twice: a texture's handle
    uint32_t object = 0, texture = 0;       // its IDirectDrawSurface, and its IDirect3DTexture2 once asked for
    int w = 0, h = 0, pitch = 0;
    uint32_t caps = 0;          // DDSCAPS
    uint32_t format[8] = {};    // DDPIXELFORMAT
    uint32_t pixels = 0;        // in the guest's memory; 0 for the screen and the depth buffer, which nothing reads
    bool has_key = false;
    uint32_t key_low = 0, key_high = 0;
    uint32_t depth = 0;         // the depth buffer's object, attached to the back buffer
    // a texture's place in the renderer
    int slot = 0;
    bool changed = true;        // since it was last given to it
    uint32_t pack = 0;          // texture_pack_generation when it was
    uint32_t drawn = 0;         // the last frame that used it

    int bpp() const { return (int)format[3]; }
    TLPixels view() const;
};
Surface* surface_of(uint32_t object);       // of an object's; null for none
Surface* surface_get(uint32_t id);

// ---- Direct3D ----
uint32_t new_direct3d2();
// The back buffer is on the screen now: the polygons since the last time, or its own
// pixels when there were none
void d3d_present(const Surface& back);
// The game wrote in the back buffer itself (a page of the menus), or had it cleared
void d3d_page(bool written);
// The surface is gone, and its texture in the renderer with it
void d3d_forget(Surface& s);

}  // namespace spb
