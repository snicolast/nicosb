// Direct3D 5's IDirect3D2 and what it makes, over our Vulkan renderer.
//
// RenderD3D5.dll transforms and clips everything itself and gives the device
// polygons already on the screen (docs/render_abi.md), so a device here is its
// render states and the polygons of the frame so far (tl_frame.h). They are
// drawn when the game copies its back buffer to the screen (d3d_present), at
// the window's resolution, over whatever page the game wrote in that buffer.
// The numbers a device says of itself are the ones Windows' own gives on the PC
// the translation was checked on (oracle/ddprobe.c, Windows 11, 2026-12-04).
// Addresses are RenderD3D5.dll's at its own base, 0x10000000.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include "menu_host.h"
#include "texture_pack.h"
#include "video.h"
#include "window.h"
#include "winapi_ddraw.h"

namespace spb {
namespace {

// ---- textures in the renderer ------------------------------------------------------------
// A slot a frame's polygons name is left as it is until that frame is drawn: the
// texture whose pixels change in the middle of it goes on in another one
constexpr int SLOTS = 4096;                 // vk_tl.inc's; 0 is "none"
std::vector<int> g_free, g_after;           // now, and once the frame is drawn
uint32_t g_frame = 1;
bool g_vulkan;
uint64_t g_slot_hash[SLOTS];                // the picture each slot has (texture_pack.h's hash), for F9
std::unordered_map<uint64_t, int> g_hash_slot;  // ... and the slot a picture was put in last

void vulkan() {
    if (g_vulkan) return;
    if (!video_start())
        throw GuestStop(false, "Vulkan does not work on this PC: a graphics driver with Vulkan 1.1 is needed");
    g_vulkan = true;
    for (int i = SLOTS - 1; i > 0; i--) g_free.push_back(i);
}

void drop_slot(Surface& s) {
    if (s.slot) g_after.push_back(s.slot);
    s.slot = 0;
}

TLTexture texture_of(uint32_t handle) {
    TLTexture t = {};
    Surface* s = surface_get(handle);
    if (!s || !s->pixels) return t;
    vulkan();
    if (s->changed || s->pack != texture_pack_generation()) {   // (or HD HUD changed)
        if (s->drawn == g_frame) drop_slot(*s);
        if (!s->slot) {
            if (g_free.empty()) throw GuestStop(false, "more textures than the renderer has room for");
            s->slot = g_free.back();
            g_free.pop_back();
        }
        static std::vector<unsigned> argb;
        TLPixels p = s->view();
        argb.resize((size_t)p.w * p.h);
        tl_pixels(&p, argb.data());
        // a picture of a pack in its place (texture_pack.h), at its own size: the polygons' texture
        // coordinates are fractions of the texture's
        uint64_t hash = texture_hash(p.w, p.h, argb.data());
        g_slot_hash[s->slot] = hash;
        g_hash_slot[hash] = s->slot;
        texture_pack_dump(hash, p.w, p.h, argb.data());
        const PackPicture* hd = texture_pack_find(hash);
        std::lock_guard<std::recursive_mutex> lock(video_lock());
        if (hd) vkp_texture(s->slot, hd->w, hd->h, hd->argb.data());
        else vkp_texture(s->slot, p.w, p.h, argb.data());
        s->changed = false;
        s->pack = texture_pack_generation();
    }
    s->drawn = g_frame;
    t.slot = s->slot;
    t.has_alpha = (s->format[1] & 1) != 0;
    return t;
}
TLTexture texture_now() { return texture_of(tl_frame_state_now(1)); }   // TEXTUREHANDLE

// ---- the frame -----------------------------------------------------------------------------
// The back buffer's own pixels are part of the next frame: the game cleared them or
// wrote a page there since the last one with polygons
bool g_page;
std::vector<unsigned> g_pixels;

// SPB_FRAME_DUMP=<file>: every 30th frame goes there (width and height, then 0x00RRGGBB
// pixels), for the tests to see the screen, as in the oracle (display_bridge.c)
const char* dump_path() {
    static const char* path = std::getenv("SPB_FRAME_DUMP");
    return path && *path ? path : nullptr;
}
void dump(int w, int h, const unsigned* pixels) {
    std::filesystem::path path = std::filesystem::u8path(dump_path()), aside = path;
    aside += ".tmp";
    if (FILE* f = _wfopen(aside.c_str(), L"wb")) {
        std::fwrite(&w, 4, 1, f);
        std::fwrite(&h, 4, 1, f);
        std::fwrite(pixels, 4, (size_t)w * h, f);
        std::fclose(f);
        MoveFileExW(aside.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}
// a drawn frame, read back at the window's size: to the picture's, the part of it shown
// (vkp_set_view's) where it was, black around it
float g_drawn[4];       // that part: x0, y0, x1, y1
void dump_drawn(const unsigned* window, int W, int H) {
    SIZE s = window_picture();
    int w = s.cx, h = s.cy;
    float x0 = g_drawn[0], y0 = g_drawn[1], vw = g_drawn[2] - x0, vh = g_drawn[3] - y0;
    if (vw <= 0 || vh <= 0) x0 = y0 = 0, vw = (float)w, vh = (float)h;
    int dw = W, dh = (int)(W * vh / vw + 0.5f);
    if (dh > H) dh = H, dw = (int)(H * vw / vh + 0.5f);
    std::vector<unsigned> out((size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int px = (int)((x - x0) * dw / vw), py = (int)((y - y0) * dh / vh);
            if (px >= 0 && px < dw && py >= 0 && py < dh)
                out[(size_t)y * w + x] = window[(size_t)((H - dh) / 2 + py) * W + (W - dw) / 2 + px] & 0xffffff;
        }
    dump(w, h, out.data());
}

// ---- F9: the frame as it is drawn, for the bugs seen in a race ------------------------------
// out\snaps\<time>_frame.bin: "SPBF", 1, then the counts of vertices, indices and batches, the
// three arrays as tl_frame.h has them (the HUD already placed), and each batch's texture hash
// (0 none); then "SUN1" and the sun as vkp_sun_now has it, when there is one; <time>_game.bmp
// beside it: the window
std::atomic<bool> g_snap;
std::wstring g_snap_bmp;
void snap_bmp(const unsigned* px, int w, int h) {
    if (FILE* f = _wfopen(g_snap_bmp.c_str(), L"wb")) {
        BITMAPFILEHEADER fh = {0x4d42, (DWORD)(54 + w * h * 4), 0, 0, 54};
        BITMAPINFOHEADER ih = {sizeof ih, w, -h, 1, 32, BI_RGB};
        std::fwrite(&fh, sizeof fh, 1, f);
        std::fwrite(&ih, sizeof ih, 1, f);
        std::fwrite(px, 4, (size_t)w * h, f);
        std::fclose(f);
    }
}
void snap(const TLFrame* f) {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::filesystem::path dir = std::filesystem::path(exe).parent_path() / L"out" / L"snaps";
    std::error_code e;
    std::filesystem::create_directories(dir, e);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[32];
    swprintf(name, 32, L"%04d%02d%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    if (FILE* o = _wfopen((dir / (std::wstring(name) + L"_frame.bin")).c_str(), L"wb")) {
        int head[5] = {0x46425053, 1, f->nverts, f->nidx, f->nbatches};
        std::fwrite(head, 4, 5, o);
        std::fwrite(f->verts, sizeof(TLVert), (size_t)f->nverts, o);
        std::fwrite(f->idx, 4, (size_t)f->nidx, o);
        std::fwrite(f->batches, sizeof(TLBatch), (size_t)f->nbatches, o);
        for (int i = 0; i < f->nbatches; i++) {
            int slot = f->batches[i].tex;
            uint64_t h = slot > 0 && slot < SLOTS ? g_slot_hash[slot] : 0;
            std::fwrite(&h, 8, 1, o);
        }
        float sun[44];
        if (vkp_sun_now(sun)) {
            std::fwrite("SUN1", 4, 1, o);
            std::fwrite(sun, 4, 44, o);
        }
        std::fclose(o);
    }
    g_snap_bmp = (dir / (std::wstring(name) + L"_game.bmp")).wstring();
    vkp_read_next(snap_bmp);
    std::printf("F9: out/snaps/%ls_frame.bin and _game.bmp\n", name);
}

void back_pixels(const Surface& back) {
    TLPixels p = back.view();
    g_pixels.resize((size_t)p.w * p.h);
    tl_pixels(&p, g_pixels.data());
    for (unsigned& x : g_pixels) x &= 0xffffff;
}

// For the tests: the page is a picture once most of it is not black and it has the
// colours of one (the main menu: 4,502 of them). Up to 10 s of black ones
bool g_test;
void test_picture() {
    static int black;
    std::vector<unsigned> colours = g_pixels;
    size_t lit = 0;
    for (unsigned x : colours) lit += x != 0;
    std::sort(colours.begin(), colours.end());
    size_t n = std::unique(colours.begin(), colours.end()) - colours.begin();
    if (lit > g_pixels.size() / 2 && n > 1000)
        throw GuestStop(true, "the game shows a picture: " + std::to_string(n) + " colours");
    if (++black > 600) throw GuestStop(false, "the game shows no picture");
}

// The game's settings that SPB.ini's [GRAPHICS] gives (read by 0x464920):
// 0x2000 is USE_16x9, looked at for each race frame (0x475900)
constexpr uint32_t GAME_GRAPHICS = 0x005f4690, GAME_16X9 = 0x2000;
// How far the game draws, 16.16 metres, from SPB.ini's VisibilityRange (0 to 3: 280, 370, 580 and
// 1000 m, 0x46b720). A race takes it into its view (0x47b340) and the renderer leaves out each polygon
// past it (0x1000cfc7), but not the sky: with less than the most, Nevada's cliffs are missing across the
// lake and what is behind them is not drawn, so the frame before stays there (Nico SB #28). Our menus
// do not have it, so the enhanced edition always draws as far as the game can
constexpr uint32_t GAME_RANGE = 0x004bc938, FARTHEST = 1000u << 16;
std::atomic<int> g_wide{-1};
std::atomic<float> g_widest{16.0f / 9.0f};      // d3d_shape's
std::atomic<bool> g_hud_43, g_hud_square;
std::atomic<float> g_hud_size{1};
std::atomic<int> g_max_fps;                     // d3d_frame_rate's

// MAX FPS: each picture no sooner than 1/max after the one before (Sega Rally 2 Native's
// MAX FPS). The game's own clock (0x477fa0) measures how long each frame took, so the race
// goes at its pace whatever this is; it never goes above 120 a second (it Sleeps there first)
void pace() {
    int fps = g_max_fps;
    if (fps <= 0) return;
    static LARGE_INTEGER freq, next;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    long long period = freq.QuadPart / fps;
    if (now.QuadPart < next.QuadPart) {
        long long ms = (next.QuadPart - now.QuadPart) * 1000 / freq.QuadPart;
        if (ms > 1) Sleep((DWORD)(ms - 1));
        do QueryPerformanceCounter(&now); while (now.QuadPart < next.QuadPart);
    }
    next.QuadPart = std::max(next.QuadPart + period, now.QuadPart);
}

// ---- the menus' mouse pointer over their 3D ---------------------------------------------------
// menu.dll draws its pointer into its 2D page, the last thing of the page (Menu_PreparePage,
// 0x1002d3c0), and the selection screens draw their car and their track over that page, so in 1998
// the pointer went behind them (Sergi, 2026-12-13). The pointer as it was drawn (guest_modules.cpp)
// goes over the frame's polygons too, the same pixels at the same place; where nothing is over the
// page it is the page's own already
struct PageCursor {
    std::vector<unsigned> argb;
    int x = 0, y = 0, w = 0, h = 0;     // in the 640x480 page; w 0: none
    int age = 1 << 20;                  // pictures since menu.dll last made its page
    int slot = 0;                       // its texture in the renderer
    bool sent = false;                  // ... has these pixels
};
PageCursor g_cursor;
std::atomic<bool> g_cursor_top{true};
constexpr float PAGE_W = 640, PAGE_H = 480;

void cursor_over(const Surface& back) {
    // A page not made again for a picture or two is not shown any more: a race has none
    if (g_cursor.age++ > 2 || !g_cursor_top || g_cursor.w <= 0 || !tl_frame_indices()) return;
    if (!g_cursor.slot) {
        if (g_free.empty()) return;
        g_cursor.slot = g_free.back();
        g_free.pop_back();
        g_slot_hash[g_cursor.slot] = 0;
    }
    if (!g_cursor.sent) {
        std::lock_guard<std::recursive_mutex> lock(video_lock());
        vkp_texture(g_cursor.slot, g_cursor.w, g_cursor.h, g_cursor.argb.data());
        g_cursor.sent = true;
    }
    // the page is copied to the back buffer whole (_AffichePageEcran@32, 0, 0, 640, 480)
    const float sx = back.w / PAGE_W, sy = back.h / PAGE_H;
    const float x0 = g_cursor.x * sx, y0 = g_cursor.y * sy;
    const float x1 = (g_cursor.x + g_cursor.w) * sx, y1 = (g_cursor.y + g_cursor.h) * sy;
    const TLVert corners[4] = {
        {x0, y0, 0, 1, 0xffffffffu, 0, 0, 0}, {x1, y0, 0, 1, 0xffffffffu, 0, 1, 0},
        {x1, y1, 0, 1, 0xffffffffu, 0, 1, 1}, {x0, y1, 0, 1, 0xffffffffu, 0, 0, 1},
    };
    tl_frame_over(corners, g_cursor.slot);
}

}  // namespace

void d3d_test_picture() { g_test = true; }
void d3d_wide(int on) { g_wide = on; }
void d3d_frame_rate(int max_fps) { g_max_fps = max_fps; }
void d3d_shape(float widest, bool hud_43, bool hud_square, float hud_size) {
    g_widest = widest, g_hud_43 = hud_43, g_hud_square = hud_square, g_hud_size = hud_size;
}
void d3d_page(bool written) { g_page = written; }
void d3d_cursor_on_top(bool on) { g_cursor_top = on; }
void d3d_page_cursor(const unsigned* argb, int x, int y, int w, int h) {
    PageCursor& k = g_cursor;
    k.age = 0;
    if (!argb || w <= 0 || h <= 0) { k.w = 0; return; }
    size_t n = (size_t)w * h;
    if (k.w == w && k.h == h && std::equal(argb, argb + n, k.argb.begin())) { k.x = x, k.y = y; return; }
    k.argb.assign(argb, argb + n);
    k.x = x, k.y = y, k.w = w, k.h = h;
    k.sent = false;
}
void d3d_forget(Surface& s) { drop_slot(s); }

// The window's title, once a second, as Sega Rally 2 Native's: pictures a second, the game's
// frame, its polygons, and where the time went in ms a picture: the game (between pictures),
// drawing (ours, here), and waiting for the GPU and the screen (VSYNC). MAX FPS's own waits
// count in none of them
double seconds_now() {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}
struct TitleStats {
    double from = 0, left = 0;                  // this second's start; when the last picture was done
    double game = 0, draw = 0, wait = 0;
    int pictures = 0, polygons = 0;
};
TitleStats g_title;

void title_stats(double in, double paced, double out, int polygons) {
    TitleStats& s = g_title;
    if (s.from == 0) {                          // (the first picture starts the count)
        vkp_take_waited();
        s.from = s.left = out;
        return;
    }
    s.game += in - s.left;
    double waited = vkp_take_waited();
    s.wait += waited;
    s.draw += std::max(0.0, out - paced - waited);
    s.pictures++;
    if (polygons >= 0) s.polygons = polygons;
    s.left = out;
    if (out - s.from < 1) return;
    double per = 1000.0 / s.pictures;
    char title[256];
    std::snprintf(title, sizeof title,
                  "Speed Busters Native by snicolast - %d Hz display - frame %u - %d polygons | ms/frame: game %.1f, render %.1f, GPU %.1f",
                  (int)(s.pictures / (out - s.from)), g_frame, s.polygons, s.game * per, s.draw * per, s.wait * per);
    // (the window's thread may be waiting for this one: never longer than a moment)
    SendMessageTimeoutA(window_handle(), WM_SETTEXT, 0, (LPARAM)title, SMTO_ABORTIFHUNG, 50, nullptr);
    s = TitleStats{};
    s.from = s.left = seconds_now();
}

void d3d_snap() { g_snap = true; }

void d3d_present(const Surface& back) {
    guest_check_stop();
    double in = seconds_now();
    pace();
    double paced = seconds_now();
    vulkan();
    if (int wide = g_wide; wide >= 0) {     // (not 1998 ORIGINAL: as its SPB.ini says)
        WR32(GAME_GRAPHICS, wide ? RD32(GAME_GRAPHICS) | GAME_16X9 : RD32(GAME_GRAPHICS) & ~GAME_16X9);
        WR32(GAME_RANGE, FARTHEST);
    }
    modules_track_finish(true);
    modules_hud_place();
    cursor_over(back);
    tl_frame_order_skids();
    const TLFrame* f = tl_frame_take();
    if (g_page) back_pixels(back);
    bool out = dump_path() && g_frame % 30 == 0;
    // LOADING stays until the game shows something: its first pages are black
    bool blank = !f && (!g_page || (menu_loading() && std::all_of(g_pixels.begin(), g_pixels.end(), [](unsigned x) { return !x; })));
    if (!blank) blank = menu_hides(!f && game_main_page());
    if (!blank) menu_loading_end();
    if (IsIconic(window_handle()) || blank) {
        Sleep(16);                                      // nothing to show, and nothing to wait for
    } else if (std::lock_guard<std::recursive_mutex> lock(video_lock()); menu_notice(), f) {
        if (out) vkp_read_next(dump_drawn);
        else if (g_snap.exchange(false)) snap(f);
        // the game's 16:9: the band of the frame it is drawn in, as wide as the view it was given;
        // the next ones' as wide as the window, between 4:3 and d3d_shape's widest (Sega Rally 2 Native's: ASPECT is a most)
        RECT r{};
        GetClientRect(window_handle(), &r);
        float window = r.bottom > 0 ? (float)r.right / r.bottom : 16.0f / 9.0f;
        modules_view_shape(std::clamp(window, 4.0f / 3.0f, std::max((float)g_widest, 16.0f / 9.0f)), g_hud_43, g_hud_square, g_hud_size);
        if (float a = modules_view_wide()) {
            float band = a > 16.0f / 9.0f ? back.w * 0.5625f : std::min((float)back.h, back.w / a);
            g_drawn[0] = 0, g_drawn[2] = band * a;
            g_drawn[1] = (back.h - band) * 0.5f, g_drawn[3] = (back.h + band) * 0.5f;
        } else {
            g_drawn[0] = g_drawn[1] = g_drawn[2] = g_drawn[3] = 0;
        }
        vkp_set_view(g_drawn[0], g_drawn[1], g_drawn[2], g_drawn[3]);
        vkp_present_tl(f, back.w, back.h, g_page ? g_pixels.data() : nullptr);
        g_page = false;                                 // from here on it would be under the polygons
    } else {
        if (out) dump(back.w, back.h, g_pixels.data());
        vkp_present(g_pixels.data(), back.w, back.h, back.w);
    }
    if (g_test) test_picture();
    title_stats(in, paced, seconds_now(), f ? f->nidx / 3 : -1);
    tl_frame_reset();
    g_free.insert(g_free.end(), g_after.begin(), g_after.end());
    g_after.clear();
    g_frame++;
    menus_work();
}

namespace {

// ---- the device -------------------------------------------------------------------------------
// What the card can do: D3DDEVICEDESC, all of it; the first 204 bytes are DirectX 5's
const uint32_t HAL[63] = {
    0x000000fc, 0x000001e3, 0x00000002, 0x021bbef1, 0x00000008, 0x00000001, 0x00000001, 0x00000010,
    0x00000007, 0x00000001, 0x00000008, 0x00000038, 0x00000272, 0x003379b1, 0x000000ff, 0x00001fff,
    0x00001fff, 0x000000ff, 0x000c528f, 0x00000ccd, 0x0303073f, 0x000000cf, 0x0000001f, 0x00000000,
    0x00000000, 0x00000038, 0x00000272, 0x003379b1, 0x000000ff, 0x00001fff, 0x00001fff, 0x000000ff,
    0x000c528f, 0x00000ccd, 0x0303073f, 0x000000cf, 0x0000001f, 0x00000000, 0x00000000, 0x00000d00,
    0x00000600, 0x00000000, 0x0000fffe, 0x00000001, 0x00000001, 0x00004000, 0x00004000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00002000, 0x00004000, 0x00000010, 0xccbebc20, 0xccbebc20,
    0x4cbebc20, 0x4cbebc20, 0x00000000, 0x000001ff, 0x00180008, 0x03feffff, 0x00080008,
};
constexpr uint32_t DESC5 = 204;

void put_caps(uint32_t p, uint32_t size) {
    std::memcpy(ptr(p), HAL, size);
    WR32(p, size);
}

void Device_GetCaps(Ctx* c) {
    // (this, the card's D3DDEVICEDESC, the emulation's): each with its size
    for (int i = 1; i <= 2; i++) {
        uint32_t p = ARG(i), size = p ? RD32(p) : 0;
        if (!p) continue;
        if (size < 4 || size > sizeof HAL) { c->eax = DDERR_INVALIDPARAMS_; return; }
        std::memset(ptr(p + 4), 0, size - 4);
        if (i == 1) put_caps(p, size);
    }
    c->eax = DD_OK_;
}
void Device_EnumTextureFormats(Ctx* c) {
    // (this, callback(DDSURFACEDESC, context), context). In Windows' order, which decides
    // what the game takes for each of its kinds (0x1000f660); none with a palette
    static const uint32_t FORMATS[][6] = {          // flags, bits, red, green, blue, alpha
        {0x40, 16, 0x7c00, 0x3e0, 0x1f, 0},
        {0x41, 16, 0x7c00, 0x3e0, 0x1f, 0x8000},
        {0x41, 16, 0xf00, 0xf0, 0xf, 0xf000},
        {0x40, 16, 0xf800, 0x7e0, 0x1f, 0},
        {0x40, 32, 0xff0000, 0xff00, 0xff, 0},
        {0x41, 32, 0xff0000, 0xff00, 0xff, 0xff000000},
    };
    uint32_t callback = ARG(1), context = ARG(2), d = guest_malloc(108, true);
    for (auto& f : FORMATS) {
        std::memset(ptr(d), 0, 108);
        WR32(d, 108);
        WR32(d + 4, 0x1001);                        // it has caps and a pixel format
        WR32(d + 72, 32);
        WR32(d + 76, f[0]);
        for (int i = 1; i < 6; i++) WR32(d + 80 + 4 * i, f[i]);
        WR32(d + 104, 0x1000);                      // DDSCAPS_TEXTURE
        if (!guest_call(c, callback, {d, context})) break;
    }
    guest_free(d);
    c->eax = DD_OK_;
}
void Device_SetRenderState(Ctx* c) {
    tl_frame_state(ARG(1), ARG(2));
    c->eax = DD_OK_;
}

void draw(uint32_t primitive, uint32_t kind, uint32_t verts, uint32_t nverts, uint32_t idx, uint32_t nidx) {
    if (kind != 3) throw GuestStop(false, "vertices that are not D3DTLVERTEX are not implemented");
    if (primitive < 4) throw GuestStop(false, "points and lines are not implemented");
    TLTexture t = texture_now();
    // SUN SHADOWS: the track's own polygons cast nothing, our copy of the track does (guest_modules.cpp)
    const bool track = modules_polygon_track();
    unsigned from = tl_frame_indices();
    const bool car = modules_polygon_car();
    if (track) tl_frame_no_cast(1);
    if (car) tl_frame_car(1);
    tl_frame_draw(primitive, ptr<const TLVert>(verts), nverts, ptr<const unsigned short>(idx), nidx, &t);
    if (track) tl_frame_no_cast(0);
    if (car) tl_frame_car(0);
    const TLFrame* f = tl_frame_take();
    if (f && (unsigned)f->nidx > from) {
        const TLBatch& b = f->batches[f->nbatches - 1];
        modules_polygon_states(b.key, b.flags, b.aref, b.tex > 0 && b.tex < SLOTS ? g_slot_hash[b.tex] : 0);
    }
}
}  // namespace

uint64_t d3d_texture_picture(uint32_t handle, bool* alpha) {
    TLTexture t = texture_of(handle);
    *alpha = t.has_alpha != 0;
    return t.slot > 0 && t.slot < SLOTS ? g_slot_hash[t.slot] : 0;
}

void d3d_world_cast(const void* verts, unsigned n, unsigned key, unsigned flags, float aref, uint64_t tex) {
    TLBatch b{};
    if (tex) {
        auto it = g_hash_slot.find(tex);
        if (it == g_hash_slot.end() || g_slot_hash[it->second] != tex) return;
        b.tex = it->second;
    }
    b.key = key, b.flags = flags, b.aref = aref;
    tl_frame_cast((const TLVert*)verts, n, &b);
}

namespace {
void Device_DrawPrimitive(Ctx* c) {
    // (this, primitive, kind of vertex, vertices, how many, flags)
    draw(ARG(1), ARG(2), ARG(3), ARG(4), 0, 0);
    c->eax = DD_OK_;
}
void Device_DrawIndexedPrimitive(Ctx* c) {
    // (this, primitive, kind of vertex, vertices, how many, indices, how many, flags)
    draw(ARG(1), ARG(2), ARG(3), ARG(4), ARG(5), ARG(6));
    c->eax = DD_OK_;
}

// What the states are before the game sets any (D3DRENDERSTATETYPE, value)
void first_states() {
    static const uint32_t STATES[][2] = {
        {1, 0}, {2, 0}, {3, 1}, {4, 0}, {5, 0}, {7, 1}, {8, 3}, {9, 2}, {14, 1}, {15, 0}, {16, 1}, {17, 1}, {18, 1},
        {19, 2}, {20, 1}, {21, 2}, {22, 3}, {23, 4}, {24, 0}, {25, 8}, {26, 0}, {27, 0}, {28, 0}, {29, 1}, {30, 0},
        {33, 0}, {34, 0}, {35, 0}, {36, 0}, {37, 0x3f800000}, {38, 0x3f800000}, {39, 0}, {40, 0}, {41, 0}, {44, 1},
        {45, 1}, {46, 0}, {47, 0},
    };
    for (auto& s : STATES) tl_frame_state(s[0], s[1]);
}

uint32_t g_back;                    // the surface the device draws in: there is one of each

void Direct3D_CreateDevice(Ctx* c) {
    // (this, which, the back buffer, where it goes)
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, nullptr}, {"AddRef", 1, com_AddRef}, {"Release", 1, com_Release}, {"GetCaps", 3, Device_GetCaps},
        {"SwapTextureHandles", 3, nullptr}, {"GetStats", 2, nullptr}, {"AddViewport", 2, com_ok},
        {"DeleteViewport", 2, com_ok}, {"NextViewport", 4, nullptr}, {"EnumTextureFormats", 3, Device_EnumTextureFormats},
        {"BeginScene", 1, com_ok}, {"EndScene", 1, com_ok}, {"GetDirect3D", 2, nullptr}, {"SetCurrentViewport", 2, com_ok},
        {"GetCurrentViewport", 2, nullptr}, {"SetRenderTarget", 3, nullptr}, {"GetRenderTarget", 2, nullptr},
        {"Begin", 4, nullptr}, {"BeginIndexed", 6, nullptr}, {"Vertex", 2, nullptr}, {"Index", 2, nullptr},
        {"End", 2, nullptr}, {"GetRenderState", 3, nullptr}, {"SetRenderState", 3, Device_SetRenderState},
        {"GetLightState", 3, nullptr}, {"SetLightState", 3, nullptr}, {"SetTransform", 3, nullptr},
        {"GetTransform", 3, nullptr}, {"MultiplyTransform", 3, nullptr}, {"DrawPrimitive", 6, Device_DrawPrimitive},
        {"DrawIndexedPrimitive", 8, Device_DrawIndexedPrimitive}, {"SetClipStatus", 2, com_ok}, {"GetClipStatus", 2, nullptr},
    };
    vulkan();
    first_states();
    g_back = RD32(ARG(2) + 8);
    WR32(ARG(3), new_object("IDirect3DDevice2", METHODS, &table));
    c->eax = DD_OK_;
}

// ---- the viewport and its background -------------------------------------------------------------
void Viewport_Clear(Ctx* c) {
    // (this, how many, rectangles, what: 1 the picture, 2 the depth buffer). The game gives one,
    // all of it (0x1004e840). The background is a material it leaves black (0x10007390)
    uint32_t what = ARG(3);
    if (what & 2) tl_frame_clear_z();
    if (what & 1) {
        Surface* back = surface_get(g_back);
        if (back && back->pixels) {
            std::memset(ptr(back->pixels), 0, (size_t)back->pitch * back->h);
            tl_frame_reset();                       // whatever there was is under it
            modules_track_finish(false);
            modules_hud_forget();
            d3d_page(true);
        }
    }
    c->eax = DD_OK_;
}

void Direct3D_CreateViewport(Ctx* c) {
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, nullptr}, {"AddRef", 1, com_AddRef}, {"Release", 1, com_Release}, {"Initialize", 2, nullptr},
        {"GetViewport", 2, nullptr}, {"SetViewport", 2, com_ok}, {"TransformVertices", 5, nullptr},
        {"LightElements", 3, nullptr}, {"SetBackground", 2, com_ok}, {"GetBackground", 3, nullptr},
        {"SetBackgroundDepth", 2, nullptr}, {"GetBackgroundDepth", 3, nullptr}, {"Clear", 4, Viewport_Clear},
        {"AddLight", 2, nullptr}, {"DeleteLight", 2, nullptr}, {"NextLight", 4, nullptr},
        {"GetViewport2", 2, nullptr}, {"SetViewport2", 2, com_ok},
    };
    WR32(ARG(1), new_object("IDirect3DViewport2", METHODS, &table));
    c->eax = DD_OK_;
}
void Material_SetMaterial(Ctx* c) {
    // (this, D3DMATERIAL): the background's colour is the diffuse one
    if (RD32(ARG(1) + 4) || RD32(ARG(1) + 8) || RD32(ARG(1) + 12))
        throw GuestStop(false, "a background that is not black is not implemented");
    c->eax = DD_OK_;
}
void Material_GetHandle(Ctx* c) {
    WR32(ARG(2), 1);
    c->eax = DD_OK_;
}
void Direct3D_CreateMaterial(Ctx* c) {
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, nullptr}, {"AddRef", 1, com_AddRef}, {"Release", 1, com_Release},
        {"SetMaterial", 2, Material_SetMaterial}, {"GetMaterial", 2, nullptr}, {"GetHandle", 3, Material_GetHandle},
    };
    WR32(ARG(1), new_object("IDirect3DMaterial2", METHODS, &table));
    c->eax = DD_OK_;
}

