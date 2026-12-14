# The renderer ABI (GOG edition), as measured

What `SpeedBusters.exe` asks of `RenderD3D5.dll`, recorded by the oracle's proxy
(`oracle/render_proxy.c`) with the original renderer doing the drawing. Every
statement cites the run it comes from (`out/trace/render_<tag>.log`, not in the
repository: run it again with the command shown). Unverified guesses are marked.

```
tools\build_oracle.bat
python tools\spb_run.py --proxy --seconds 45 --tag proxy1 --autopilot --env SPB_RENDER_SEQ=200
```

## Loading (proxy1, 2026-11-29)

- At start the game lists `render*.dll` (`FindFirstFileA` from `SpeedBusters.exe+0x69241`),
  loads each (`LoadLibraryA` from `+0x69380`), asks `_GetAvailableAdaptersDLL@0`
  (`+0x6939a`) and frees it: the proxy is attached and detached once with that single
  call before the game proper starts.
- 46 exports, all `__stdcall` with 32-bit arguments. `_Init3DEngine@32` has eight
  arguments here; the retail build's had six (`@24`).

## Start of the 3D engine (proxy1)

In this order, once:

| call | arguments seen | reading (unverified unless said) |
|---|---|---|
| `_fn_WMACTIVATE@8` | `1, 0` | window activated |
| `_fn_WMFOCUS@12` | `7, 0, 0` | |
| `_Init3DEngine@32` | `hwnd, 03944494, 0066cc90, 640, 480, 00477e70, 00477ed0, 0` | arg 0 is the game window (`Fenetre Speed Busters`, the same handle the harness saw); 640x480 the page size |
| `_GetBufferX3D@0`, `Y3D`, `Z3D` | | the vertex arrays the game fills |
| `_AffichePageEcran@32` | `page, 0, 0, 640, 480, 1, 0, 0` | first 2D page (the logo) |
| `_Close3DEngine@0`, `_Start3DEngine@4` | `006bcb30` | the same pointer is arg 0 of every `_Affichage3D@28` |
| `_InitTxtPrjctDll@8` | `0066cc94, ...` | |
| `_InitFaceDll@20` | `obj, 004b69c8, 0e23f9d8, 4, 0e23fa18` | 2255 calls while the menu scene loads |

## A menu frame (proxy1)

Exactly two calls per frame, about 118 frames a second (not capped to the display):

```
_Affichage3D@28      006bcb30 0064f288 0 0 0 0 0
_AffichePageEcran@32 <page> 0 0 640 480 1 0 ffffffff
```

So the menus are one full-screen 640x480 2D page drawn over the (empty) 3D view,
and the game paces itself on nothing the renderer does.

## The 2D page (proxy4)

`_AffichePageEcran@32`'s first argument is a 640x480 RGB565 image, 1280 bytes a
line, with the game's own mouse pointer already drawn in it (dumped with
`SPB_RENDER_PAGE=300`, converted and checked by eye). The proxy also records the
return values now: `_Init3DEngine@32` returns a pointer to its capability flags
(`&DAT_1019dd38` in the decompilation), `_InitFaceDll@20` returns 5,
`_AffichePageEcran@32` returns -1 in the menus.

### The mouse pointer in the page (2026-12-13)

