// The game's modules in the guest's memory (guest.h): the exe, and the DLLs
// it loads that are translated with it (build.bat). Loading one is what
// Windows does: its sections at their addresses, the addresses in it moved
// when it is not at its own base, its imports bound, its DllMain called.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include "tl_frame.h"
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "game_files.h"
#include "guest.h"
#include "guest_internal.h"
#include "stats.h"
#include "winapi.h"

// What tools/x86recomp.py generated for each (build/gen)
extern "C" {
extern const RecompEntry g_recomp_menu_table[], g_recomp_renderd3d5_table[], g_recomp_wavx2bvr_table[],
    g_recomp_apmp5bvr_table[];
extern const uint32_t g_recomp_menu_base, g_recomp_renderd3d5_base, g_recomp_wavx2bvr_base, g_recomp_apmp5bvr_base;
extern uint32_t g_recomp_menu_rb, g_recomp_renderd3d5_rb, g_recomp_wavx2bvr_rb, g_recomp_apmp5bvr_rb;
}

namespace spb {
namespace {

// The modules we have the code of, and where each goes: always the same
// addresses, so a run can be compared with another (the renderer of 1998 even
// computes with the one of a table of its own, docs/render_abi.md)
struct Translated {
    const char* file;
    const RecompEntry* table;
    const uint32_t* own_base;
    uint32_t* rb;               // how far from its own base: the code adds it
    uint32_t at;
} const TRANSLATED[] = {
    {"SPEEDBUSTERS.EXE", g_recomp_table, &g_recomp_base, &g_rb, 0x00400000},
    {"MENU.DLL", g_recomp_menu_table, &g_recomp_menu_base, &g_recomp_menu_rb, 0x10000000},
    {"RENDERD3D5.DLL", g_recomp_renderd3d5_table, &g_recomp_renderd3d5_base, &g_recomp_renderd3d5_rb, 0x11000000},
    // the sound: samples through DirectSound, and ADPCM (APMmxBVR.dll is the same with MMX)
    {"WAVX2BVR.DLL", g_recomp_wavx2bvr_table, &g_recomp_wavx2bvr_base, &g_recomp_wavx2bvr_rb, 0x12000000},
    {"APMP5BVR.DLL", g_recomp_apmp5bvr_table, &g_recomp_apmp5bvr_base, &g_recomp_apmp5bvr_rb, 0x13000000},
};

// _fn_vCalculNormalesPyramideVisionDll@8 of the renderer: the four side planes of
// the view, which the original gets wrong (docs/render_abi.md, "The view's planes").
// The game leaves out what is outside one of them, so they are zero, as the 32-bit
// build has them (oracle/render_proxy.c): nothing is outside a side.
// SPB_ORIG_PLANES=1 keeps the original's.
constexpr uint32_t PLANES = 0x1000b570;     // at the renderer's own base
RecompFn g_planes;

// _Affichage3D@28 of the renderer: a view drawn (its settings to _SetRenderState@4, 0x10003060,
// then its polygons). Bit 0x800 of the view's first word is the game's 16:9 (SPB.ini's USE_16x9,
// the exe's 0x5f4690 & 0x2000, at 0x475900): the view drawn 16:9 between black bars in the 4:3
// frame, its height cut to its width x 0.5625 across the middle (the 0x800 branch; 0.5625 at
// 0x100120c0), for a television that zooms in on it. Noted for d3d_present, which then shows
// only that band. Wider (modules_view_shape): the screen's view is given as many more pixels
// across, from 0 (the renderer clips to its centre x times two, whatever its left), and the cut
// that keeps the band as high; the projection is the same, so more is seen at the sides.
// Narrower (16:10 and down to 4:3, as Sega Rally 2 Native's ASPECT is a most and a narrower window
// is filled): the same width and a higher band, so more is seen above and below; the game puts
// the HUD's top and bottom at the band's edges itself (it is drawn from the view the cut leaves)
constexpr uint32_t VIEW = 0x10003400, VIEW_BAND = 0x100120c0;  // (the cut: a double)
RecompFn g_view;
std::atomic<float> g_view_wide, g_view_shape{16.0f / 9.0f};
float g_hud_across, g_hud_frame;            // the screen's 16:9 view this frame: its pixels across (0: none), the frame's
float g_hud_top, g_hud_bottom;              // and its band's top and bottom in the frame, the HUD's edges
std::atomic<float> g_hud_size{1};           // HUD SIZE: the HUD this many times as large (1: the game's)
std::atomic<bool> g_hud_43;                 // HUD POSITION 4:3
std::atomic<bool> g_hud_square;             // the HUD as narrow as the game makes it low (not 1998 ORIGINAL)
float g_hud_k = 1;                          // this frame's: its band's height over the frame's
uint32_t g_view_delta;
extern "C" void vkp_set_lens(float cx, float cy, float f);    // vk_present.h
extern "C" void vkp_set_world(const float axes[9]);
extern "C" void vkp_set_track_sun(float azimuth, float elevation);

// The game's camera, for the light of our own (vk_present's view space): SECTORS_DRAW's argument
// (where it is in the world, x, y and z, 16.16 metres, then its three rows, x to the right, y up and z
// ahead, 16.16), the world's x, y and z (up) as columns, with the camera's z ahead and ours behind,
// and its x the other way round from the screen's (else the sun turned against the camera, twice as
// far round the world, Sergi 2026-12-10). Publish the camera and lens together in SECTORS_DRAW:
// the first grid frame is presented before the next view, while the last lens was the menu's.
uint32_t g_view_frame;                      // the screen's views
std::atomic<bool> g_shadows;                // SUN SHADOWS
bool g_whole_view;

void view_drawn(Ctx* c);
// The screen's view: after it, the lens _SetRenderState@4 set for it (the frame's point straight
// ahead, 0x100ac690 and 0x100ac698, doubles; the focal length, 0x100ac6c4, 16.16; test PC, 2026-12-10, 640x480:
// 320.5, 240.5 and 250.3) for vk_present's view space
constexpr uint32_t LENS_CX = 0x100ac690, LENS_CY = 0x100ac698, LENS_F = 0x100ac6c4;
void view_noted(Ctx* c) {
    uint32_t view = RD32(c->esp + 4);
    bool whole = view && (RD32(view) & 2) && RD32(view + 16) == 0 && RD32(view + 20) == 0 &&
                 RD32(view + 24) == RD32(view + 8) && RD32(view + 28) == RD32(view + 12);
    if (whole) ++g_view_frame;
    g_whole_view = whole;
    view_drawn(c);
    if (!whole) return;
    double cx, cy;
    std::memcpy(&cx, g_guest + LENS_CX + g_view_delta, 8);
    std::memcpy(&cy, g_guest + LENS_CY + g_view_delta, 8);
    vkp_set_lens((float)cx, (float)cy, (float)(int32_t)RD32(LENS_F + g_view_delta) / 65536.0f);
}
void view_drawn(Ctx* c) {
    uint32_t view = RD32(c->esp + 4);       // the argument, above the return address
    if (!view) return g_view(c);
    uint32_t x0 = RD32(view + 16), y0 = RD32(view + 20), x1 = RD32(view + 24), y1 = RD32(view + 28);
    // the screen's view (bit 2, all of it), not a mirror's
    bool whole = (RD32(view) & 2) && x0 == 0 && y0 == 0 && x1 == RD32(view + 8) && y1 == RD32(view + 12);
    if (!(RD32(view) & 0x800)) {            // 4:3: the HUD in the whole frame (for HUD SIZE)
        if (whole) g_hud_across = g_hud_frame = (float)x1, g_hud_k = 1, g_hud_top = 0, g_hud_bottom = (float)y1;
        return g_view(c);
    }
    float a = g_view_shape;
    if (!whole || std::abs(a - 16.0f / 9.0f) < 0.01f) {
        if (whole) {
            g_view_wide = 16.0f / 9.0f, g_hud_across = g_hud_frame = (float)x1, g_hud_k = 0.75f;
            g_hud_top = (y1 - x1 * 0.5625f) * 0.5f, g_hud_bottom = g_hud_top + x1 * 0.5625f;
        }
        return g_view(c);
    }
    g_view_wide = a;
    float band = a > 16.0f / 9.0f ? x1 * 0.5625f : std::min((float)y1, x1 / a), across = band * a;
    g_hud_across = across, g_hud_frame = (float)x1, g_hud_k = y1 > 0 ? band / y1 : 1;
    g_hud_top = (y1 - band) * 0.5f, g_hud_bottom = g_hud_top + band;
    double cut = band / across, was;
    std::memcpy(&was, g_guest + VIEW_BAND + g_view_delta, 8);
    std::memcpy(g_guest + VIEW_BAND + g_view_delta, &cut, 8);
    WR32(view + 24, (uint32_t)(int)(across + 0.5f));
    g_view(c);
    WR32(view + 24, x1);
    std::memcpy(g_guest + VIEW_BAND + g_view_delta, &was, 8);
}

// SUN SHADOWS: the track casts its shadows from itself, as it is in memory, not from what the game
// draws of it. The game draws only what its camera sees: the groups of the scenery its sector lists,
// and of those the objects in the camera's view (FUN_0044afa0), each cut to the screen and turned
// away when it faces away. Shadows cast from that came and went with the camera (a palm off the left
// of the screen took its shadow on the sand with it, Sergi's video, 2026-12-11), and a copy of the
// world kept from what the game drew (PR 90 and what came after it) needed a patch for each of its
// own mistakes: the coarser sand of a sector further off, the sea's waves, the sky (Sergi,
// 2026-12-11, "lo que no quiero son parches tras parches"). So, as Sega Rally 2 Native does, the
// shadow map is drawn from the track itself.
//
// The track is the game's nodes (0x70 bytes each from 0x5b90c4, 0x5b90c8 of them): their flags (+0:
// 0 a sector, 0x400 an object a sector lists, and other bits; with a bit of the low byte the sky,
// the ground under the track, the hills round it, their reflections, which cast nothing), their box (+0x14 to +0x28, the lowest and highest x, y and z, 16.16 metres), their object
// (+4) and pieces (+0x10, 0x118 bytes each, +0xc of them), and a sector's list of the nodes it sees
// (+0x34, 8 bytes each: the node and its number, +0x2c of them), which the game draws from it
// (FUN_00449500, from the sector of the car the camera is on: 0x63c580 + 0xddc a car, the car at
// 0x6381a8). An object (FUN_00446080 draws it) has its vertices (+0x24 how many, +0x34: x, y and z,
// 16.16 metres, in the world for the track's: at 0, not turned, +0xd4 and +0x7c), its triangles
// (+0x26, +0x3c: 28 bytes each, their flags at +0x10 and corners at +0x14, two shorts, and +0x18) and
// its quadrilaterals (+0x28, +0x40: 36 bytes, flags +0xc, corners +0x14, four shorts). A face's flags:
// 8 drawn, 7 how (4: its texture's coordinates follow its material), 0x10 colour key, 0x20 blended,
// 0x60000 the texture wrapped; its material at +0xc (+0x10 a quadrilateral's), or with 4 a pointer to
// it and then each corner's u and v (floats). The renderer draws it with FUN_1000c0a0 (the corners,
// their count, the face's flags, its material), and our copy of the track (the same vertices: to
// within a few millimetres of the game's projected ones, test PC, California, 2026-12-11) is drawn with
// the states the renderer drew that material with (track_check: unless it moves). Each frame the shadow map has the sector's own
// and the nodes it lists, as the game draws them from there: the versions further off (California's
// Start57av and Start57ba beside Start57) are in the lists of the sectors further away, and with
// each sector's list alone no face of the track is there twice in another version (California: 1563
// faces were, with all of them). The track's own polygons, which the game draws, cast nothing.
//
// What moves casts whole too, not only the part of it on the screen (the bridge of Nevada, a part of
// the UFO's crash, lost its shadow on the road as you drove up to it, Sergi, 2026-12-25). The track's
// (the sea's waves) is read again each frame. The rest the game draws with OBJECT_DRAW in SECTORS_DRAW:
// the animated scenes (0x5be8d0, 0x14c bytes each, 0x5be8c8 of them; FUN_0044fa00 puts each part's
// object on the stack, placed as it is in this frame) and what a car can knock down (0x66cc54). It asks
// for each of them wherever the camera looks, and OBJECT_DRAW itself leaves out those out of the view,
// so each one is read there, before that (object_drawn). An object's vertices are turned by its rows
// (+0x7c, 16.16) and moved (+0xd4), as FUN_0044ae20 does. The cars are drawn by another (FUN_00446260),
// and cast as the game draws them
constexpr uint32_t SECTORS_DRAW = 0x00474ea0, OBJECT_DRAW = 0x00446080, NODES = 0x005b90c4, NODE_COUNT = 0x005b90c8,
                   SECTOR_OF = 0x0063c580, SECTOR_CAR = 0xddc, VIEWED_CAR = 0x006381a8;
constexpr uint32_t NODE_SIZE = 0x70, NODE_OBJECT = 0x400, OBJECT_SIZE = 0x118;
constexpr uint32_t FACE_STATES = 0xe00f7;   // the flags a face's states depend on (FUN_1000c0a0, FUN_10008f10)
struct TrackCorner { float p[3], u, v; };
struct TrackFace { TrackCorner c[3]; uint32_t material, flags; bool clamp; };
struct TrackNode {
    float lo[3], hi[3];
    std::vector<TrackFace> faces;           // its objects'
    std::vector<uint32_t> sees;             // a sector's: the nodes it lists
    std::vector<uint32_t> objects;
    uint64_t was = 0;                       // ... where they were and their vertices, when read (node_now)
    bool moves = false;                     // they are not where they were: read again each frame
};
std::vector<TrackNode> g_track;
uint32_t g_track_at[2];                     // NODES and NODE_COUNT when it was read
std::unordered_set<uint32_t> g_track_objects;   // the objects the game draws whose polygons cast nothing
struct FaceState { unsigned key, flags; float aref; uint64_t tex; };
std::unordered_map<uint64_t, FaceState> g_face_states;     // a material and its face's flags (FACE_STATES)
std::unordered_map<uint64_t, FaceState> g_like_states;     // ... a face's flags and its texture's alike (like_key)
std::unordered_map<uint64_t, FaceState> g_guessed_states;  // ... of a material not drawn yet
constexpr uint32_t DRAWING_LATER = 0x1019d334;   // RenderD3D5: set, blended polygons are drawn at once, not kept for after the scene
constexpr uint32_t TEXTURES = 0x100ac758, TEXTURE_SIZE = 0x2c, TEXTURE_COUNT = 0x100bcd28;
constexpr uint32_t TRACK_CHECK_EVERY = 15; // views: how often what stays where it is is checked
bool g_world_on;                            // in SECTORS_DRAW, with SUN SHADOWS in the screen's view
double g_eye[3], g_eye_rows[9], g_lens[3];  // the camera in the world, and the lens (cx, cy, f)
uint32_t g_object_now;                      // the object being drawn
bool g_whole_now;                           // ... it is in g_whole: its polygons cast nothing
std::vector<TrackFace> g_whole;             // the faces of what moves in this frame's world, whole
RecompFn g_sectors_draw, g_object_draw;

// where a node's objects are, how they are turned and their vertices
uint64_t node_now(const std::vector<uint32_t>& objects) {
    uint64_t h = 1469598103934665603ull;
    auto add = [&](uint32_t w) { h = (h ^ w) * 1099511628211ull; };
    for (uint32_t ob : objects) {
        for (int k = 0; k < 3; ++k) add(RD32(ob + 0xd4 + 4 * k));
        for (int k = 0; k < 9; ++k) add(RD32(ob + 0x7c + 4 * k));
        const int nv = (int16_t)RD16(ob + 0x24);
        for (uint32_t a = RD32(ob + 0x34), k = 0; a && (int)k < 3 * nv; ++k) add(RD32(a + 4 * k));
    }
    return h;
}
// an object's faces, in the world
void object_read(uint32_t ob, std::vector<TrackFace>& faces) {
    const int nv = (int16_t)RD16(ob + 0x24), nt = (int16_t)RD16(ob + 0x26), nq = (int16_t)RD16(ob + 0x28);
    const uint32_t vs = RD32(ob + 0x34), ts = RD32(ob + 0x3c), qs = RD32(ob + 0x40);
    if (nv <= 0 || !vs) return;
    auto fixed = [](uint32_t a) { return (int32_t)RD32(a) / 65536.0f; };
    float rows[9], at0[3];
    for (int k = 0; k < 9; ++k) rows[k] = fixed(ob + 0x7c + 4 * k);
    for (int j = 0; j < 3; ++j) at0[j] = fixed(ob + 0xd4 + 4 * j);
    auto face = [&](const uint32_t* at, int corners, uint32_t fl, uint32_t mat) {
        if (!(fl & 8)) return;
        for (int k = 0; k < corners; ++k) if (at[k] >= (uint32_t)nv) return;
        const uint32_t uv = (fl & 4) && mat ? mat + 4 : 0;
        if ((fl & 4) && mat) mat = RD32(mat);
        TrackCorner c[4];
        bool inside = true;
        for (int k = 0; k < corners; ++k) {
            float p[3];
            for (int j = 0; j < 3; ++j) p[j] = fixed(vs + 12 * at[k] + 4 * j);
            for (int j = 0; j < 3; ++j) c[k].p[j] = rows[3 * j] * p[0] + rows[3 * j + 1] * p[1] + rows[3 * j + 2] * p[2] + at0[j];
            uint32_t u = uv ? RD32(uv + 8 * k) : 0, v = uv ? RD32(uv + 8 * k + 4) : 0;
            std::memcpy(&c[k].u, &u, 4), std::memcpy(&c[k].v, &v, 4);
            inside &= c[k].u >= -0.01f && c[k].u <= 1.01f && c[k].v >= -0.01f && c[k].v <= 1.01f;
        }
        for (int tri = 0; tri + 2 < corners; ++tri) {
            TrackFace& f = faces.emplace_back();
            f.c[0] = c[0], f.c[1] = c[tri + 1], f.c[2] = c[tri + 2];
            f.material = mat, f.flags = fl & FACE_STATES;
            f.clamp = inside || !(fl & 0x60000);    // (TEXTUREADDRESS: wrapped with 0x60000, tl_frame.c's rule)
        }
    };
    for (int i = 0; ts && i < nt; ++i) {
        const uint32_t r = ts + 28 * i, w = RD32(r + 0x14);
        const uint32_t at[3] = {w & 0xffff, w >> 16, RD32(r + 0x18) & 0xffff};
        face(at, 3, RD32(r + 0x10), RD32(r + 0xc));
    }
    for (int i = 0; qs && i < nq; ++i) {
        const uint32_t r = qs + 36 * i, a = RD32(r + 0x14), b = RD32(r + 0x18);
        const uint32_t at[4] = {a & 0xffff, a >> 16, b & 0xffff, b >> 16};
        face(at, 4, RD32(r + 0xc), RD32(r + 0x10));
    }
}
void node_read(TrackNode& t) {
    t.faces.clear();
    for (uint32_t ob : t.objects) object_read(ob, t.faces);
}
void track_read() {
    g_track.clear();
    g_track_objects.clear();
    g_face_states.clear(), g_like_states.clear(), g_guessed_states.clear();
    const uint32_t nodes = RD32(NODES), n = RD32(NODE_COUNT);
    if (!nodes || n > 0x10000) return;
    g_track.resize(n);
    auto fixed = [](uint32_t a) { return (int32_t)RD32(a) / 65536.0f; };
    size_t faces = 0;
    for (uint32_t s = 0; s < n; ++s) {
        const uint32_t node = nodes + s * NODE_SIZE, flags = RD32(node);
        TrackNode& t = g_track[s];
        for (int j = 0; j < 3; ++j) t.lo[j] = fixed(node + 0x14 + 4 * j), t.hi[j] = fixed(node + 0x20 + 4 * j);
        const uint32_t list = RD32(node + 0x34), count = RD32(node + 0x2c);
        for (uint32_t i = 0; list && i < count && i < 0x10000; ++i)
            if (uint32_t at = RD32(list + 8 * i); at >= nodes && at < nodes + n * NODE_SIZE && (at - nodes) % NODE_SIZE == 0)
                t.sees.push_back((at - nodes) / NODE_SIZE);
        std::vector<uint32_t> objects;
        if (RD32(node + 4)) objects.push_back(RD32(node + 4));
        for (uint32_t k = 0, pieces = RD32(node + 0x10); pieces && k < RD32(node + 0xc) && k < 4096; ++k) objects.push_back(pieces + k * OBJECT_SIZE);
        g_track_objects.insert(objects.begin(), objects.end());
        if (flags & 0xff) continue;         // the sky and the rest: in the picture only
        t.objects = std::move(objects);
        node_read(t);
        t.was = node_now(t.objects);
        faces += t.faces.size();
    }
    std::printf("SUN SHADOWS: the track, %u nodes, %zu triangles\n", n, faces);
}
// A node whose objects have moved, been turned or changed their vertices (the sea's waves, Mexico's
// lava, the Universal Studios shark) is read again each frame from then on (track_cast)
void track_check() {
    for (uint32_t s = 0; s < g_track.size(); ++s) {
        TrackNode& t = g_track[s];
        if (t.moves || t.objects.empty() || node_now(t.objects) == t.was) continue;
        char name[33] = {};                 // (the node's, from +0x4c)
        for (int k = 0; k < 32; ++k) name[k] = (char)g_guest[RD32(NODES) + s * NODE_SIZE + 0x4c + k];
        std::printf("SUN SHADOWS: %s moves\n", name);
        t.moves = true;
    }
}

// The renderer keeps the blended polygons for after the scene (FUN_1000c0a0, cdecl: the corners, 64
// bytes each, how many, flags: 0x20 blended, 0x80 at once; LATER_KEPT on, 0x24c bytes each, unless
// DRAWING_LATER), and then draws them from there, the farthest first (FUN_1000c9e0): each one kept is
// noted with its object, for when it is drawn
constexpr uint32_t POLYGON_DRAW = 0x1000c0a0, LATER_KEPT = 0x10106f30, LATER_SIZE = 0x24c, LATER_ROOM = 1048,
                   LATER_CLEARS = 0x1019d338, LATER_COUNT = 0x1019d330;
RecompFn g_polygon_draw;
uint32_t g_later_objects[LATER_ROOM], g_later_frames[LATER_ROOM];
bool g_later_cars[LATER_ROOM], g_later_whole[LATER_ROOM];
bool g_car_now;                             // the polygons drawn now are a car's (project_noted)
struct { bool on; uint32_t object, material, flags; bool car, whole; } g_polygon;    // the one the renderer draws
void polygon_drawn(Ctx* c) {
    const uint32_t d = g_view_delta, corners = RD32(c->esp + 4), material = RD32(c->esp + 16), raw = RD32(c->esp + 12);
    uint32_t flags = raw;
    if (RD32(LATER_CLEARS + d) && (flags & 0x30) == 0x30) flags &= ~0x20u;
    uint32_t n = RD32(LATER_COUNT + d), object = g_object_now;
    if ((flags & 0x20) && !(flags & 0x80) && !RD32(DRAWING_LATER + d)) {          // kept for later
        if (n < LATER_ROOM)
            g_later_objects[n] = object, g_later_frames[n] = g_view_frame, g_later_cars[n] = g_car_now, g_later_whole[n] = g_whole_now;
        return g_polygon_draw(c);
    }
    bool car = g_car_now, whole = g_whole_now;
    if (corners >= LATER_KEPT + d && corners < LATER_KEPT + d + LATER_ROOM * LATER_SIZE && (corners - LATER_KEPT - d) % LATER_SIZE == 0) {
        const uint32_t k = (corners - LATER_KEPT - d) / LATER_SIZE;
        object = g_later_frames[k] == g_view_frame ? g_later_objects[k] : 0;
        car = g_later_frames[k] == g_view_frame && g_later_cars[k];
        whole = g_later_frames[k] == g_view_frame && g_later_whole[k];
    }
    const auto had = g_polygon;
    g_polygon = {true, object, material, raw & FACE_STATES, car, whole};
    g_polygon_draw(c);
    g_polygon = had;
}

// The cars: the renderer projects their vertices (_ComputeProjections@60, 0x1000b4e0: how many, ...)
// from 0x446521, the scenery's from 0x4461ce (test PC, 2026-12-10), and draws their polygons after. The
// polygons drawn after a car's projection, until the next one, are a car's (its paint, tl.frag)
constexpr uint32_t PROJECT = 0x1000b4e0, CAR_PROJECTED = 0x00446521;
RecompFn g_project;
void project_noted(Ctx* c) {
    g_car_now = RD32(c->esp) == CAR_PROJECTED;
    g_project(c);
}

// (the sky, drawn before SECTORS_DRAW, too). What is not the track's is read now, in the view or not:
// an animated scene's part is on the stack only until it returns
void object_drawn(Ctx* c) {
    if (!g_shadows) return g_object_draw(c);
    const uint32_t was = g_object_now;
    const bool was_whole = g_whole_now;
    g_object_now = RD32(c->esp + 4);
    g_whole_now = g_world_on && g_object_now && !g_track.empty() && !g_track_objects.count(g_object_now);
    if (g_whole_now) object_read(g_object_now, g_whole);
    g_object_draw(c);
    g_object_now = was;
    g_whole_now = was_whole;
}

// A material's texture (RenderD3D5's, FUN_10008f10: the material is its number, 0x2c bytes each from
// 0x100ac758, 0x100bcd28 of them; +0x14 loaded, +0x18 its handle, +0x28 bit 2 drawn blended): its
// picture (texture_pack.h's hash, 0 none) and whether it has alpha. A face drawn flat (its flags' 1 or
// 2) has a colour for its material, and no texture
uint64_t material_picture(uint32_t material, uint32_t flags, bool* alpha, bool* blended) {
    *alpha = *blended = false;
    const uint32_t d = g_view_delta, how = flags & 7;
    if (how == 1 || how == 2 || material >= RD32(TEXTURE_COUNT + d)) return 0;
    const uint32_t t = TEXTURES + d + material * TEXTURE_SIZE;
    if (!RD32(t + 0x14)) return 0;
    *blended = (g_guest[t + 0x28] & 4) != 0;
    return d3d_texture_picture(RD32(t + 0x18), alpha);
}
// U/V wrapping is already applied per face by track_cast (f.clamp). It does not change
// whether a material casts or how its alpha is tested. Match across address modes so
// off-screen cutouts such as California's starting banner cast before their first draw.
uint64_t like_key(uint32_t flags, bool alpha, bool blended) {
    if (alpha && (flags & 0x30) == 0x30) flags &= ~0x60000u;  // blended, colour-keyed textures
    return flags | (uint64_t)alpha << 32 | (uint64_t)blended << 33;
}

// A face's states: those the renderer drew its material with, with its flags; or, before it has, those
// it drew another's with, with matching draw flags and a texture alike (its alpha, and drawn blended or
// not), with this one's texture
const FaceState* face_state(const TrackFace& f) {
    const uint64_t key = (uint64_t)f.material << 32 | f.flags;
    if (auto it = g_face_states.find(key); it != g_face_states.end()) return &it->second;
    if (auto it = g_guessed_states.find(key); it != g_guessed_states.end()) return &it->second;
    bool alpha, blended;
    const uint64_t picture = material_picture(f.material, f.flags, &alpha, &blended);
    // Retry a cutout whose texture is still loading. An untextured guess would cast a solid quad.
    if (!picture && (f.flags & 0x30) == 0x30) return nullptr;
    auto like = g_like_states.find(like_key(f.flags, alpha, blended));
    if (like == g_like_states.end()) return nullptr;
    FaceState st = like->second;
    st.tex = picture;
    return &(g_guessed_states[key] = st);
}

// the sector's nodes, those it lists and what moves in the world, into the shadow map
void track_cast(uint32_t sector) {
    static std::map<std::pair<const FaceState*, bool>, std::vector<TLVert>> by_state;
    for (auto& [k, v] : by_state) v.clear();
    const double* r = g_eye_rows;
    const double far2 = (double)TL_CASTER_RANGE * TL_CASTER_RANGE;
    auto face = [&](const TrackFace& f) {
        double at[3][3], nearest = 1e30;
        for (int k = 0; k < 3; ++k) {
            const float* w = f.c[k].p;
            double d[3] = {w[0] - g_eye[0], w[1] - g_eye[1], w[2] - g_eye[2]};
            nearest = std::min(nearest, d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            at[k][0] = -(d[0] * r[0] + d[1] * r[1] + d[2] * r[2]);      // in the view: x right, y up, z ahead
            at[k][1] = d[0] * r[3] + d[1] * r[4] + d[2] * r[5];
            at[k][2] = d[0] * r[6] + d[1] * r[7] + d[2] * r[8];
        }
        if (nearest > far2) return;
        const FaceState* st = face_state(f);
        if (!st) return;
        std::vector<TLVert>& v = by_state[{st, f.clamp}];
        for (int k = 0; k < 3; ++k) {
            double x = at[k][0], y = at[k][1], z = at[k][2];
            if (std::abs(z) < 0.01) z = z < 0 ? -0.01 : 0.01;
            TLVert& o = v.emplace_back();
            o.x = (float)(g_lens[0] + g_lens[2] * x / z), o.y = (float)(g_lens[1] - g_lens[2] * y / z);
            o.z = 0.5f, o.rhw = (float)(1.0 / z);
            o.color = 0xffffffffu, o.specular = 0, o.u = f.c[k].u, o.v = f.c[k].v;
        }
    };
    auto node = [&](uint32_t s) {
        if (s >= g_track.size()) return;
        TrackNode& t = g_track[s];
        double near2 = 0;
        for (int j = 0; j < 3; ++j) {
            double d = std::max({0.0, t.lo[j] - g_eye[j], g_eye[j] - t.hi[j]});
            near2 += d * d;
        }
        if (near2 > far2) return;
        if (t.moves) node_read(t);
        for (const TrackFace& f : t.faces) face(f);
    };
    node(sector);
    if (sector < g_track.size())
        for (uint32_t s : g_track[sector].sees) node(s);
    for (const TrackFace& f : g_whole) face(f);
    for (auto& [k, v] : by_state)
        if (!v.empty())
            d3d_world_cast(v.data(), (unsigned)v.size(), k.first->key, k.first->flags | (k.second ? TL_CLAMP : 0u), k.first->aref, k.first->tex);
}

// Each track's sun, where the game's own light comes from. The game lights its tracks with colours
// baked into their vertices, and each vertex of a sector says whether it is in the sun or in the
// shade (an object's +0x110: four shorts a vertex, the first not 0 in the shade, then what is added to
// the light, FUN_00445da0): the shadows the artists painted. The sun here is the one whose shadows,
// cast by the track itself, fall where those are: of all the ways round and up, the one that tells
// in from out for the most vertices (a ray from each to the sun meets the track, or the vertex faces
// away from it; 82 to 88% of them on six tracks, test PC, 2026-12-11, against 52 to 79% in the shade). On
// Colorado the sun painted in the sky is 4 degrees round from it. Nevada has no vertex in the shade:
// the sun of vkp_set_sun. Our world is the game's with y the other way (the azimuths here are 360
// less the game's). The track: 0x5020f1, its name at 0x502220 + 0x4eb0 a track (FUN_0044c2a0's)
struct TrackSun { const char* name; float azimuth, elevation; };
constexpr TrackSun TRACK_SUNS[] = {
    {"California", 45, 35}, {"Canada", 127, 27}, {"Colorado", 250, 37}, {"Louisiana", 240, 47},
    {"Mexico", 191, 40}, {"Nevada", -1, 0}, {"New York", 206, 45},
};
constexpr uint32_t TRACK_NOW = 0x005020f1;
int g_track_sun = -1;                       // the track whose sun it is
void track_sun() {
    const int now = g_guest[TRACK_NOW];
    if (now == g_track_sun) return;
    g_track_sun = now;
    if (std::getenv("SPB_SUN")) return;     // (to try others)
    const bool known = now < (int)std::size(TRACK_SUNS);
    vkp_set_track_sun(known ? TRACK_SUNS[now].azimuth : -1, known ? TRACK_SUNS[now].elevation : 0);
    char name[33] = {};
    for (int k = 0; k < 32; ++k) name[k] = (char)g_guest[0x00502220 + now * 0x4eb0 + k];
    std::printf("SUN: track %d (%s), %s\n", now, name, known ? TRACK_SUNS[now].name : "?");
}

// The game draws some materials later, including the alpha-tested banner above California's
// grid. Wait until those polygons have supplied their states before assembling the casters.
constexpr uint32_t NO_SECTOR = ~0u;
uint32_t g_cast_sector = NO_SECTOR;

void sectors_drawn(Ctx* c) {
    uint32_t cam = RD32(c->esp + 4);
    if (g_whole_view && cam) {
        g_cast_sector = NO_SECTOR;
        track_sun();
        for (int i = 0; i < 3; ++i) g_eye[i] = (int32_t)RD32(cam + 4 * i) / 65536.0;
        for (int i = 0; i < 9; ++i) g_eye_rows[i] = (int32_t)RD32(cam + 12 + 4 * i) / 65536.0;
        float axes[9];
        for (int j = 0; j < 3; ++j)
            axes[j * 3] = (float)-g_eye_rows[j], axes[j * 3 + 1] = (float)g_eye_rows[3 + j], axes[j * 3 + 2] = (float)-g_eye_rows[6 + j];
        std::memcpy(&g_lens[0], g_guest + LENS_CX + g_view_delta, 8);
        std::memcpy(&g_lens[1], g_guest + LENS_CY + g_view_delta, 8);
        g_lens[2] = (int32_t)RD32(LENS_F + g_view_delta) / 65536.0;
        vkp_set_world(axes);
        vkp_set_lens((float)g_lens[0], (float)g_lens[1], (float)g_lens[2]);
    }
    const bool on = g_shadows && g_whole_view && cam && g_lens[2] > 0;
    if (on) {
        uint32_t track[2] = {RD32(NODES), RD32(NODE_COUNT)};
        if (std::memcmp(track, g_track_at, sizeof track)) {        // another track
            std::memcpy(g_track_at, track, sizeof track);
            track_read();
        }
    }
    g_world_on = on;
    if (on) g_whole.clear();
    g_object_now = 0;
    g_sectors_draw(c);
    if (g_world_on) {
        const uint32_t sector = RD32(SECTOR_OF + (RD32(VIEWED_CAR) & 0xff) * SECTOR_CAR);
        if (g_view_frame % TRACK_CHECK_EVERY == 0) track_check();
        if (sector < g_track.size()) g_cast_sector = sector;
    }
    g_world_on = false;
    g_object_now = 0;
}

// The HUD: its letters (fn_vDisplayForGrndPolice@28), the needles (...PoliceRot@36) and its
// pictures (fn_vDisplayPoliceQuadrilatere@4), drawn at once across the frame (640, or the game's
// Resolution's; Sergi's was wider, 2026-12-05), in the game's 16:9 at its corners. Each one goes
// with its third of the frame to the HUD's place: the
// picture's corners (WIDE: with a wider view the right third goes out to the right edge and the
// middle third half as far), or a 4:3 one's in its middle (HUD POSITION 4:3), as Sega Rally 2
// Native's HUD does. The game draws it from the 4:3 frame's layout made as low as the band (by 0.75 in
// 16:9), but as wide as before, so it came out flattened: each one is made that much narrower too,
// towards the side of the frame its third is at (the middle one towards the middle); in 4:3 the
// layout is then 4:3 of the band, as HUD POSITION 4:3 has it. HUD SIZE then makes each one larger
// or smaller from that corner of the HUD's (or the middle of its side): across from the side its
// third is at, and up or down from the band's top, middle or bottom, so the pieces of a dial or a
// box stay together and their gap to the picture's edges grows with them. Up to 0.28 of the band
// from its top is the top's (CHECKPOINT and the time at 0.07 and 0.21), from 0.6 the bottom's (the
// minimap's box from 0.69, the dials), and between them its middle's: the damage signs and their
// percentages, at 0.36 and 0.5 (thirds split them, the car's sign at the top's and the tyres' at
// the middle's, which then met, Sergi 2026-12-06). Those (the right third's middle) are never made
// larger than at LARGE: at EXTRA LARGE they took too much of the road (Sergi 2026-12-06)
//
// The same functions draw the tables at the end of a race (RACE RANKING in a championship: dark
// panels across the frame, names on the left, times in the middle, rows a little apart). Split by
// thirds and bands they fell apart: the panels went one way and their letters another, and rows on
// either side of a band's edge crossed (Sergi 2026-12-06). So the calls are only noted while the
// frame is drawn and placed when it is done (modules_hud_place): a frame with a picture drawn
// across most of it (more than 0.6 of it: no piece of the race's HUD is) is a table, and it is
// placed whole, as the middle third, made narrow as the band and never made larger. After a race
// of a championship the tables are three panels side by side (RACE RANKING and CHAMPIONSHIP
// RANKING on the left, the race's prices and times on the right, 2560x1440 16:9, Sergi
// 2026-12-19), none across 0.6 of the frame, and each string of their letters went with its own
// third, off its panel: a panel, a picture more than 0.35 of the frame across and 0.15 of the band
// high (there, of a frame 1280 across: 640 by 146; the race's HUD has nothing as wide and
// high), makes a table too
constexpr uint32_t HUD_FN[3] = {0x1000a8e0, 0x1000ac00, 0x1000b180};
RecompFn g_hud[3];
struct HudCall { int first, count; float anchor, k, dx, size, anchor_y; };
std::vector<HudCall> g_hud_calls;          // this frame's (the game's thread)
bool g_hud_table;                          // ... with a table
float g_hud_table_k, g_hud_table_dx;       // how a table is placed
template <int I> void hud_out(Ctx* c) {
    const float across = g_hud_across, frame = g_hud_frame, band = g_hud_k, k = g_hud_square ? band : 1;
    float size = g_hud_size;
    const float hud = g_hud_43 ? frame * band : across;
    const TLFrame* f = tl_frame_take();
    int v0 = f ? f->nverts : 0, i0 = f ? f->nidx : 0;
    g_hud[I](c);
    if (across <= 0 || (hud == frame && across == frame && k == 1 && size == 1) || !(f = tl_frame_take()) || f->nidx <= i0) return;
    float lo = 1e9f, hi = -1e9f, top = 1e9f, low = -1e9f;   // (by the indices: not all of the vertices are used)
    for (int i = i0; i < f->nidx; i++) {
        const TLVert& v = f->verts[f->idx[i]];
        lo = std::min(lo, v.x), hi = std::max(hi, v.x), top = std::min(top, v.y), low = std::max(low, v.y);
    }
    float mid = (lo + hi) * 0.5f;
    if (hi - lo > frame * 0.6f || (hi - lo > frame * 0.35f && low - top > (g_hud_bottom - g_hud_top) * 0.15f)) g_hud_table = true;
    g_hud_table_k = k, g_hud_table_dx = (across - frame) * 0.5f;
    float dx = mid < frame / 3 ? (across - hud) * 0.5f : mid > frame * 2 / 3 ? (across + hud) * 0.5f - frame : (across - frame) * 0.5f;
    float anchor = mid < frame / 3 ? 0 : mid > frame * 2 / 3 ? frame : frame / 2;
    const float t = g_hud_top, b = g_hud_bottom, at = ((top + low) * 0.5f - t) / std::max(1.0f, b - t);
    if (mid > frame * 2 / 3 && at >= 0.28f && at <= 0.6f) size = std::min(size, 1.25f);   // (the damage signs)
    g_hud_calls.push_back({v0, f->nverts - v0, anchor, k, dx, size, at < 0.28f ? t : at > 0.6f ? b : (t + b) * 0.5f});
}

void hud_forget() {
    g_hud_calls.clear();
    g_hud_table = false;
}

void hud_place() {
    const float frame = g_hud_frame;
    for (const HudCall& h : g_hud_calls) {
        if (g_hud_table) {
            if (g_hud_table_dx != 0 || g_hud_table_k != 1) tl_frame_place(h.first, h.count, frame / 2, g_hud_table_k, g_hud_table_dx);
            continue;
        }
        if (h.dx != 0 || h.k * h.size != 1) tl_frame_place(h.first, h.count, h.anchor, h.k * h.size, h.dx);
        if (h.size != 1) tl_frame_size_y(h.first, h.count, h.anchor_y, h.size);
    }
    hud_forget();
}

// SYNC TO MONITOR (Sega Rally 2 Native's, GAME > EXPERIMENTAL): the game's frame clock
// (0x477fa0) measures how long the frame before took, in 1/65536 s (0x66c87c, added up at 0x66c878),
// whenever its loop gets there, so with VSYNC each frame's step is a refresh give or take the
// moment it was read. Here it is a whole number of refreshes instead, as emulators synced to the
// monitor do: the frames shown and the time they stand for go together. At most 120 a second as
// the game's own (it Sleeps below 0x222: its physics are not made for shorter steps), so every
// other refresh above that. What a refresh is comes from Windows' compositor (DWM), as exact as it
// knows it (window_refresh_period); the steps add up to the time that went by, a gap of a quarter of a second or more (a
// window dragged, a load, our pause) is a frame of 0x514 as the game's own makes it
constexpr uint32_t FRAME_CLOCK = 0x00477fa0, FRAME_DT = 0x0066c87c, FRAME_TIME = 0x0066c878;
RecompFn g_frame_clock;
std::atomic<int> g_sync_every;              // modules_sync_monitor's
std::atomic<double> g_sync_period;

void frame_clock_run(Ctx* c) {
    using Clock = std::chrono::steady_clock;     // (QueryPerformanceCounter's)
    static Clock::time_point last;              // the frame before
    static double owed, part;                   // refreshes not yet given; 1/65536 s
    const int every = g_sync_every;
    const double period = g_sync_period;        // seconds
    Clock::time_point now = Clock::now();
    auto seconds = [](Clock::duration d) { return std::chrono::duration<double>(d).count(); };
    if (every <= 0 || period <= 0 || last == Clock::time_point{}) {   // the game's own (and the first frame synced from it)
        last = every > 0 ? now : Clock::time_point{};
        owed = part = 0;
        g_frame_clock(c);
        return;
    }
    // Not before half a refresh ahead of the one wanted: VSYNC then shows it at that one
    Clock::time_point soonest = last + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>((every - 0.5) * period));
    if (now < soonest) {
        if (soonest - now > std::chrono::milliseconds(2)) std::this_thread::sleep_for(soonest - now - std::chrono::milliseconds(2));
        while ((now = Clock::now()) < soonest) {}
    }
    double since = seconds(now - last);
    last = now;
    int dt;
    if (since > 0.25) {
        dt = 0x514, owed = part = 0;
    } else {
        owed += since / period;
        int n = std::max(every, (int)std::floor(owed + 0.5));
        owed -= n;
        part += n * period * 65536.0;
        dt = (int)part;
        part -= dt;
    }
    WR32(FRAME_DT, (uint32_t)dt);
    WR32(FRAME_TIME, RD32(FRAME_TIME) + (uint32_t)dt);
    c->eip = RD32(c->esp);
    c->esp += 4;
}

// ... and once a picture, the race read for the records and achievements, which the game's cheats
// (0x457820) stop
constexpr uint32_t CHEATS = 0x00457820;
void frame_clock(Ctx* c) {
    frame_clock_run(c);
    stats_frame();
}

// The damage each car starts a race with (0x47aca0, once its cars are made). In a championship (the
// low 3 bits of 0x5f42d0: 3) that is what it ended the race before with, less what was repaired: 12
// bytes of its entry (0x4f9a28, 0x250 each; from its 0x240), 8 parts of the body and the 4 wheels, a
// wheel's 0 whole, 1 damaged and 2 come off, which is not drawn. An opponent repairs what its money
// pays (0x468800), so one that had lost its wheels and was short of it started the next race without
// them, which looks like a mistake of ours (Sergi, 2026-12-31). In the enhanced edition a wheel that
// came off is back on for the start, damaged; it can still come off in the race. Not the player's
// (whose entry is at [0x4f9a24]): their repairs are theirs to pay. 1998 ORIGINAL starts them as it did
constexpr uint32_t START_DAMAGE = 0x0047aca0, RACE_KIND = 0x005f42d0, CHAMPIONSHIP = 3;
constexpr uint32_t ENTRIES = 0x004f9a28, ENTRY_SIZE = 0x250, ENTRY_COUNT = 0x004f9a20, ENTRY_PLAYER = 0x004f9a24;
constexpr uint32_t ENTRY_WHEELS = 0x240 + 8, WHEEL_DAMAGED = 1;
RecompFn g_start_damage;
std::atomic<bool> g_wheels_back;            // modules_wheels_back's

void start_damage(Ctx* c) {
    if (g_wheels_back && (RD32(RACE_KIND) & 7) == CHAMPIONSHIP)
        for (uint32_t i = 0, n = RD8(ENTRY_COUNT); i < n; i++) {
            const uint32_t entry = ENTRIES + i * ENTRY_SIZE;
            if (entry == RD32(ENTRY_PLAYER)) continue;
            for (uint32_t w = entry + ENTRY_WHEELS; w < entry + ENTRY_WHEELS + 4; w++)
                if (RD8(w) > WHEEL_DAMAGED) WR8(w, WHEEL_DAMAGED);
        }
    g_start_damage(c);
}

// GAME OVER (0x466710 puts the player out, 0x5f46cc): a race that was finished goes on to its results
// by itself after 15 s (0x481870), but this one waits for ever. Only Esc opens the race's menu
// (0x471090, every frame of a race: CONTINUE, RESTART, END RACE) and nothing on the screen says so
// (antonioneves69, pull request #36). In the enhanced edition that menu opens by itself, once, after
// GAME_OVER_WAIT of the game's time, or at once with the key that chooses in it (Enter, and a pad's A,
// sent as Enter). Left with CONTINUE it does not come back by itself, but it does with the key. The
// game opens it as with Esc when 0x606f34 is not 0, and clears it; we found nothing in the exe that
// sets it. Not in a network race, where the others are still driving. 1998 ORIGINAL waits as it did
constexpr uint32_t RACE_KEYS = 0x00471090, PLAYER_OUT = 0x005f46cc, RACE_NET = 0x005f42d4, NET = 8;
constexpr uint32_t RACE_MENU = 0x00606f20, RACE_RUNS = 0x00606f1c, RACE_MENU_ASKED = 0x00606f34;
constexpr uint32_t KEY_HANDLED = 0x006033f0;                            // 1 until every key is let go
constexpr uint32_t KEY_CHOOSE = 0x006033fd, KEY_CHOOSE_ON = 0x0060340f, KEYS = 0x0066c998;
constexpr uint32_t GAME_OVER_WAIT = 4 * 65536;
RecompFn g_race_keys;
std::atomic<bool> g_game_over_menu;         // modules_game_over_menu's

void race_keys(Ctx* c) {
    static uint32_t waited;                 // since GAME OVER, in FRAME_DT's 1/65536 s
    static bool seen, let_go;               // the menu since then; the key up since then (it may have been held)
    if (!RD32(PLAYER_OUT)) waited = 0, seen = let_go = false;
    else if (g_game_over_menu && !(RD32(RACE_NET) & NET) && !RD32(RACE_MENU) && RD32(RACE_RUNS)) {
        const bool down = RD8(KEY_CHOOSE_ON) && RD8(KEYS + RD8(KEY_CHOOSE)) == 1;
        if (!down) let_go = true;
        if (!seen) waited += RD32(FRAME_DT);
        if ((down && let_go && !RD32(KEY_HANDLED)) || (!seen && waited >= GAME_OVER_WAIT)) {
            WR32(RACE_MENU_ASKED, 1);
            WR32(KEY_HANDLED, 1);           // (or a key already down would choose or move in the menu)
        }
    }
    g_race_keys(c);
    if (RD32(PLAYER_OUT) && RD32(RACE_MENU)) seen = true;
}

// How high the cars are drawn (0x4752b0 draws them all: bodies, wheels, reflections). The game drives
// every car on wheels of 0.35 m (from its Data.Bin), but all but one's models are 0.31 or 0.32, and it
// leans the body as it brakes and turns (0x42af10) with the wheels as part of it, so the tyres are drawn
// over the road: 6 cm standing still, 1 to 10 in a race (F9 frames, 2027-01-01, 1998 ORIGINAL too; Sergi
// saw it on the opponents). In the enhanced edition, only while they are drawn, a car goes down by what
// its wheels lack, and each wheel up or down to where the driving has it. 1998 ORIGINAL: as it was
constexpr uint32_t DRAW_CARS = 0x004752b0, CARS = 0x00638448, CAR_NEXT = 0x168, CAR_COUNT = 0x004f9a20;
constexpr uint32_t CAR_DROVE = 0x9ac, CAR_AXES = 0x9b8;             // where the driving has it, and turned how
constexpr uint32_t CAR_DRAWN = 0xb94, CAR_DRAWN_AXES = 0xb4c;       // and where it is drawn (the lean in)
constexpr uint32_t WHEEL_DROVE = 0x364, WHEEL_RADIUS = 0x370, WHEEL_NEXT = 0x128;   // in the driving's axes
constexpr uint32_t WHEEL_DRAWN = 0xbd0, WHEEL_DRAWN_NEXT = 0x30;    // from CAR_DRAWN, in the axes drawn
constexpr uint32_t CAR_PARTS = 0xb34, PARTS_WHEELS = 0x150, PART_SIZE = 0x18;       // each part's model now
RecompFn g_draw_cars;
std::atomic<bool> g_cars_on_road;           // modules_cars_on_road's

float fixed(uint32_t a) { return (int32_t)RD32(a) / 65536.0f; }
// From a wheel's axle to the middle of its flats (a tyre is a prism of some 10 sides), 0 without a model
float tyre_radius(uint32_t car, int wheel) {
    const int part = (int16_t)RD16(RD32(car + CAR_PARTS) + PARTS_WHEELS + wheel * PART_SIZE);
    if (part < 0) return 0;
    const uint32_t model = RD32(RD32(RD32(car) + 0xc) + 4 * part), corners = RD32(model + 0x34);
    const int n = (int16_t)RD16(model + 0x24);
    float radius = 1e9f;
    for (int k = 0; k < 32; k++) {          // (the axle is y)
        const float c = std::cos(k * 0.19634954f), s = std::sin(k * 0.19634954f);
        float reach = 0;
        for (int i = 0; i < n; i++) reach = std::max(reach, c * fixed(corners + 12 * i) + s * fixed(corners + 12 * i + 8));
        radius = std::min(radius, reach);
    }
    return radius;
}

void cars_drawn(Ctx* c) {
    if (!g_cars_on_road) return g_draw_cars(c);
    struct Was { uint32_t at, value; };
    std::vector<Was> was;
    auto move = [&](uint32_t at, float by) {
        was.push_back({at, RD32(at)});
        WR32(at, RD32(at) + (uint32_t)(int32_t)std::lround(by * 65536.0f));
    };
    for (uint32_t i = 0, n = RD8(CAR_COUNT); i < n; i++) {
        const uint32_t car = RD32(CARS + i * CAR_NEXT);
        if (!car || !RD32(car) || !RD32(car + CAR_PARTS)) continue;
        float up[3], drove[9], drawn[9], lack = 0;
        int wheels = 0;
        for (int k = 0; k < 9; k++) drove[k] = fixed(car + CAR_AXES + 4 * k), drawn[k] = fixed(car + CAR_DRAWN_AXES + 4 * k);
        for (int j = 0; j < 3; j++) up[j] = drove[6 + j];
        const float along = up[0] * drawn[2] + up[1] * drawn[5] + up[2] * drawn[8];
        if (along < 0.5f) continue;
        for (int w = 0; w < 4; w++) {
            const uint32_t at = car + WHEEL_DROVE + w * WHEEL_NEXT, to = car + WHEEL_DRAWN + w * WHEEL_DRAWN_NEXT;
            const float radius = tyre_radius(car, w);
            if (radius > 0) lack += fixed(car + WHEEL_RADIUS + w * WHEEL_NEXT) - radius, wheels++;
            float over = 0;                 // how far over its place in the driving the wheel is drawn
            for (int j = 0; j < 3; j++) {
                const float there = fixed(car + CAR_DROVE + 4 * j) + drove[j] * fixed(at) + drove[3 + j] * fixed(at + 4) + drove[6 + j] * fixed(at + 8);
                const float here = fixed(car + CAR_DRAWN + 4 * j) + drawn[3 * j] * fixed(to) + drawn[3 * j + 1] * fixed(to + 4) + drawn[3 * j + 2] * fixed(to + 8);
                over += up[j] * (here - there);
            }
            if (std::fabs(over) < 0.2f) move(to + 8, -over / along);
        }
        if (wheels) for (int j = 0; j < 3; j++) move(car + CAR_DRAWN + 4 * j, -up[j] * lack / wheels);
    }
    g_draw_cars(c);
    for (const Was& w : was) WR32(w.at, w.value);
}

void planes_zero(Ctx* c) {
    uint32_t out = RD32(c->esp + 8);        // the second argument, above the return address
    g_planes(c);
    std::memset(g_guest + out, 0, 4 * 3 * 4);
}

// How fast the processor is: the game waited 7 seconds to find out (9 at most: two Sleep(250),
// 6 times, each up to 3 times over, because it does not believe more than 800 MHz), and menu.dll
// another. Nothing looks at what they find but the drawing distance that adapts itself (0x45cab0),
// which is never on (nothing writes 0x5e2344), a text with the rate (0x471190) and two clocks that count
// processor cycles and are not chosen (0x47ab00 takes QueryPerformanceCounter unless the command
// line says "rdtsc"). Answered at once with the most each of them believes.
// SPB_ORIG_CPU_TEST=1 keeps the original's.
constexpr uint32_t EXE_CPU_TEST = 0x0045c9d0, MENU_CPU_TEST = 0x1003fc50;

void exe_cpu_test(Ctx* c) {
    constexpr uint32_t HZ = 800000000;
    WR32(0x00638258, HZ);
    WR32(0x005e2340, (uint32_t)(60.0 * 4294967296.0 / HZ));     // 60ths of a second in a cycle, .32
    c->eip = RD32(c->esp);
    c->esp += 4;
}
void menu_cpu_test(Ctx* c) {
    c->eax = 333000000;
    c->eip = RD32(c->esp);
    c->esp += 4;
}

// menu.dll's 0x10012780: how far the player has got, which keeps tracks locked in ARCADE; DEBUG's
// TRACKS ALL answers otherwise (winapi.h's game_progress)
constexpr uint32_t MENU_PROGRESS = 0x10012780;
RecompFn g_menu_progress;
void menu_progress(Ctx* c) {
    g_menu_progress(c);
    c->eax = game_progress(g_recomp_menu_rb + g_recomp_menu_base, c->eax);
}

// menu.dll's mouse pointer (Menu_PreparePage, 0x1002d3c0, the page's last part, 0x1002d5b9): what
// was under it put back, what is under it now kept (0x1002d240, 35 x 35 from its place less 15), and
// its super object drawn into the page by the list drawing (0x10049380 with the pointer's list,
// 0x100983a0), which blits it with its 0 pixels left out (0x100475d0). The selection screens draw
// their car and their track over that page, so the pointer went behind them (Sergi, 2026-12-13).
// Drawn as the game drew it, then twice more over the place filled with black and with white: its
// pixels are the ones that are the same both times. The page is put back as the first left it,
// and the pointer goes to d3d_page_cursor, which draws it over the polygons too.
// SPB_ORIG_CURSOR=1 keeps the original's.
constexpr uint32_t MENU_PREPARE = 0x1002d3c0, MENU_DRAW_LIST = 0x10049380;
constexpr uint32_t MENU_CURSOR_SO = 0x1008d674, MENU_CURSOR_LIST = 0x100983a0;
constexpr uint32_t MENU_PAGE = 0x1008fd48, MENU_CURSOR_BACK = 0x10053250;   // the page's pixels; 15.0f
constexpr int MENU_PAGE_W = 640, MENU_PAGE_H = 480, MENU_PAGE_PITCH = 0x500;  // RGB565
RecompFn g_menu_prepare, g_menu_draw_list;
uint32_t g_menu_delta;
float rdf_guest(uint32_t a) {
    float f;
    std::memcpy(&f, g_guest + a, 4);
    return f;
}

void menu_prepared(Ctx* c) {
    d3d_page_cursor(nullptr, 0, 0, 0, 0);       // none until it is drawn
    g_menu_prepare(c);
}

void cursor_drawn(Ctx* c) {
    const uint32_t d = g_menu_delta, so = RD32(MENU_CURSOR_SO + d), page = RD32(MENU_PAGE + d);
    if (RD32(c->esp + 8) != MENU_CURSOR_LIST + d || !so || !page) { g_menu_draw_list(c); return; }
    // (this, its list, a rectangle, 1): it uses its list's place on the stack as a count
    const Ctx entry = *c;
    uint32_t stack[5];
    std::memcpy(stack, g_guest + c->esp, sizeof stack);
    g_menu_draw_list(c);
    const Ctx left = *c;
    // the place it saves under it, and a margin
    constexpr int MARGIN = 8, SIDE = 35 + 2 * MARGIN;
    const float back = rdf_guest(MENU_CURSOR_BACK + d);
    int x0 = (int)(rdf_guest(so + 0x64) - back) - MARGIN, y0 = (int)(rdf_guest(so + 0x68) - back) - MARGIN;
    int x1 = std::min(x0 + SIDE, MENU_PAGE_W), y1 = std::min(y0 + SIDE, MENU_PAGE_H);
    x0 = std::max(x0, 0), y0 = std::max(y0, 0);
    const int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0) { d3d_page_cursor(nullptr, 0, 0, 0, 0); return; }
    auto row = [&](int y) { return reinterpret_cast<uint16_t*>(g_guest + page + y * MENU_PAGE_PITCH) + x0; };
    std::vector<uint16_t> drawn((size_t)w * h), on_black((size_t)w * h);
    for (int y = 0; y < h; y++) std::memcpy(&drawn[(size_t)y * w], row(y0 + y), 2 * w);
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < h; y++) std::fill_n(row(y0 + y), w, (uint16_t)(pass ? 0xffff : 0));
        *c = entry;
        std::memcpy(g_guest + c->esp, stack, sizeof stack);
        g_menu_draw_list(c);
        if (!pass) {
            for (int y = 0; y < h; y++) std::memcpy(&on_black[(size_t)y * w], row(y0 + y), 2 * w);
            continue;
        }
        static std::vector<unsigned> argb;
        argb.assign((size_t)w * h, 0);
        bool any = false;
        TLPixels p = {g_guest + page + y0 * MENU_PAGE_PITCH + x0 * 2, w, h, MENU_PAGE_PITCH, 16, 0xf800, 0x07e0, 0x001f, 0, nullptr, 0, 0, 0};
        tl_pixels(&p, argb.data());             // (as the back buffer's are made: winapi_d3d.cpp)
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                if (on_black[i] == row(y0 + y)[x]) any = true;
                else argb[i] = 0;
            }
        d3d_page_cursor(any ? argb.data() : nullptr, x0, y0, w, h);
    }
    for (int y = 0; y < h; y++) std::memcpy(row(y0 + y), &drawn[(size_t)y * w], 2 * w);
    *c = left;
}

