# Phase B: the recompilation

Goal: our own 64-bit `SpeedBusters.exe`, built on the player's PC from their GOG
`SpeedBusters.exe`, in which the 1999 program runs as C++ and everything around it
(the window, the 3D, sound, input, menus) is ours. The same shape as Sega Rally 2
Native: `tools/recomp.py` there turns the arcade board's PowerPC into C++ functions
over a `Ctx` (`src/runtime/ppc_rt.h`), and the hardware is replaced by the port's
own code. Here the "hardware" is Windows 98 and DirectX 5.

## What is translated, what is replaced

| | 1999 | the port |
|---|---|---|
| the game | `SpeedBusters.exe` (MSVC 6, its C runtime linked in) | x86 recompiled to C++ |
| its renderer | `RenderD3D5.dll` (MSVC 6, 69 KB of code) | recompiled too: it transforms, clips and lights, and hands Direct3D screen-space polygons, which our Vulkan renderer already draws (`src/video/vk_tl.inc`) |
| menus, sound, input, video | `CPA/DLL/menu.dll`, `WAV*.dll`, `DXinput5.dll`, `video/Video.dll` | recompiled where that is less work than knowing them, replaced where the Nico layer replaces them anyway (menus, input, video) |
| Windows and DirectX | kernel32, user32, DirectDraw, Direct3D, DirectInput, DirectSound | implemented by the port, only as far as these programs use them (the oracle's traces say how far) |

Recompiling the renderer instead of rewriting its 46 functions keeps the game's own
transform, clipping and culling exact; only its last step (Direct3D) is ours, and
that step is the one already proven in phase 1.

## The translation

- One C++ function per x86 function Ghidra finds (`tools/exe_inventory.py` counts
  what they contain). The registers, the flags and the x87 stack live in a `Ctx`,
  as Sega Rally 2's PowerPC registers do.
- The guest's memory is the 1999 program's own 32-bit address space: its image
  at 0x400000, its heap and stack. In the 64-bit program it is one reserved 4 GB
  region, and every guest address is an offset into it (`MEM(a)`). Compiled 32-bit
  and loaded into the original process instead, the same generated code uses the
  addresses as they are: that is how it is checked (below).
- Calls through pointers (the plug-ins' entry points, C++ vtables, jump tables)
  go through a table from guest address to translated function.
- x87: MSVC 6 has no SSE, every float is x87. Translated as an 8-entry stack of
  doubles with the precision and rounding control the game sets (it calls
  `_controlfp`; to be measured).
- Flags are computed only where something reads them (the usual lazy flags).

## How it is checked: function by function, inside the running game

The oracle already runs inside the original 32-bit process. A translated function
is built as 32-bit code and patched over the original (a jump at its entry), one at
a time or in groups; the game keeps running on everything else. A function is done
when the game behaves the same with it: the oracle's traces of the renderer calls
(`spb_render_proxy`) match, frame for frame, with and without it, and Sergi plays.
When every function is translated, the original program is no longer needed: the
same code is compiled 64-bit with the port's Windows and DirectX.

## Steps

1. Inventory (`tools/exe_inventory.py`, `docs/exe_inventory.md`): functions, x87,
   indirect calls, jump tables, imports, the C runtime's functions (Ghidra names
   the MSVC library ones), self-modifying code (should be none).
2. The translator for the common integer instructions, and the first leaf
   functions patched into the live game.
3. x87, jump tables, indirect calls; then whole call trees.
4. `RenderD3D5.dll` the same way: `python tools/ghidra_functions.py RenderD3D5.dll`,
   then `toolsuild_oracle.bat` makes `spb_recomp_render.dll`, which
   `spb_render_proxy.dll` loads after the original. The DLL is rarely at its own
   base (`menu.dll` takes 0x10000000 first), so the translation is relocatable:
   every operand the loader fixes up, call target, return address and jump table
   entry moves by `g_rb` (`RB` in the generated code).
5. The 64-bit program: the memory region, the Windows and DirectX the programs use,
   our window and Vulkan renderer; then the Nico layer (fixed pacing, SR2's menus,
   wheel, wide screen).
   Planned in `docs/phase5_plan.md`.
