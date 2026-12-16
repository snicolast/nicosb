/* tl_frame.c: see tl_frame.h. */
#include "tl_frame.h"

#include <stdlib.h>
#include <string.h>

static TLVert *g_verts;
static unsigned *g_idx;
static TLBatch *g_batches;
static int g_nverts, g_nidx, g_nbatches, g_cap_verts, g_cap_idx, g_cap_batches;
static TLFrame g_frame;
static unsigned g_rs[64];                               /* the render states, as set */
static int g_no_cast, g_car;

static int grow(void **p, int *cap, int need, size_t item)
{
    if (need <= *cap) return 1;
    int n = *cap ? *cap : 4096;
    while (n < need) n *= 2;
    void *q = realloc(*p, (size_t)n * item);
    if (!q) return 0;
    *p = q;
    *cap = n;
    return 1;
}

void tl_frame_state(unsigned type, unsigned value)
{
    if (type < 64) g_rs[type] = value;
}

unsigned tl_frame_state_now(unsigned type)
{
    return type < 64 ? g_rs[type] : 0;
}

static float rs_float(int i) { float f; memcpy(&f, &g_rs[i], 4); return f; }

/* the render states as vk_present.c takes them */
static void state_now(TLBatch *b, const TLTexture *tex)
{
    unsigned k = 0, f = 0;
    if (g_rs[27]) {                                     /* ALPHABLENDENABLE */
        unsigned src = g_rs[19], dst = g_rs[20];
        if (src == 12) { src = 5; dst = 6; }            /* BOTHSRCALPHA */
        if (src == 13) { src = 6; dst = 5; }            /* BOTHINVSRCALPHA */
        k |= TL_KEY_BLEND | (src & 15) << 1 | (dst & 15) << 5;
    }
    if (g_rs[7]) k |= TL_KEY_ZTEST;                     /* ZENABLE */
    if (g_rs[14]) k |= TL_KEY_ZWRITE;                   /* ZWRITEENABLE */
    k |= (g_rs[23] & 15) << 11;                         /* ZFUNC */
    b->tex = 0;
    if (tex && tex->slot) {
        b->tex = tex->slot;
        f |= TL_TEXTURED;
        if (tex->has_alpha) f |= TL_TEXALPHA;
        if (g_rs[41]) f |= TL_COLORKEY;                 /* COLORKEYENABLE */
    }
    if (g_rs[29]) f |= TL_SPECULAR;
    if (g_rs[28]) f |= TL_FOG;
    if (g_rs[15]) f |= TL_ALPHATEST;
    f |= (g_rs[21] & 15) << 8;                          /* TEXTUREMAPBLEND */
    b->key = k;
    b->flags = f;
    b->aref = (float)(g_rs[24] & 255);
    b->fog_color = g_rs[34];
    b->fog_mode = g_rs[35];                             /* FOGTABLEMODE, START, END, DENSITY */
    b->fog_start = rs_float(36);
    b->fog_end = rs_float(37);
    b->fog_density = rs_float(38);
}

/* (room for it made) */
static void add_batch(const TLBatch *nb)
{
    TLBatch *last = g_nbatches ? &g_batches[g_nbatches - 1] : NULL;
    if (last && last->tex == nb->tex && last->key == nb->key && last->flags == nb->flags &&
        last->aref == nb->aref && last->fog_color == nb->fog_color && last->fog_mode == nb->fog_mode &&
        last->fog_start == nb->fog_start && last->fog_end == nb->fog_end &&
        last->fog_density == nb->fog_density && last->first + last->count == nb->first)
        last->count += nb->count;                       /* same state: one draw */
    else
        g_batches[g_nbatches++] = *nb;
}