struct Module {
    const Translated* code = nullptr;       // null: one of Windows' own
    std::string name;                       // "KERNEL32" for Windows' own, "MENU.DLL" for the game's
    std::string path;                       // as the guest knows it
    uint32_t base = 0, size = 0, entry = 0;
    int refs = 0;
};

std::recursive_mutex g_mutex;               // (a DllMain loads other modules)
std::map<uint32_t, Module> g_modules;       // by base: the handle
std::map<uint32_t, uint32_t> g_reserved_for;    // a module's range is kept for it once unloaded

std::string upper(std::string s) {
    for (char& ch : s) ch = (char)toupper((unsigned char)ch);
    return s;
}
std::string file_name(const std::string& path) {
    size_t cut = path.find_last_of("\\/");
    return upper(cut == std::string::npos ? path : path.substr(cut + 1));
}
std::string hex(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%08x", v);
    return b;
}
std::string without_dll(std::string name) {
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".DLL") == 0) name.resize(name.size() - 4);
    return name;
}

// Windows' own DLLs: only a handle, in a range of its own
uint32_t system_module(const std::string& file, bool load) {
    std::string name = without_dll(file);
    if (!api_has_dll(name)) return 0;
    for (auto& m : g_modules)
        if (!m.second.code && m.second.name == name) return m.first;
    static uint32_t next = 0x7c000000;
    if (!load && name != "KERNEL32") return 0;          // (KERNEL32 is in every process)
    Module m;
    m.name = name;
    m.path = "C:\\WINDOWS\\SYSTEM\\" + name + ".DLL";
    m.base = next;
    m.refs = 1;
    next += 0x10000;
    g_modules[m.base] = m;
    return m.base;
}

