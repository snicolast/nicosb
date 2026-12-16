/* tl_frame: one frame of the original's 3D, as it reaches Direct3D.
 *
 * RenderD3D5.dll hands IDirect3DDevice2 one polygon at a time, already
 * transformed to screen space (D3DTLVERTEX, docs/render_abi.md). tl_frame.c
 * keeps those polygons with the render states and the texture they were drawn
 * with; vk_present.c draws them at the window's resolution with a 32-bit depth
 * buffer. The program's own Direct3D feeds it (src/runtime/winapi_d3d.cpp), and
 * the oracle's hooks on Windows' (oracle/tl_capture.c): the same picture by the
 * same code. */
#ifndef SPB_TL_FRAME_H
#define SPB_TL_FRAME_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { float x, y, z, rhw; unsigned color, specular; float u, v; } TLVert;   /* D3DTLVERTEX */

/* Keep casters beyond the last visible shadow so their shadows can reach back into view. */
#define TL_SHADOW_RANGE 320.0f
#define TL_CASTER_RANGE (TL_SHADOW_RANGE + 80.0f)

/* fixed-function state that needs its own Vulkan pipeline */
#define TL_KEY_BLEND      0x1u          /* bits 1..4 source blend, 5..8 destination */
#define TL_KEY_ZTEST      0x200u
#define TL_KEY_ZWRITE     0x400u        /* bits 11..14 the depth compare (D3DCMPFUNC) */

/* the rest, for the fragment shader (shaders/tl.frag) */
#define TL_TEXTURED   1u
#define TL_SPECULAR   2u
#define TL_FOG        4u
#define TL_ALPHATEST  8u
#define TL_COLORKEY   16u
#define TL_TEXALPHA   32u               /* bits 8..11 the D3DTEXTUREBLEND */
#define TL_CLAMP      64u               /* clamp the texture's edges, don't wrap */
#define TL_CLEAR_Z    0x1000u           /* no polygons: the depth buffer cleared here */
#define TL_MIPMAPS    0x2000u           /* vk_present's, when it draws: the textures have mipmaps */
#define TL_DECAL      0x4000u           /* vk_present's: blended with the depth test */
#define TL_SHADOW_MAP 0x8000u           /* vk_present's: drawn into the sun's shadow map */
#define TL_SUNLIT     0x10000u          /* vk_present's: takes the sun's shadows */
#define TL_CASTER_ONLY 0x20000u         /* not in the picture, only in the sun's shadow map (tl_frame_cast) */
#define TL_NO_CAST    0x40000u          /* in the picture, not in the sun's shadow map (tl_frame_no_cast) */
#define TL_CAR        0x80000u          /* a car's body (tl_frame_car): its paint's clear coat */
#define TL_NEARER     0x100000u         /* vk_present's: drawn a little nearer (tl.vert): a TL_DECAL, or a second pass over one */

typedef struct {
    unsigned first, count;              /* triangle-list indices */
    int tex;                            /* vk_present texture slot, 0 = none */
    unsigned key, flags;
    float aref;
    unsigned fog_color;                 /* D3DCOLOR */
    unsigned fog_mode;                  /* D3DFOGMODE of the table fog, 0 = vertex fog */
    float fog_start, fog_end, fog_density;
} TLBatch;

typedef struct {
    const TLVert *verts;
    int nverts;
    const unsigned *idx;
    int nidx;
    const TLBatch *batches;
    int nbatches;
} TLFrame;

/* the texture a polygon is drawn with */
typedef struct {
    int slot;                           /* vk_present's, 0 = none */
    int has_alpha;                      /* its format has alpha */
} TLTexture;

/* IDirect3DDevice2::SetRenderState, and what was set (D3DRENDERSTATETYPE) */
void tl_frame_state(unsigned type, unsigned value);
unsigned tl_frame_state_now(unsigned type);
/* One call's polygons: a D3DPT_TRIANGLELIST, STRIP or FAN of D3DTLVERTEX; idx NULL:
   the vertices in their order. tex NULL: none */
void tl_frame_draw(unsigned primitive, const TLVert *verts, unsigned nverts,
                   const unsigned short *idx, unsigned nidx, const TLTexture *tex);
/* the depth buffer cleared between two polygons */
void tl_frame_clear_z(void);
/* The polygons drawn from now on are not for the sun's shadow map (the track's: its own copy casts) */
void tl_frame_no_cast(int on);
/* The polygons drawn from now on are a car's body's */
void tl_frame_car(int on);
/* Triangles (n corners, three by three) only for the sun's shadow map, drawn as `state` says
   (its tex, key, flags and aref) */
void tl_frame_cast(const TLVert *verts, unsigned n, const TLBatch *state);
/* A picture over all the frame's polygons, without the depth test, where its texture's alpha is
   over a half: the four corners of its quad (clockwise from the top left), its texture's slot */
void tl_frame_over(const TLVert corners[4], int slot);
/* how many triangle-list indices the frame has so far */
unsigned tl_frame_indices(void);
/* After all draws, put the road's tyre marks under the cars in each view. */
void tl_frame_order_skids(void);
/* the frame so far, NULL when it has no polygons; after it was drawn, reset */
const TLFrame *tl_frame_take(void);
void tl_frame_reset(void);
/* Those of its vertices moved across by dx (the HUD out to the sides of a wider picture) */
void tl_frame_move(int first, int count, float dx);
/* Those of its vertices narrowed k times towards x = anchor, then moved across by dx (the HUD,
   which the game's 16:9 draws as high as its band allows but as wide as in 4:3) */
void tl_frame_place(int first, int count, float anchor, float k, float dx);
/* Those of its vertices made k times as high from y = anchor (HUD SIZE) */
void tl_frame_size_y(int first, int count, float anchor, float k);

/* A surface's pixels, as DirectDraw describes them */
typedef struct {
    const unsigned char *bits;
    int w, h, pitch, bpp;               /* 8 (paletted), 16 or 32 bits */
    unsigned rmask, gmask, bmask, amask;
    const unsigned *palette;            /* 256 of 0xAARRGGBB, for bpp 8 */
    int has_key;                        /* without one no pixel is keyed, COLORKEYENABLE or not: the */
    unsigned key_low, key_high;         /* minimap and the starting lights on black, as in 1998 */
} TLPixels;
/* as 0xAARRGGBB, opaque without an alpha mask, the colour key's with alpha 0 */
void tl_pixels(const TLPixels *p, unsigned *out);

/* The same smaller and smaller, each half of the one before and down to 1 x 1, for the far
   away: the game has none of these. `out` has the picture, and room for tl_mips_size pixels
   in all. keyed: to draw with the colour key, whose pixels (alpha 0) are not there, so
   their colour counts for nothing. The levels, the picture among them. */
int tl_mips_size(int w, int h);
int tl_mips(unsigned *out, int w, int h, int keyed);

#ifdef __cplusplus
}
#endif
#endif
