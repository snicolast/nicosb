/* tl_capture: the original's 3D, taken from Windows' Direct3D on its way.
 *
 * Hooks in the device's and the textures' method tables hand each polygon the
 * original draws, its render states and its texture to src/video/tl_frame.c,
 * the frame vk_present.c draws again. */
#ifndef SPB_TL_CAPTURE_H
#define SPB_TL_CAPTURE_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "tl_frame.h"

typedef void (*TLLogFn)(const char *fmt, ...);

/* hooks the device and texture methods; base = RenderD3D5.dll's */
void tl_capture_hook(BYTE *renderer_base, void *any_surface, TLLogFn log);

#endif
