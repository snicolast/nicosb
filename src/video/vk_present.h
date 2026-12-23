/* vk_present: draws the game's frames in a window with Vulkan, scaled to fit with
 * their aspect kept (black bars): a CPU picture, or the original's polygons
 * (tl_frame.h) at the window's own resolution, or at a share of it with more than one
 * sample per pixel (vkp_set_supersample, vkp_set_msaa). It loads vulkan-1.dll by hand,
 * so the oracle can use it too, 32-bit inside the 1999 game's process
 * (oracle/display_bridge.c). Everything from one thread at a time. */
#ifndef SPB_VK_PRESENT_H
#define SPB_VK_PRESENT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*VkpLogFn)(const char *fmt, ...);

/* 1 when Vulkan is up on that window */
int  vkp_init(HWND hwnd, VkpLogFn log);
/* One frame: w x h pixels, 32-bit 0x00RRGGBB each, pitch in pixels. Waits for the
   display's refresh (FIFO), which also paces the game. */
void vkp_present(const unsigned *pixels, int w, int h, int pitch);
void vkp_shutdown(void);
/* Compiled pipelines kept between runs (Sega Rally 2 Native's save/pipeline_cache.bin): the file,
   before vkp_init. vkp_save_pipeline_cache writes it again if it grew (vkp_prepare and
   vkp_shutdown do too). The keys of the 3D path's pipelines go beside it (<file>.keys) */
void vkp_set_pipeline_cache_file(const char *path);
void vkp_save_pipeline_cache(void);
/* Makes every pipeline earlier runs made (the menus', and the 3D path's for the settings now),
   so that none is compiled in a race the first time it is drawn. progress is told how many of
   them are made after each (it can show the wait, from the same thread: vkp_present) */
typedef void (*VkpProgressFn)(int made, int of);
int  vkp_prepare(VkpProgressFn progress);
/* The 3D path (vk_tl.inc): a texture for a slot (0xAARRGGBB pixels), and one frame
   of the original's polygons (a TLFrame, tl_frame.h) drawn at the window's size,
   the game's frame being src_w x src_h. */
int  vkp_texture(int slot, int w, int h, const unsigned *argb);
void vkp_present_tl(const void *frame, int src_w, int src_h, const unsigned *background);
/* How they are drawn, with NicoEngine's names (its R3DRenderer::set_msaa, set_supersample
   and set_aniso).
   At any time, also before vkp_init: from the next frame on.
   msaa: samples per pixel, 1 (the original's, and what it starts with), 2, 4 or 8: the
   most the card has, not above it.
   supersample: the frame drawn that many times the size it has in the window each way,
   0.5 to 4 (1: what it starts with), then scaled to it.
   aniso: the most anisotropic taps of the textures' filter, 2 to 16, with mipmaps; 0: no
   mipmaps, the original's look, and what it starts with. */
void vkp_set_msaa(int samples);
/* FXAA over the 3D part of the frame, before its HUD (NicoEngine's shader): only without
   MSAA; 0 (what it starts with) or 1, from the next frame */
void vkp_set_fxaa(int on);
/* HDR LIGHTING (exposure and a tone curve, and a stronger sun), BLOOM's strength (0: none) and
   AMBIENT OCCLUSION over the 3D part of the frame, before its HUD (NicoEngine's compose.frag,
   bloom.frag and ao.frag) */
void vkp_set_post(int hdr, float bloom, int ao);
/* SHARPEN over the 3D part of the frame, before its HUD (Sega Rally 2 Native's, contrast adaptive
   like AMD's CAS): how much, 0 (what it starts with) none, 0.5 its, 1 the most; and the textures'
   mipmaps that many levels nearer (< 0: sharper far away, with ANISOTROPIC FILTER's mipmaps) */
void vkp_set_sharpen(float amount, float lod_bias);
void vkp_set_supersample(float factor);
void vkp_set_aniso(int taps);
/* VSYNC: 1 ON (FIFO, what it starts with), 2 ADAPTIVE (FIFO_RELAXED), 0 OFF (MAILBOX, else
   IMMEDIATE); from the next frame */
void vkp_set_vsync(int mode);
/* How many pictures may wait for the screen (VK_KHR_present_wait, where the driver has it): 1 the
   least latency, 2 Sega Rally 2 Native's, 0 the whole swapchain (as it starts); one more for a
   while when refreshes (of refresh seconds) are missed */
void vkp_set_queue(int depth, double refresh);
/* Seconds spent waiting for the GPU and the screen since the last call (the window's title) */
double vkp_take_waited(void);
/* The part of the game's frame the next vkp_present_tl frames show, in its pixels: it fills the
   picture, which takes its shape. It can be larger than the frame (a view the game was given wider).
   All 0, what it starts with: the whole frame */
void vkp_set_view(float x0, float y0, float x1, float y1);
/* The game's lens for its 3D (the screen's view, RenderD3D5's _SetRenderState@4): the frame's point
   straight ahead and its focal length, in the frame's pixels. A vertex at x, y with rhw is then at
   ((x - cx) / f, -(y - cy) / f, -1) / rhw in the view space of the game's camera (Nico Frame's: the eye
   at the origin, looking down -Z, +X to the right, +Y up). f 0: not known yet */
void vkp_set_lens(float cx, float cy, float f);
/* The world's x, y and z (up) in that view space, from the game's camera (guest_modules.cpp) */
void vkp_set_world(const float axes[9]);
/* SUN (the sun's own light: warmer where it falls, the faces turned from it in their shade) and
   SUN SHADOWS (what stands in its way casts a shadow), how much of the light the shade takes (0:
   none), and where the sun is: degrees round from the world's x towards its y, and up from the ground */
void vkp_set_sun(int sun, int shadows, float strength, float azimuth, float elevation, float sky);
/* the track's own sun, in place of vkp_set_sun's (the same degrees; azimuth < 0: none, vkp_set_sun's) */
void vkp_set_track_sun(float azimuth, float elevation);
/* the sun as the last frame had it, for F9: the two maps (view space to each, column-major), the
   way to the sun in view space and its strength, then tl.frag's params and biases (44 floats);
   0 when there was none */
int vkp_sun_now(float out[44]);
/* the next vkp_present_tl frame, as it is in the window (0xAARRGGBB), is also handed to
   that function, or written to that .bmp (F9) */
typedef void (*VkpReadFn)(const unsigned *pixels, int w, int h);
void vkp_read_next(VkpReadFn fn);
void vkp_snapshot_next(const char *bmp_path);

/* Our menus (vk_ui.inc, only in the 64-bit program): a picture of the whole window with
   premultiplied alpha, over the game's last frame (blur_game: blurred and darker) or over
   one of the backdrops, opaque pictures that move (seconds: their clock). anchor_x: which
   side of it stays when a narrow window crops it, 0 the left */
enum { VKP_BACKDROP, VKP_BACKDROP_BLURRED, VKP_BACKDROPS };
void vkp_ui_image(const unsigned *bgra, int w, int h);
void vkp_ui_backdrop(int slot, const unsigned *bgra, int w, int h, float anchor_x);
void vkp_present_ui(int backdrop, int blur_game, float seconds);
/* A small picture (premultiplied alpha) over the game's next frames, in the window's bottom right
   corner: an achievement's notice. bgra NULL: none, as it starts */
void vkp_ui_notice(const unsigned *bgra, int w, int h);

#ifdef __cplusplus
}
#endif
#endif