// The PE file's image at its place, ready to run but for its DllMain
bool load_image(const Translated& t, const std::string& rel, Module* m, std::string* err) {
    std::string d = files_read(rel);
    auto u16 = [&](size_t o) { uint16_t v; std::memcpy(&v, &d[o], 2); return v; };
    auto u32 = [&](size_t o) { uint32_t v; std::memcpy(&v, &d[o], 4); return v; };
    if (d.size() < 0x400 || u32(u32(0x3c)) != 0x00004550) {
        *err = rel + " is missing or not a Windows program";
        return false;
    }
    uint32_t pe = u32(0x3c);
    uint32_t nsec = u16(pe + 6), opt = pe + 24, sec = opt + u16(pe + 20);
    uint32_t own = u32(opt + 28), at = t.at;
    m->size = u32(opt + 56);
    m->entry = u32(opt + 16) ? at + u32(opt + 16) : 0;
    m->base = at;
    if (own != *t.own_base) {
        *err = "the translated code of " + rel + " is of another program (base " + hex(*t.own_base) + ")";
        return false;
    }
    if (!g_reserved_for[at] && guest_reserve(at, m->size) != at) {
        *err = "the range of " + rel + " at " + hex(at) + " is not free";
        return false;
    }
    g_reserved_for[at] = m->size;
    if (!guest_commit(at, m->size)) {
        *err = "no memory for " + rel;
        return false;
    }
    std::memcpy(g_guest + at, d.data(), std::min<size_t>(d.size(), u32(opt + 60)));     // the headers
    for (uint32_t i = 0; i < nsec; ++i) {
        uint32_t s = sec + i * 40;
        uint32_t va = u32(s + 12), raw_size = u32(s + 16), raw = u32(s + 20);
        if (raw && raw + raw_size <= d.size() && va + raw_size <= m->size)
            std::memcpy(g_guest + at + va, &d[raw], raw_size);
    }
    // the addresses in it, when it is not at its own base (a DLL lists where they are)
    uint32_t delta = at - own, rel_at = u32(opt + 96 + 5 * 8), rel_size = u32(opt + 96 + 5 * 8 + 4);
    if (delta && !rel_at) {
        *err = rel + " cannot be moved from " + hex(own);
        return false;
    }
    if (delta)
        for (uint32_t b = at + rel_at, end = b + rel_size; b + 8 <= end && RD32(b + 4) >= 8; b += RD32(b + 4))
            for (uint32_t k = b + 8; k < b + RD32(b + 4); k += 2) {
                uint32_t fix = RD16(k);
                uint32_t a = at + RD32(b) + (fix & 0xfff);
                if (fix >> 12 == 3) WR32(a, RD32(a) + delta);
            }
    *t.rb = delta;

    int nfuncs = 0;
    for (const RecompEntry* e = t.table; e->fn; ++e, ++nfuncs) code_set(e->addr + delta, e->fn);
    if (!std::getenv("SPB_ORIG_CPU_TEST")) {
        if (t.rb == &g_rb) code_set(EXE_CPU_TEST + delta, exe_cpu_test);
        if (t.rb == &g_recomp_menu_rb) code_set(MENU_CPU_TEST + delta, menu_cpu_test);
    }
    if (t.rb == &g_rb)
        for (const RecompEntry* e = t.table; e->fn; ++e)
            if (e->addr == FRAME_CLOCK) g_frame_clock = e->fn, code_set(FRAME_CLOCK + delta, frame_clock);
            else if (e->addr == CHEATS) code_set(CHEATS + delta, stats_cheat_hook(e->fn));
            else if (e->addr == START_DAMAGE) g_start_damage = e->fn, code_set(START_DAMAGE + delta, start_damage);
            else if (e->addr == RACE_KEYS) g_race_keys = e->fn, code_set(RACE_KEYS + delta, race_keys);
            else if (e->addr == DRAW_CARS) g_draw_cars = e->fn, code_set(DRAW_CARS + delta, cars_drawn);
            else if (e->addr == SECTORS_DRAW) g_sectors_draw = e->fn, code_set(SECTORS_DRAW + delta, sectors_drawn);
            else if (e->addr == OBJECT_DRAW) g_object_draw = e->fn, code_set(OBJECT_DRAW + delta, object_drawn);
    if (t.rb == &g_recomp_renderd3d5_rb && !std::getenv("SPB_ORIG_PLANES"))
        for (const RecompEntry* e = t.table; e->fn; ++e)
            if (e->addr == PLANES) {
                g_planes = e->fn;
                code_set(PLANES + delta, planes_zero);
            }
    if (t.rb == &g_recomp_menu_rb)
        for (const RecompEntry* e = t.table; e->fn; ++e)
            if (e->addr == MENU_PROGRESS) g_menu_progress = e->fn, code_set(MENU_PROGRESS + delta, menu_progress);
    if (t.rb == &g_recomp_menu_rb && !std::getenv("SPB_ORIG_CURSOR")) {
        g_menu_delta = delta;
        for (const RecompEntry* e = t.table; e->fn; ++e)
            if (e->addr == MENU_PREPARE) g_menu_prepare = e->fn, code_set(MENU_PREPARE + delta, menu_prepared);
            else if (e->addr == MENU_DRAW_LIST) g_menu_draw_list = e->fn, code_set(MENU_DRAW_LIST + delta, cursor_drawn);
    }
    if (t.rb == &g_recomp_renderd3d5_rb)
        for (const RecompEntry* e = t.table; e->fn; ++e)
            if (e->addr == PROJECT) g_project = e->fn, code_set(PROJECT + delta, project_noted);
    if (t.rb == &g_recomp_renderd3d5_rb)
        for (const RecompEntry* e = t.table; e->fn; ++e)
            if (e->addr == POLYGON_DRAW) g_polygon_draw = e->fn, code_set(POLYGON_DRAW + delta, polygon_drawn);
            else if (e->addr == VIEW) {
                g_view = e->fn;
                code_set(VIEW + delta, view_noted); g_view_delta = delta;
            }
    if (t.rb == &g_recomp_renderd3d5_rb)
        for (const RecompEntry* e = t.table; e->fn; ++e) {
            if (e->addr == HUD_FN[0]) g_hud[0] = e->fn, code_set(HUD_FN[0] + delta, hud_out<0>);
            if (e->addr == HUD_FN[1]) g_hud[1] = e->fn, code_set(HUD_FN[1] + delta, hud_out<1>);
            if (e->addr == HUD_FN[2]) g_hud[2] = e->fn, code_set(HUD_FN[2] + delta, hud_out<2>);
        }

    // Imports: each slot gets a thunk's address; calling it runs our implementation
    int bound = 0, total = 0;
    uint32_t imp = u32(opt + 96 + 8);
    for (uint32_t desc = at + imp; imp && RD32(desc + 12); desc += 20) {
        std::string dll = without_dll(upper(guest_str(at + RD32(desc + 12))));
        uint32_t names = at + (RD32(desc) ? RD32(desc) : RD32(desc + 16));
        uint32_t slots = at + RD32(desc + 16);
        for (; RD32(names); names += 4, slots += 4, total++) {
            uint32_t v = RD32(names);
            std::string name = (v & 0x80000000u) ? "#" + std::to_string(v & 0xffff) : guest_str(at + v + 2);
            WR32(slots, api_thunk(dll, name));
            if (api_find(dll, name)) bound++;
        }
    }
    std::printf("guest: %s at %s, %d translated functions, %d of %d imports implemented\n", rel.c_str(),
                hex(at).c_str(), nfuncs, bound, total);
    return true;
}

}  // namespace

