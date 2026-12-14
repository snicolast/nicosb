# Architecture

Speed Busters Native is a recompilation of the PC game Speed Busters (Ubi Soft
Montreal, 1998) from the player's own **GOG edition**, built the way Sega Rally 2
Native is: the original program translated to C++ on the player's PC, its
"hardware" replaced by our own code, and the menus, controls and renderer of the
Nico projects on top.

## The game we start from

Only the GOG edition is supported. `tools/game.py` finds it and checks it.

| | GOG edition (supported) | 1999 retail CD |
|---|---|---|
| `SpeedBusters.exe` | MSVC 6.0, linked 1999-10-05, 847,872 bytes | Watcom, linked 1999-06-07, 1,150,976 bytes |
| renderers | `RenderD3D5.dll` (DirectDraw/D3D5, 46 exports) | `RenderD3D6.dll`, `Render3Dfx.dll`, `rendergl3.dll` (42-44 exports) |

Every function and address differs between the two programs, so a recompilation
of one says nothing about the other. Their data is mostly shared (185 of the 305
files in `DataBin` have the same size), and the renderer ABI is close.

The program imports only DirectInput, WinMM and user32/gdi32. Everything else is
a plug-in DLL loaded by name and resolved with `GetProcAddress`:

| subsystem | the game's DLL | ours |
|---|---|---|
| 3D and 2D | `RenderD3D5.dll` | the Vulkan renderer of Sega Rally 2 Native, fed by the same ABI |
| input | `CPA/DLL/DXinput3.dll`, `DXinput5.dll`, `Iforce2.dll` | SDL3 gamepads and wheels (`wheel.cpp`, `gamepad.cpp`, `inputs.cpp` of SR2) |
| sound | `CPA/DLL/WAV*.dll`, `APM*.dll` | our own audio out |
| menus | `CPA/DLL/menu.dll` + `DataBin/Menus/master.mrc` | the Nico frontend (SR2's), with the game's art |
| video | `video/Video.dll` | our own decoder |

## Phases

0. **Skeleton** (this): the repository laid out as Sega Rally 2 Native's,
   `build.bat`, the GOG install found and checked, SDL3, the tests, and the
   reverse-engineering tools (Ghidra headless, `peinfo.py`, the baseline harness
   `spb_run.py` with its screen classifier).
1. **The oracle (phase A).** Our renderer as a `RenderD3D5.dll` loaded by the
   original 32-bit program: the 46 functions of the ABI measured from traces, and
   our frames compared with the original's. It is a tool, not the product: the
   code of the renderer moves unchanged into phase B, as MAME and Supermodel are
   the reference for the arcade games.
2. **The recompilation (phase B).** `SpeedBusters.exe` (727 KB of MSVC 6 x86
   code) translated to C++ by `tools/recomp.py`, as Sega Rally 2's PowerPC is.
   Where the program called a plug-in, the recompiled code calls ours directly.
   The result is our own 64-bit `SpeedBusters.exe`.
3. **The Nico layer.** Menus, controls and remapping, wheel force feedback,
   achievements, texture packs, HD text, wide screen, DLSS, as in Sega Rally 2.
4. **NicoEngine.** A `src/engine/` with the game API, as The Lost World keeps it
   (`docs/NICOENGINE.md` there), when the engine is ready for a PC game.

## Layout

```
src/runtime/   the program: entry point, the game's folder, later the recompiled code's host
src/ui/ src/video/ src/audio/ src/common/   as in Sega Rally 2 Native, filled from phase 1
tests/         one program per test, run by ctest (build.bat)
tools/         game.py (the install), peinfo.py, decompile.py + ghidra/, spb_run.py, spb_screen.py
out/           generated (decompilations, traces, screenshots): git-ignored
```

Nothing of the game is in the repository: no program, DLL, data, or anything made
from them. The recompiled code is generated into `build/` on the player's PC.