menu.dll draws its pointer into that page itself, last of all (`Menu_PreparePage`,
0x1002d3c0; the part from 0x1002d5b9): what was under it put back (0x1002d320), what is
under it now kept (0x1002d240, 35 x 35 from its place less 15.0, the float at 0x10053250),
then its super object (`[0x1008d674]`) blitted into the page (`[0x1008fd48]`, 640x480
RGB565, 0x500 a line) by the list drawing 0x10049380 with the pointer's list 0x100983a0,
with its 0 pixels left out (0x100475d0, `iTDE_vBlitClipMemory_NZ`). The exe only moves it
(0x41e8a0: `Menu_fn_pstGetCursorSO`, then `TDE_vChangeSuperObjetCoordinate`). The car and
the track of the selection screens are polygons over that page, so in 1998 the pointer
went behind them. `guest_modules.cpp`'s `cursor_drawn` draws it again over black and over
white to know its pixels, and `winapi_d3d.cpp` lays them over the polygons too
(ENHANCED EDITION; `SPB_ORIG_CURSOR=1` leaves the original's alone).

## The hidden windowed mode (win2 to win4)

`RenderD3D5.dll` has a windowed mode nobody could reach (Ghidra,
`out/decomp/RenderD3D5.dll__FUN_100070c0.c`): it reads `[GRAPHICS] WINDOWED` with
`GetPrivateProfileStringA(..., "SPB.INI")`, and with `1` (and the primary display
driver, bit 0 of the driver's flags, set at `0x100080fd` when its GUID is NULL) it
asks DirectDraw for `DDSCL_NORMAL` instead of exclusive full screen. Two things
kept it away:

- the bare `"SPB.INI"` makes Windows look in the Windows folder, not the game's.
  `spbhook.dll` now gives bare names the game's folder;
- it draws for a 16-bit desktop: on a 32-bit one the colours come out garbled and
  the picture half wide (win3). Windows' reduced colour mode for the process
  (`__COMPAT_LAYER=16BITCOLOR`) fixes it (win4).

`python tools/spb_run.py --windowed` does all three. The window is the game's own
borderless 646x509 popup at the top left of the screen, the desktop keeps its mode.

The first tries died about three seconds in (ventana to ventana3), while the
original was in its first `_InitTxtPrjctDll@8`. That was our fault, not the
game's: `tools/crashwatch.py` (a debugger attached from outside) showed the fatal
fault in `spbhook.dll`, walking the imports of a driver helper DLL that had just
been unloaded. With that walk guarded, the windowed game runs (ventana6: 45 s in
the menus, the right colours, no fault).

## What reaches Direct3D (carrera3d, 2026-11-29, played by hand through the bridge)

`SPB_D3D_STATS=3-32` counts the methods of the original's `IDirect3DDevice2`.
In the menus: only `BeginScene`, `EndScene` and a few `SetRenderState`. In a race,
per second at about 120 frames:

```
BeginScene=120 EndScene=120 SetRenderState~100,000 DrawIndexedPrimitive~200,000
```

Every draw is `DrawIndexedPrimitive` with `D3DPT_TRIANGLEFAN` and `D3DVT_TLVERTEX`
(26,223,553 calls, no other type). So the original transforms, lights and clips
everything itself and hands Direct3D one polygon at a time, already in screen
space (x, y, z, 1/w, colour, specular, u, v), about 1,700 per frame with nearly one
render state change each. That is what our renderer takes over: the same
polygons, drawn with Vulkan at the window's resolution and a 32-bit depth buffer.

## Our own 3D (own3d, 2026-11-29, played and checked by Sergi with F9)

`python tools/spb_run.py --bridge --own3d` plays the game in a normal window with
every polygon above drawn again by us (`oracle/tl_capture.c`, `src/video/vk_tl.inc`,
`src/video/shaders/tl.*`): window resolution, 32-bit depth, Direct3D 5's fixed function
in the shader. Sergi's verdict after a race: better than the original, and the
1999 renderer's flicker is gone. What it took, each found with an F9 snapshot:

- the selection screen's panels are a 2D page the original copies in before its 3D:
  kept from `_AffichePageEcran@32` and drawn under our polygons;
- textures: freed and made again at the same address on every screen; the game
  lets go of the texture interface right after `GetHandle` (each DirectDraw
  interface counts for itself, only the surface's own count matters); the race's
  textures come from another surface interface, so they are met at `GetHandle`;
- fog: the race uses table fog, linear from 0 to 2700 in eye distance (1/rhw),
  not the vertices' fog factor (always 0 there) nor the 0..1 depth. Windows 11's own
  Direct3D draws none of it (test PC, 2026-12-04: the sky over the start line is exactly its
  texture times its colour plus the specular), so our sky and far hills are hazier than in the
  frames `SPB_FRAME_DUMP` gives in the 32-bit program, which are Direct3D's;
- a texture without a colour key, with `COLORKEYENABLE` on, has the key 0 in Windows'
  Direct3D: black is see-through (the race's minimap and starting lights). That is Windows
  11's layer, not the API: Direct3D keys only surfaces that have a key, and Sergi remembers
  the 1998 minimap on black. Ours keys none there (2026-12-05), so both are on black again;
- `TEXTUREADDRESS` can be 3 (clamp): the minimap's polygon goes from -0.19 to 1.19, and
  wrapped it showed a piece of the track again in its corner;
- polygons whose texture coordinates stay in 0..1 are sampled clamped, or the
  linear filter draws a line round each glow; judged on the indexed vertices only,
  since the vertex buffer can hold a whole object;
- a reversed depth (1 - z) was tried for signs popping on far walls and made it
  worse (animated objects flickered, signs vanished): undone. The popping signs
  may be the game's own distance culling, or the view's planes below.

## The view's planes (2026-12-04, the flicker of King Kong)

Once a frame the game asks `_fn_vCalculNormalesPyramideVisionDll@8` for the four side
planes of the view, and leaves out every object whose sphere is outside one of them
(0x44afa0 in the exe). The original gets them wrong:

- the normalising (0x10010100) reads the length from `ebx`, but the renderer's square
  root (0x100013a4) returns it in `eax` and leaves the address of its table in `ebx`;
- the product (0x100100b0) loads its second factor in `ebx` and multiplies by `edx`,
  which still holds the remainder of the division before it;
- the screen's size goes in as 640 and 480, where the rest is 16.16, so the pyramid's
  corners are one unit away from its axis.

What comes out is noise: a few times `(2^32 mod (base + 0x65528)) / 65536`, with `base`
the address where Windows loaded `RenderD3D5.dll`. That address changes from one start
to the next. With a small value nothing is left out; with a larger one, objects in plain
view are, other ones in each frame. King Kong is drawn as a dozen separate objects, so
he loses parts. It happens with nothing translated too, and that is why the same build
looked right in one race and wrong in the next.

With our own picture (`--bridge`) `oracle/render_proxy.c` hands the game zeros instead:
nothing is outside a side, and what is behind the camera is still left out.
`--env SPB_ORIG_PLANES=1` keeps the original's planes, to compare. The 64-bit program does
the same (`src/runtime/guest_modules.cpp`): there the renderer is always at 0x11000000, where
the original's are whole multiples of 161 up to about 1,000, where a normal is 65,536 long.

Measured on the test PC at about 116 frames a second, the camera on a rival for the lap through
Hollywood: how often one of King Kong's 12 parts went missing for 1 to 6 frames.

| translated | planes | 2^32 mod (base + 0x65528), over 2^32 | missing parts |
|---|---|---|---|
| all | original | 0.0111 | 347 |
| all | original | 0.0054 | 39 |
| all | original | 0.0009 | 0 |
| none | original | 0.0124 | 167 |
| none | original | 0.0115 | 181 |
| none | original | 0.0076 | 66 |
| none | original | 0.0065 | 38 |
| none | original | 0.0046 | 14 |
| none | original | 0.0007 | 0 |
| all | zeros | 0.0105, 0.0028, 0.0018 | 0, 0, 0 |
| none | zeros | 0.0153, 0.0075, 0.0046, 0.0029, 0.0019 | 0, 0, 1 (it passed behind the camera), 0, 0 |

Over all the objects of a race, 99 to 2384 gaps of that kind with the original's planes,
and 9 to 48 with zeros: a few far objects still come and go, why is not known yet.

## A race (carrera, 2026-11-29, played by hand at 1024x768)

```
python tools\spb_run.py --proxy --seconds 150 --tag carrera --env SPB_RENDER_SEQ=3000
```

The harness cannot enter ARCADE by itself yet, so this run was played by hand.
`_Init3DEngine@32` got `1024, 768` as arguments 3 and 4 this time (the window
size from the graphic options), while the 2D pages stay 640x480.

**Loading the race** (between the menu and the first race frame): `_Material2IdTextureDll@8`
(263 calls), `_IdTexture2AttrMapDll@4` (124,884), `_InitFaceDll@20` (51,441),
`_InitDesSpriteDll@24`, `_fn_vGetTexCoords@16`, `_fn_lCopyTexture@8`, then
`_fn_vEnableFog@4(1)` and `_fn_vSetFogSettings@12(0, 00020f5e, 005b9110)`.

**One race frame** (frames 3000 and 3001, 243 calls each, the same shape both times):

```
_Affichage3D@28                       once, same arguments as in the menus
_fn_vCalculNormalesPyramideVisionDll  once (the view frustum's planes)
  66 x  _ComputeProjections@60        one per object, then that object's faces:
        _DisplayTriangles@8 + _DisplayQuadrilateres@8         scenery (~40 objects)
        _DisplayTrianglesCar@8 + _DisplayQuadrilateresCar@8   cars (18 objects)
   8 x  _fn_vDisplaySprites3D@12
  19 x  _RescaleTexCoordsDll@16
  23 x  _fn_vDisplayForGrndPolice@28  the HUD's text ("Police" is French for font)
  12 x  _fn_vDisplayPoliceQuadrilatere@4
   1 x  _fn_vDisplayForGrndPoliceRot@36
```

No `_AffichePageEcran@32` during the race: the HUD is drawn with the font calls.
Arguments of the draw calls: `_DisplayTriangles@8(faces, 0064f388)` and the
`Car` versions with another face list and the same second pointer (unverified:
the second pointer looks like the camera/view, the same block every call).

**Pace.** About 118 frames a second, as in the menus, never capped by the
renderer. Sergi found the race very hard to control. Unverified: the game may
step its simulation once per frame, which would make it run too fast on a
modern PC. Measuring that (the game's own timer against the frame count) is a
job for the recompilation, where we own the main loop.