uint32_t guest_load_exe(std::string* err) {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    Module m;
    m.code = &TRANSLATED[0];
    m.name = TRANSLATED[0].file;
    m.path = std::string(GUEST_DIR) + "\\SpeedBusters.exe";
    m.refs = 1;
    if (!load_image(TRANSLATED[0], "SpeedBusters.exe", &m, err)) return 0;
    g_image_base = m.base;
    g_modules[m.base] = m;
    return m.entry;
}

uint32_t module_handle(const std::string& name) {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    std::string file = file_name(name);
    if (file.find('.') == std::string::npos) file += ".DLL";
    for (auto& m : g_modules)
        if (m.second.code && m.second.name == file) return m.first;
    return system_module(file, false);
}

uint32_t module_load(Ctx* c, const std::string& path) {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    std::string file = file_name(path);
    if (file.find('.') == std::string::npos) file += ".DLL";
    uint32_t there = module_handle(file);
    if (there) {
        g_modules[there].refs++;
        return there;
    }
    for (const Translated& t : TRANSLATED) {
        if (file != t.file) continue;
        std::string rel, err;
        if (!files_resolve(path, &rel) || files_find(rel).empty()) return 0;
        Module m;
        m.code = &t;
        m.name = file;
        m.path = std::string(GUEST_DIR) + "\\" + rel;
        m.refs = 1;
        if (!load_image(t, rel, &m, &err)) throw GuestStop(false, err);
        g_modules[m.base] = m;
        if (m.entry && !guest_call(c, m.entry, {m.base, 1 /* DLL_PROCESS_ATTACH */, 0})) {
            g_modules[m.base].refs = 1;
            module_free(c, m.base);
            return 0;
        }
        return m.base;
    }
    return system_module(file, true);
}

