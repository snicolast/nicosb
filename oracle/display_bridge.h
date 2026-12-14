/* display_bridge: shows what the original renderer drew in a normal window, with
 * Vulkan (display_bridge.c). Off unless SPB_RENDER_BRIDGE is set. */
#ifndef SPB_DISPLAY_BRIDGE_H
#define SPB_DISPLAY_BRIDGE_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

typedef void (*BridgeLogFn)(const char *fmt, ...);

int  bridge_enabled(void);
/* after the original's _Init3DEngine@32: its module, the game's window, the size */
void bridge_after_init(HMODULE original, HWND game_window, int w, int h, BridgeLogFn log);
/* after every forwarded call: keeps the hook on a recreated surface */
void bridge_tick(void);
/* _AffichePageEcran@32's arguments, before the original runs: the 2D page under our 3D */
void bridge_page(const DWORD *args);
void bridge_shutdown(void);

#endif