void tl_frame_draw(unsigned primitive, const TLVert *verts, unsigned nverts,
                   const unsigned short *idx, unsigned nidx, const TLTexture *tex)
{
    if (!idx) nidx = nverts;
    if (!verts || !nverts || nidx < 3 || primitive < 4 || primitive > 6) return;
    int tris = primitive == 4 ? (int)nidx / 3 : (int)nidx - 2;
    if (!grow((void **)&g_verts, &g_cap_verts, g_nverts + (int)nverts, sizeof(TLVert)) ||
        !grow((void **)&g_idx, &g_cap_idx, g_nidx + tris * 3, sizeof(unsigned)) ||
        !grow((void **)&g_batches, &g_cap_batches, g_nbatches + 1, sizeof(TLBatch)))
        return;
    unsigned base = (unsigned)g_nverts, first = (unsigned)g_nidx;
    memcpy(g_verts + base, verts, nverts * sizeof(TLVert));
    g_nverts += (int)nverts;
#define IDX(i) (idx ? idx[i] : (unsigned)(i))
    for (int t = 0; t < tris; ++t) {
        unsigned a, b, c;
        if (primitive == 6) { a = IDX(0); b = IDX(t + 1); c = IDX(t + 2); }              /* fan */
        else if (primitive == 5) { a = IDX(t); b = IDX(t + 1 + (t & 1)); c = IDX(t + 2 - (t & 1)); }
        else { a = IDX(t * 3); b = IDX(t * 3 + 1); c = IDX(t * 3 + 2); }
        g_idx[g_nidx++] = base + a;
        g_idx[g_nidx++] = base + b;
        g_idx[g_nidx++] = base + c;
    }
    int clamp = g_rs[3] == 3;                           /* TEXTUREADDRESS: D3DTADDRESS_CLAMP */
    /* A polygon whose texture coordinates stay inside the texture is sampled clamped:
       wrapped, the linear filter blends in the opposite edge (a line round each tail
       light's glow, Sergi's F9, 2026-11-29) */
    int inside = !clamp;
    for (unsigned k = 0; k < nidx && inside; ++k) {     /* the ones the polygon uses: the */
        unsigned i = IDX(k);                            /* buffer can hold the whole object */
        if (i >= nverts) continue;
        if (verts[i].u < -0.01f || verts[i].u > 1.01f || verts[i].v < -0.01f || verts[i].v > 1.01f) inside = 0;
    }
#undef IDX
    TLBatch nb;
    nb.first = first;
    nb.count = (unsigned)tris * 3;
    state_now(&nb, tex);
    if (inside || clamp) nb.flags |= TL_CLAMP;
    if (g_no_cast) nb.flags |= TL_NO_CAST;
    if (g_car) nb.flags |= TL_CAR;
    add_batch(&nb);
}

void tl_frame_no_cast(int on) { g_no_cast = on; }
void tl_frame_car(int on) { g_car = on; }

void tl_frame_cast(const TLVert *verts, unsigned n, const TLBatch *state)
{
    n -= n % 3;
    if (!verts || !n) return;
    if (!grow((void **)&g_verts, &g_cap_verts, g_nverts + (int)n, sizeof(TLVert)) ||
        !grow((void **)&g_idx, &g_cap_idx, g_nidx + (int)n, sizeof(unsigned)) ||
        !grow((void **)&g_batches, &g_cap_batches, g_nbatches + 1, sizeof(TLBatch)))
        return;
    TLBatch nb = *state;
    nb.first = (unsigned)g_nidx;
    nb.count = n;
    nb.flags |= TL_CASTER_ONLY;
    memcpy(g_verts + g_nverts, verts, n * sizeof(TLVert));
    for (unsigned i = 0; i < n; ++i) g_idx[g_nidx++] = (unsigned)g_nverts + i;
    g_nverts += (int)n;
    add_batch(&nb);
}

void tl_frame_over(const TLVert corners[4], int slot)
{
    if (!corners || slot <= 0) return;
    if (!grow((void **)&g_verts, &g_cap_verts, g_nverts + 4, sizeof(TLVert)) ||
        !grow((void **)&g_idx, &g_cap_idx, g_nidx + 6, sizeof(unsigned)) ||
        !grow((void **)&g_batches, &g_cap_batches, g_nbatches + 1, sizeof(TLBatch)))
        return;
    TLBatch nb;
    memset(&nb, 0, sizeof nb);
    nb.first = (unsigned)g_nidx;
    nb.count = 6;
    nb.tex = slot;
    nb.key = 0;                                         /* no depth test, no blend */
    /* MODULATE by white with the texture's alpha, alpha-tested at a half: the pixels it has */
    nb.flags = TL_TEXTURED | TL_TEXALPHA | TL_ALPHATEST | TL_CLAMP | TL_NO_CAST | 2u << 8;
    nb.aref = 128.0f;
    static const unsigned FAN[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; ++i) g_idx[g_nidx++] = (unsigned)g_nverts + FAN[i];
    memcpy(g_verts + g_nverts, corners, 4 * sizeof(TLVert));
    g_nverts += 4;
    add_batch(&nb);
}