void modules_sun_shadows(bool on) { g_shadows = on; }
void modules_track_finish(bool present) {
    if (present && g_shadows && g_cast_sector < g_track.size()) track_cast(g_cast_sector);
    g_cast_sector = NO_SECTOR;
}
bool modules_polygon_car() { return g_polygon.on && g_polygon.car; }
bool modules_polygon_track() { return g_polygon.on && g_polygon.object && (g_polygon.whole || g_track_objects.count(g_polygon.object)); }
void modules_polygon_states(unsigned key, unsigned flags, float aref, uint64_t tex) {
    if (!g_polygon.on || !g_shadows || g_track.empty()) return;
    const FaceState st = {key, flags & ~(unsigned)(TL_CASTER_ONLY | TL_NO_CAST | TL_CLAMP), aref, tex};
    FaceState& had = g_face_states[(uint64_t)g_polygon.material << 32 | g_polygon.flags];
    if (had.key == st.key && had.flags == st.flags && had.aref == st.aref && had.tex == st.tex) return;
    had = st;
    bool alpha, blended;
    material_picture(g_polygon.material, g_polygon.flags, &alpha, &blended);
    g_like_states[like_key(g_polygon.flags, alpha, blended)] = st;
}
void modules_sync_monitor(int every, double refresh) { g_sync_period = refresh; g_sync_every = every; }
void modules_wheels_back(bool on) { g_wheels_back = on; }
void modules_cars_on_road(bool on) { g_cars_on_road = on; }
void modules_game_over_menu(bool on) { g_game_over_menu = on; }
float modules_view_wide() { g_hud_across = 0; return g_view_wide.exchange(0.0f); }
void modules_hud_place() { hud_place(); }
void modules_hud_forget() { hud_forget(); }