void Direct3D_EnumDevices(Ctx* c) {
    // (this, callback(guid, description, name, card's D3DDEVICEDESC, emulation's, context), context)
    static const uint8_t GUID_HAL[16] = {0xe0, 0x3d, 0xe6, 0x84, 0xaa, 0x46, 0xcf, 0x11, 0x81, 0x6f, 0, 0, 0xc0, 0x20, 0x15, 0x6e};
    uint32_t callback = ARG(1), context = ARG(2);
    uint32_t guid = guest_malloc(16, false), hal = guest_malloc(DESC5, true), hel = guest_malloc(DESC5, true);
    uint32_t name = guest_strdup("Direct3D HAL"), what = guest_strdup("Speed Busters Native");
    std::memcpy(ptr(guid), GUID_HAL, 16);
    put_caps(hal, DESC5);
    WR32(hel, DESC5);
    guest_call(c, callback, {guid, what, name, hal, hel, context});
    for (uint32_t p : {guid, hal, hel, name, what}) guest_free(p);
    c->eax = DD_OK_;
}

}  // namespace

uint32_t new_direct3d2() {
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, nullptr}, {"AddRef", 1, com_AddRef}, {"Release", 1, com_Release},
        {"EnumDevices", 3, Direct3D_EnumDevices}, {"CreateLight", 3, nullptr}, {"CreateMaterial", 3, Direct3D_CreateMaterial},
        {"CreateViewport", 3, Direct3D_CreateViewport}, {"FindDevice", 3, nullptr}, {"CreateDevice", 4, Direct3D_CreateDevice},
    };
    return new_object("IDirect3D2", METHODS, &table);
}

}  // namespace spb