unsigned tl_frame_indices(void) { return (unsigned)g_nidx; }

void tl_frame_clear_z(void)
{
    if (!g_nbatches) return;                            /* each frame starts with it cleared */
    if (g_batches[g_nbatches - 1].flags == TL_CLEAR_Z) return;
    if (!grow((void **)&g_batches, &g_cap_batches, g_nbatches + 1, sizeof(TLBatch))) return;
    TLBatch *b = &g_batches[g_nbatches++];
    memset(b, 0, sizeof *b);
    b->flags = TL_CLEAR_Z;
}

/* The original draws tyre marks late, far enough in front of the road to pass
   the depth test on the rear bumper too (California F9). Their texture varies
   by car. Look for the multiplicative ZERO/SRCCOLOR strips with five repeats
   along the tread, unlike the clamped blobs under the cars. Clipping can
   interpolate either end of a strip. */
static int is_skid(const TLBatch *b)
{
    const unsigned key = TL_KEY_BLEND | (1u << 1) | (3u << 5) | TL_KEY_ZTEST | (4u << 11);
    if (b->key != key || (b->flags & ~(TL_FOG | TL_SPECULAR)) != (TL_TEXTURED | (1u << 8))) return 0;
    int repeated = 0;
    for (unsigned k = 0; k < b->count; ++k) {
        unsigned i = g_idx[b->first + k];
        if (i >= (unsigned)g_nverts) return 0;
        const TLVert *v = &g_verts[i];
        if (v->u < -0.01f || v->u > 1.01f || v->v < -0.01f || v->v > 5.01f) return 0;
        if (v->v >= 4.99f) repeated = 1;
    }
    return repeated;
}

/* The road is already drawn when the cars start. These strips test depth
   but never write it, so draw them there, keeping their order and the game's
   depth offset on slopes. Never move them across a view's depth clear. */
void tl_frame_order_skids(void)
{
    int car = -1;
    for (int i = 0; i < g_nbatches; ++i) {
        TLBatch *b = &g_batches[i];
        if (b->flags == TL_CLEAR_Z) car = -1;
        else if (car < 0) {
            if ((b->flags & TL_CAR) && !(b->flags & TL_CASTER_ONLY)) car = i;
        } else if (is_skid(b)) {
            TLBatch skid = *b;
            memmove(g_batches + car + 1, g_batches + car, (size_t)(i - car) * sizeof *b);
            g_batches[car++] = skid;
        }
    }
}

const TLFrame *tl_frame_take(void)
{
    if (!g_nbatches) return NULL;
    g_frame.verts = g_verts;
    g_frame.nverts = g_nverts;
    g_frame.idx = g_idx;
    g_frame.nidx = g_nidx;
    g_frame.batches = g_batches;
    g_frame.nbatches = g_nbatches;
    return &g_frame;
}

void tl_frame_reset(void)
{
    g_nverts = g_nidx = g_nbatches = 0;
}

void tl_frame_move(int first, int count, float dx)
{
    for (int i = first < 0 ? 0 : first; i < first + count && i < g_nverts; ++i) g_verts[i].x += dx;
}

void tl_frame_place(int first, int count, float anchor, float k, float dx)
{
    for (int i = first < 0 ? 0 : first; i < first + count && i < g_nverts; ++i)
        g_verts[i].x = anchor + (g_verts[i].x - anchor) * k + dx;
}

void tl_frame_size_y(int first, int count, float anchor, float k)
{
    for (int i = first < 0 ? 0 : first; i < first + count && i < g_nverts; ++i)
        g_verts[i].y = anchor + (g_verts[i].y - anchor) * k;
}