void modules_view_shape(float aspect, bool hud_43, bool hud_square, float hud_size) {
    g_hud_square = hud_square;
    g_hud_size = hud_size;
    g_view_shape = aspect < 4.0f / 3.0f ? 4.0f / 3.0f : aspect;
    g_hud_43 = hud_43;
}

bool module_free(Ctx* c, uint32_t module) {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    auto it = g_modules.find(module);
    if (it == g_modules.end()) return false;
    Module& m = it->second;
    if (!m.code || m.base == g_image_base || --m.refs > 0) return true;
    if (m.entry) guest_call(c, m.entry, {m.base, 0 /* DLL_PROCESS_DETACH */, 0});
    // gone for good, as on Windows: loaded again, it starts from the file. (A call
    // into it meanwhile stops the run and says so)
    // WAVx2BVR.dll never ends its timer, which sets itself again every 10 ms (0x1000d7a9): it only
    // stops doing so. The game frees the DLL right after, and one was still to come (2026-12-04)
    timers_forget(m.base, m.base + m.size);
    for (const RecompEntry* e = m.code->table; e->fn; ++e) code_set(e->addr + *m.code->rb, nullptr);
    guest_decommit(m.base, m.size);
    g_modules.erase(it);
    return true;
}

std::string module_file(uint32_t module) {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    auto it = g_modules.find(module ? module : g_image_base);
    return it == g_modules.end() ? std::string() : it->second.path;
}

uint32_t module_proc(uint32_t module, const std::string& name) {
    std::lock_guard<std::recursive_mutex> lock(g_mutex);
    auto it = g_modules.find(module);
    if (it == g_modules.end()) return 0;
    if (!it->second.code) return api_find(it->second.name, name) ? api_thunk(it->second.name, name) : 0;
    uint32_t base = module, dir = RD32(base + RD32(base + 0x3c) + 24 + 96);
    if (!dir) return 0;
    uint32_t e = base + dir, funcs = base + RD32(e + 28), names = base + RD32(e + 32), ords = base + RD32(e + 36);
    for (uint32_t i = 0; i < RD32(e + 24); i++)
        if (name == (const char*)g_guest + base + RD32(names + 4 * i)) return base + RD32(funcs + 4 * RD16(ords + 2 * i));
    return 0;
}

void modules_thread(Ctx* c, uint32_t reason) {
    std::vector<Module> dlls;
    {
        std::lock_guard<std::recursive_mutex> lock(g_mutex);
        for (auto& m : g_modules)
            if (m.second.code && m.first != g_image_base && m.second.entry) dlls.push_back(m.second);
    }
    for (const Module& m : dlls) guest_call(c, m.entry, {m.base, reason, 0});
}

}  // namespace spb