/* ------------------------------------------------------------- pixels */
typedef struct { unsigned mask; int shift, bits; } Channel;

static Channel channel(unsigned mask)
{
    Channel c = { mask, 0, 0 };
    if (mask) while (!(mask & 1)) { mask >>= 1; c.shift++; }
    while (mask) { c.bits += mask & 1; mask >>= 1; }
    return c;
}

static unsigned expand(unsigned px, const Channel *c)
{
    if (!c->mask) return 255;
    unsigned v = (px & c->mask) >> c->shift;
    return c->bits >= 8 ? v >> (c->bits - 8) : (v * 255 + ((1u << c->bits) - 1) / 2) / ((1u << c->bits) - 1);
}

void tl_pixels(const TLPixels *p, unsigned *out)
{
    unsigned low = p->has_key ? p->key_low : 1, high = p->has_key ? p->key_high : 0;   /* (none: no pixel) */
    Channel r = channel(p->rmask), g = channel(p->gmask), b = channel(p->bmask), a = channel(p->amask);
    for (int y = 0; y < p->h; ++y) {
        const unsigned char *row = p->bits + (size_t)y * p->pitch;
        for (int x = 0; x < p->w; ++x) {
            unsigned px = p->bpp == 8 ? row[x] : p->bpp == 16 ? ((const unsigned short *)row)[x] : ((const unsigned *)row)[x];
            unsigned c = p->bpp == 8 ? (p->palette ? p->palette[px] : 0)
                : expand(px, &a) << 24 | expand(px, &r) << 16 | expand(px, &g) << 8 | expand(px, &b);
            if (px >= low && px <= high) c &= 0x00ffffff;
            out[(size_t)y * p->w + x] = c;
        }
    }
}

int tl_mips_size(int w, int h)
{
    int n = w * h;
    while (w > 1 || h > 1) {
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
        n += w * h;
    }
    return n;
}

int tl_mips(unsigned *out, int w, int h, int keyed)
{
    struct { unsigned *px; int w, h; } level[32] = { { out, w, h } };
    int n = 1;
    for (; w > 1 || h > 1; ++n) {
        const unsigned *from = level[n - 1].px;
        unsigned *to = level[n].px = level[n - 1].px + w * h;
        int fw = w, fh = h;
        level[n].w = w = fw > 1 ? fw / 2 : 1;
        level[n].h = h = fh > 1 ? fh / 2 : 1;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                unsigned sum[4] = { 0 }, plain[3] = { 0 };
                for (int k = 0; k < 4; ++k) {
                    int sx = x * 2 + (k & 1), sy = y * 2 + (k >> 1);
                    unsigned c = from[(sy < fh ? sy : fh - 1) * fw + (sx < fw ? sx : fw - 1)];
                    sum[3] += c >> 24;
                    for (int i = 0; i < 3; ++i) {
                        plain[i] += c >> (i * 8) & 255;
                        sum[i] += (c >> (i * 8) & 255) * (c >> 24);
                    }
                }
                unsigned p = (sum[3] + 2) / 4 << 24;
                for (int i = 0; i < 3; ++i)
                    p |= (keyed && sum[3] ? (sum[i] + sum[3] / 2) / sum[3] : (plain[i] + 2) / 4) << (i * 8);
                to[y * w + x] = p;
            }
    }
    /* where a level has nothing but the key, the colour of the next one: the filter blends
       it in at the outlines */
    for (int l = n - 2; keyed && l > 0; --l)
        for (int y = 0; y < level[l].h; ++y)
            for (int x = 0; x < level[l].w; ++x) {
                unsigned *c = &level[l].px[y * level[l].w + x];
                int sx = x / 2 < level[l + 1].w ? x / 2 : level[l + 1].w - 1;
                int sy = y / 2 < level[l + 1].h ? y / 2 : level[l + 1].h - 1;
                if (!(*c >> 24)) *c = level[l + 1].px[sy * level[l + 1].w + sx] & 0xffffff;
            }
    return n;
}
