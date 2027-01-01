# Step 5: our own 64-bit program

Where phase B stands (2026-12-02): every function of `SpeedBusters.exe` (2,843:
Ghidra's 2,445 and 398 more that are only reached through pointers, which the
translator finds itself) and of `RenderD3D5.dll` (163 of 164; 0x10007780 stays
native, `KEEP_NATIVE` in `tools/x86recomp.py`) runs translated inside the
original 32-bit process, and the game plays right at 60 and 120 frames a second. The original program still provides
the process, the image's data, Windows, DirectX and the other plug-ins. Step 5 is
the program that needs none of that: the translated code compiled 64-bit, the
1999 program's address space as a region of ours, and the Windows, DirectX and
plug-in calls answered by our own code. The player's `SpeedBusters.exe` is still
needed, but only as input to the build (code to translate, data to load); it never
runs.

## What the program uses: the inventory

From the import tables (2026-12-01) and the oracle's `GetProcAddress` log:

| module | imports (names) | what for |
|---|---|---|
| `SpeedBusters.exe` | KERNEL32 119, USER32 48, ADVAPI32 3, VERSION 3, WINMM 2 (`timeGetTime`, `waveOutGetDevCapsA`), DINPUT 1 (`DirectInputCreateA`), GDI32 1, COMCTL32 #17, WSOCK32 #116 | files and ini (`GetPrivateProfile*`), heap, threads and events, timing (`QueryPerformanceCounter`), the window and its messages, the graphic options dialog, the registry |
| `RenderD3D5.dll` | DDRAW 3, KERNEL32 9, USER32 9, MSVCRT 16 | DirectDraw and Direct3D (COM, through `DirectDrawCreate`), the C runtime's `malloc`, `qsort`, `rand` |
| `CPA/DLL/menu.dll` | KERNEL32 66, USER32 17, WINMM 6, GDI32 6 | the menus (`master.mrc`), text with GDI fonts, timers |
| `CPA/DLL/DXinput5.dll` (+ `Iforce2.dll`) | DINPUT 1, IFORCE2 3, KERNEL32 64 | keyboard, joystick, force feedback |
| `CPA/DLL/WAVx2BVR.dll`, `APMmxBVR.dll` | DSOUND 2, WINMM 2, KERNEL32 | sound buffers (PCM, ADPCM) on their own threads |
| `video/Video.dll` | OLE32 4 (`CoCreateInstance`), KERNEL32 53 | the intro videos (DirectShow) |

What the game resolves from its plug-ins at run time: `DINPUT_ReadKeyboardBuffer`
(DXinput5), ten `_SND_fn_*Sxd` functions each from WAVx2 and APMmx, two
`_ADI_fn_*` from menu.dll. The renderer's 46 exports are `docs/render_abi.md`.

Which of the imported functions are really called, with what, is the first job of
milestone 1 (below): an import log in the oracle (`spbhook.dll` already patches
imports; it logs every call to a listed set with its arguments, per run).

## How: the shape

As Sega Rally 2 Native (`src/runtime/`, `tools/recomp.py`): one host program with
the translated code as a library of C functions over a `Ctx`, and the "hardware"
implemented by the host. Here the hardware is a slice of Windows 98 and DirectX 5.

- **The guest's memory.** One reserved region of 4 GB, `g_guest` (`SPB_GUEST_BASE`
  in `src/recomp/x86_rt.h`: `GUEST(a)` is `g_guest + a`). Into it: the exe's
  sections at 0x400000 (`.data` is 2.9 MB of mostly zeroes), the renderer's at an
  address of our choosing (the translation is relocatable since #13, `g_rb`), a
  guest heap (`HeapAlloc`, `malloc` of the static CRT and of the renderer's
  MSVCRT), one guest stack per guest thread, and room for what the APIs hand back
  (COM objects' vtables and data, `DDSURFACEDESC.lpSurface`, file buffers).
- **Calls out of the translated code.** `rt_call` today calls native code for any
  address it has not translated. In the 64-bit program there is no native guest
  code: every import slot (the IAT) and every function pointer the APIs hand back
  holds an address in a "thunk page" of the guest region, and `rt_call` to such an
  address runs our C++ implementation of that API with the `Ctx` (arguments on the
  guest stack, result in eax, stdcall pop). A call to anything else is a bug and
  stops with its address.
- **COM.** DirectDraw, Direct3D, DirectInput, DirectSound objects are guest memory
  holding a vtable of thunk addresses, so the game's `call [ecx+0x18]` lands on our
  method. Their state lives on the host side.
- **Threads.** The exe and the sound plug-ins create threads (`CreateThread`,
  events, semaphores). Each guest thread is a host thread with its own `Ctx` and
  guest stack; the synchronisation objects are host ones behind guest handles.
- **The plug-ins.** `RenderD3D5.dll` translated (done). The others either
  translated the same way (`--module`) or replaced at their export level, which is
  small: the sound ones are translated too (milestone 5), DXinput is replaced by
  SR2's input (`inputs.cpp`, `gamepad.cpp`, `wheel.cpp`), the menus by the Nico
  frontend in phase C. Translating first keeps the original behaviour checkable;
  replacing is the Nico layer.

## Milestones

Each ends in something that can be run and checked, and its own pull request.

1. **The import log.** The oracle logs every call to the imported functions above
   (counts per run, the first calls' arguments), for a menu-to-race run. Output:
   `docs/api_inventory.md`, the list of APIs to implement, how much of each.
2. **The host skeleton** (done, 2026-12-02: `src/runtime/guest.cpp`,
   `winapi_kernel32.cpp`; `SpeedBusters.exe --boot-test` is ctest's `boot`, and
   `--go` runs on to the first function missing, `WINMM!timeGetTime`).
   `src/runtime/`: the guest region, the exe's image loaded
   into it, the translated code built 64-bit (`SPB_GUEST_BASE`), the thunk page and
   `rt_call` dispatch, a guest heap and stack. The entry point (the CRT's
   `WinMainCRTStartup`) runs translated until the first API it needs that is not
   implemented, and stops naming it. A test runs the CRT's startup to `WinMain`.
3. **KERNEL32 and files** (done, 2026-12-04: `game_files.cpp`, `guest_modules.cpp`,
   `winapi_*.cpp`; ctest's `game_files`, `guest_threads` and `dialog`, and `--go`
   runs on to `USER32!LoadIconA`, the first thing the game's window needs).
   Heap, files and the ini, time, threads and their synchronisation. `WinMain` goes
   through its graphic options dialog, which we answer, and on to the function that
   makes its window (0x482d40). "What milestone 3 settled", below, has the choices.
4. **The window and the renderer** (done, 2026-12-04: `src/video/`, `winapi_window.cpp`,
   `winapi_ddraw.cpp`, `winapi_d3d.cpp`; ctest's `menu`, and `tools/host_run.py` for longer
   runs). USER32's window and messages over ours; DirectDraw and Direct3D as our Vulkan
   renderer, fed by the translated `RenderD3D5.dll` (its last step,
   `DrawIndexedPrimitive` and `DrawPrimitive`). The menus and the selection screen are the
   oracle's, and a whole race runs, without sound. "What milestone 4 settled", below.
5. **Sound and input.** The sound is done (2026-12-04: `winapi_dsound.cpp`, `src/audio/`):
   the game's own sound DLLs, translated, over our DirectSound. "What milestone 5 settled",
   below. The gamepads and the wheel are done too (2026-12-04: `inputs.cpp`, `gamepad.cpp`,
   `wheel.cpp`, `bindings.cpp`, `winapi_menu.cpp`), tried with SDL's virtual ones only: no real
   pad or wheel yet. So is the force feedback (2026-12-05: `force_effects.cpp`).
6. **The rest.** `menu.dll` (translated, or its few exports), `Video.dll` (our
   decoder or skipped), the registry and version queries, network calls answered
   "no network". Test: the whole game from the title to the end of a
   championship, as the 32-bit game; then phase C (the Nico layer).

## What milestone 3 settled

- **`menu.dll` and `RenderD3D5.dll` are needed before the first window.** The exe's
  memory manager, its error handling and its clock are `menu.dll`'s (128 functions
  by `GetProcAddress`, 0x459620), and the dialog asks each `render*.dll` which cards
  it finds (0x4691f0). Both are translated into the program like the exe. Their
  functions are found without Ghidra: a DLL's exports, entry point, direct calls and
  the addresses its relocation table lists (`discover` in `tools/x86recomp.py`). For the
  renderer that gives Ghidra's 160 but one that nothing refers to (0x100094e0), and
  the 4 only reached through pointers; for `menu.dll`, 1,670 (one is left out, a wait for
  the VGA's retrace through port 0x3da that Windows NT never allowed).
- **The exe's functions are found the same way** (2026-12-14), so no player needs Ghidra:
  from its entry point (and the few the port's own code names, `EXE_SEEDS`), everything
  that is called, and then the addresses in the code and the data that point into the code
  and into no function's middle. The exe has no fix-ups to tell a pointer from a number,
  so only the functions something calls bound a switch's table. With a Ghidra list in
  `out/decomp` the build says which of its functions were not found; `--ghidra` uses it.
- **Addresses are the same in every run**: `menu.dll` at its own 0x10000000, the
  renderer at 0x11000000, the rest above 0x14000000. A DLL that is freed and loaded
  again starts from its file, as on Windows (the dialog loads and frees the renderer
  before the game does).
- **The game's folder is `C:\SpeedBusters`** for the game, wherever the install is.
  It reads from `save/` what it wrote before and from the install otherwise, and writes
  only to `save/` (next to the program; `SPB_SAVE_DIR` for the tests). A file it opens to
  change is copied there first; one it deletes is hidden by a marker there. So the player's
  options and progress in the original are where ours start from, and the install is never
  touched. Anywhere else on the disk there is nothing, and the log says what it looked for.
- **The dialog is not on screen.** Its procedure is the game's (0x46ad40): it fills the
  controls from `SPB.ini` and reads them back on OK, and our controls only remember.
  Options are chosen in `SPB.ini` until our own menus (phase C).
- **The registry is empty**, the environment too, and the version is what the original is
  told on Windows 10 and 11.
- **DirectDraw shows one card, ours**, with the abilities the game's callbacks look at
  (0x10007f20, 0x10007d90) given as present. They are written by hand, not taken from a
  real card: milestone 4 compares them with what the oracle's Windows answers.
- **Errors**: a message box before the game has its window, `DebugBreak` and any function
  of Windows we do not have stop the run, named, from whichever thread. `SPB_API_TRACE=1`
  prints every call to Windows with its arguments and result.

## What milestone 4 settled

- **One renderer for both programs**: `src/video/vk_present.c`, `vk_tl.inc` and `tl_frame.c` are
  what the oracle's own 3D was, now built by both. The oracle feeds it from its hooks on
  Windows' Direct3D (`oracle/tl_capture.c`), the 64-bit program is that Direct3D
  (`winapi_d3d.cpp`). Our build compiles the shaders with `third_party/glslang`, as SR2's does.
- **The window is a plain Win32 one** (`src/video/window.cpp`), not SDL3's: the game's own
  message loop runs on it, and the oracle's renderer already drew in one. Twice the picture's
  size to start with, resizable, Alt+Enter or F11 (Sega Rally 2 Native's) for the whole monitor; `SPB_WINDOW=640x480` fixes it.
  The game believes in a window as big as its picture at 0,0, and gets the mouse in its pixels.
- **The game runs in its windowed mode** (`WINDOWED=1` is answered for the bare `SPB.INI` the
  renderer asks for): it draws in a back buffer and copies it to the screen (0x100108c0 in the
  renderer), and that copy is our present. A page it wrote there goes under the frame's polygons.
- **What the card says of itself** is what Windows 11 answers the game on the test PC, taken with
  `ddprobe.exe` (`oracle/ddprobe.c`): the capabilities, the texture formats in their order and the
  first render states. The video memory is 496 MB, since the game keeps 29 bits of it (0x10010fe0).
- **`DXinput5.dll` is ours at its exports' level** (`winapi_dinput.cpp`): keyboard and mouse
  buttons from the window's messages. The game is told there are no joysticks. `DINPUT.DLL` must be
  there too, or the game asks for DirectX 6.
- **Functions only called by functions found through pointers** were missing (6, the C runtime's
  exit among them): the translator follows them too now.
- **Compared** with Windows' Direct3D in the 32-bit program: the main menu differs by the
  pointer; the selection screen's page is the same; in the race, the fog (docs/render_abi.md, "Our
  own 3D"). What that comparison found wrong in our renderer is fixed for both programs.
- **Known to be missing**: the game's screenshot key (0x46f1f0, `fn_vScreenCapture`) reads the back
  buffer, where our polygons are not, so its `SBSHOT*.TGA` would not have them. F9's snapshot is
  the 32-bit program's only.

## What milestone 5 settled

- **The sound DLLs are the game's**: `WAVx2BVR.dll` (samples, at 0x12000000) and `APMP5BVR.dll`
  (ADPCM, at 0x13000000), translated like the others. `APMmxBVR.dll` is the same decoder with
  MMX, which the translator does not do, so `cpuid` says there is none (the game's only one,
  0x4a03d0) and the game loads the other.
- **DirectSound is ours** (`winapi_dsound.cpp`): its buffers are guest memory, mixed in steps of
  10 ms at 44.1 kHz by a thread that goes by the clock, so positions move as a card's do. What is
  mixed goes out through SR2's `AudioOut` (WASAPI). SR2's two front and two rear channels
  are not for this game: `Speakers::Front` plays the mix as it is, at its own level.
- **Compared** with the 32-bit program, what each process plays recorded from Windows in a race
  (2026-12-04): the levels of both channels are the same while the race loads and starts, the
  music stays in step (within 1 ms in 20 s), and nothing clips or cuts. The engines and the
  effects are only as alike as two races are.
- **A jmp that is a whole function** (the linker's table of them, at the start of `WAVx2BVR.dll`)
  is a tail call to another one, which has its own bounds (`thunks` in `tools/x86recomp.py`).
- `SPB_AUDIO_DUMP=<file>` writes what is mixed as a .wav.
- **MENU MUSIC** (AUDIO, settings.ini `menu_music`; Sega Rally 2 Native's name and hint, and its `MenuMusic`, now in
  `src/audio/menu_music.cpp`): the game's menu music in our menus, which had none. The game only starts it on its
  own main page (behind ours, frozen) and so it began from the start on the car choice. It is the longest stream
  of `DataBin/RESSON/Bnk_17.bnm` (97 s, Ubisoft's APM: IMA ADPCM, high nibble first, a byte of each channel in
  turn), decoded from the player's install when the menu opens (`third_party/menu/music.wav` instead, if there is
  one). It is mixed with the game's sound (before VOLUME, not frozen with the game), comes in in a second and goes
  on through the car and track choice while the game's own music buffer (its 0.8 s one) is hushed; when a race
  starts (`race_on`) it goes in half a second, and the game's is heard again once it is silent (the race's music
  starts after seconds of silence as the race loads; 10 s at most). Its level is the game's: decoded it matched
  the game's mix on the car choice (correlation 0.998), at 0.94 of full scale on the left and 0.97 on the right at
  MUSIC 10, and in step with MUSIC (its 0..255; 5 is half). 1998 ORIGINAL: none.
- **The controllers are SR2's**, with its names and its files in `save/`: `wheel.ini` is the same
  (an SR2 one works here), `controls.ini` only has the pads' part. A thread of their own reads them
  (`inputs.cpp`) and knows nothing of the game.
- **They drive the car's commands, not a joystick of DirectInput's** (`winapi_dinput.cpp`). The 10
  commands the exe reads once a frame (0x7897e8, 0x465550) can each have an axis, a button and a key;
  ours are tied to the first two while a controller is plugged in, as a wheel's. So the game's own
  analog steering, accelerator and brake are used (0x496a00, 0x496560, 0x496720), there is nothing to
  set up in its options, the keys still work, and a controller can come and go in a race.
- **An H shifter and reverse**: the game only has one gear up, one down, and the R key. The stick's
  gear is reached by shifting until the gearbox is in it (0x491de0: 20 automatic, 21 the gear, 8
  is reverse). The manual gearbox is an option of the game's; for the tests it was forced in memory.
- **TRANSMISSION MANUAL did nothing** (found 2026-12-05): the game notes it in the player's flags when
  the race is set up (0x4735d0) but makes every car's gearbox automatic (0x490b10) and never changes
  that. When our menu told it MANUAL, the player's gearbox is made manual as the race starts
  (`start_forces`); 1998 ORIGINAL is left as it was.
- **The menus were made for the mouse**: most of their buttons name no neighbour for the arrow keys.
  From a pad or a wheel an arrow takes the pointer to the nearest button that way, and back presses
  the page's own BACK (`winapi_menu.cpp`). The keyboard is as it was. The pause menu is the exe's
  and works with its own keys.
- `SPB_FAKE_PAD`, `SPB_FAKE_WHEEL` and `SPB_FAKE_SCRIPT` plug in virtual controllers and move them
  (`gamepad.cpp`, `wheel.cpp`); `SPB_INPUT_LOG=1` prints what the car makes of it.

## The force feedback

- **The exe works it all out, each frame** (0x45f990 to 0x460f40), from tables of the car (chunk 0x33 of
  its data) and the track (0x34), into a block at 0x7897f4; a thread of `DXinput5.dll` takes it from
  there. The block is made when a race starts (0x41b940) if the game has a joystick with force feedback,
  and ours has none: it is shown one for that call only, in every race, with the option on and its strengths at 100,
  `menu.dll`'s own values. The game's start and stop (0x7897c0, 0x7897c4) are ours, which is how a race
  starting, the pause and the end are known.
- **The effects are `whl.ifr`'s**, the file for wheels next to the DLLs: their waves, lengths, attacks and
  fades are in `take_forces()` (`winapi_dinput.cpp`). DirectInput gave them to the wheel one by one;
  Sega Rally 2 Native's wheel takes one constant force, so `force_effects.cpp` adds them up, on the
  controllers' thread (every 4 ms: the nitro's period is 20 ms).
- **The weight of the steering is a spring** that the game changes all the time: about 1 of 1 at speed on
  the road, less on sand, 0 in the air. It goes to the wheel's own spring (`wheel_set_spring`, the only thing
  SR2's `wheel.cpp` did not have), with GAIN, when it is stronger than CENTRING SPRING.
- **Left out**: `SkyAndIce_FX`, a damper below 0 (SR2's wheel has none), and `Acceleration_FX`, which the
  DLL only gives to joysticks.
- The side was checked in the pictures of a race: the fence on the right gives a push from the right.
- `SPB_FFB_LOG=1` prints each effect and what the wheel is asked for.
- **FFB MODE ENHANCED** (`ffb_model.cpp`, Sega Rally 2 Native's model): the force from the car instead, once a
  physics step, for the wheel only (the pads keep the game's effects). The car object has no velocity: the
  position's change over a step is used (+3f0, metres, z up; its length matches the speed +474 to 1 %), with
  the axes ahead (+3fc) and to the left (+408, whose z is the roll), and the front wheels' angle (+20, - to the
  left) and full lock (+0c, 0.349 rad). Found by writing the object out every frame of autopilot races
  (California). The hits are the game's own events, with their side. The model counts in seconds, with the game's
  own frame time (0x66c87c) of the step the car last moved with, so it feels the same at 30 and 120 frames a second
  (`tests/test_ffb_model.cpp`); it steps with the car stopped too, and without the force block (no hits then). Not known yet: which of the force block's
  four grounds is a front wheel (the grip is the four's), the wheels' speeds (no locking or spinning), the
  suspension (no ENHANCED PLUS).

## The gamepad's vibration

- **SR2's parts and weights** (`pad_rumble.cpp`), from the same effects as the wheel's, but for the ground.
- **The ground is what each wheel is on**, each kind with a texture, as SR2's. 0x45f990 leaves the four kinds in the
  force block every frame (+50, +64, +78, +8c; b in the air). They are numbers of the track's own table, Terrain.Bin
  (chunk 0xcccccccc of its Data.Bin, at 0x64ed88 in a race: 10 of 100 bytes; grip, how it holds the car, drag, the
  colour and the flags of what the wheels throw, the sounds), so `ground_of` (`winapi_dinput.cpp`) names them by what it
  says: road, worn road, rough (kerbs, planks), dirt, gravel, grass, soft (sand, mud), snow. Looked at in races in
  California, Louisiana and Mexico. The other four tracks, locked in our save, only by their tables, the names not
  checked in a race. Not used: the game's force for the surface, a wave of 2 to 4 a second much the same on all of them.
- **New York's table of surface forces (FFBTrack.bin) is rubbish** in this edition's file, not numbers: strengths over
  10000 are not taken for the wheel, as DirectInput refuses them.
- **The slides are ours**, as SR2's: where the car points against where it goes. The game has both in the
  car's object (a word of 16.16 each): 3f0 the place, 3fc its axis ahead, 474 the speed in m/s. Found in a race
  recorded with `SPB_INPUT_LOG`: the place moves 3fc's way in a straight line, and at the speed of 474.
- **Left out**: SR2's wheelspin (the speed of the wheels was not looked for).
- `SPB_RUMBLE_LOG=1` prints what is sent.

## Our menus

- **PLAY takes as long as the game's files** (some 0.1 s on the test PC; it was 8 s): the game measured the processor,
  1 s in `menu.dll` (0x1003fc50) and 7 in the exe (0x45c9d0), for nothing that is in use.
  `guest_modules.cpp` answers at once and says what would look at it. `SPB_ORIG_CPU_TEST=1` measures again.
- **SR2's frontend** (`src/ui/`), drawn on the CPU and put on the screen by `vk_ui.inc`. Its art and
  its arcade parts (records, race set-up, credits, RESTORE ORIGINAL) were left there. An option that
  does nothing yet is an `OPT_SOON` row of `OPTION_TABS`, with its name and what it will do; nothing
  of it is in `settings.ini` until it works.
- **RENDER SCALE and ANTI-ALIASING** (`vkp_set_supersample`, `vkp_set_msaa`: NicoEngine's `R3DRenderer`
  has the same two, and the settings are The Lost World Native's). The polygons are drawn in an image of
  ours (`t_color`, and `t_color_ms` with MSAA), scaled to the window after; both change from the next frame on.
  The HUD is among the game's polygons, so it is scaled too. MSAA alone leaves the outlines that are in the
  textures (trees, fences: the colour key) as they were, so there it is the samples covered that the key decides
  (`key_coverage` in `tl.frag`). Off and 100% draw as before, and 1998 ORIGINAL has neither. Direct3D's
  half pixel is half of one of ours, not of the game's: in a large window the left and top edges were left empty.
- **ANISOTROPIC FILTER** (`vkp_set_aniso`: NicoEngine's `set_aniso`, The Lost World Native's setting). The game
  has no mipmaps, so ours are made from each texture as it comes (`tl_mips`). In a race in California only the HUD's
  letters are a sheet of several pictures, and they are never drawn small, so nothing runs into its neighbour. They are of two
  kinds, as a texture's key can be any colour (magenta, a dark green) and some polygons draw it
  without the key: with the key its pixels count for nothing. Far away a tree's alpha is the share of the pixel it has, so it
  is that many of MSAA's samples; without MSAA thin fences would be gone, and count for more the smaller they are. How fast the
  texture goes by is taken at the pixel's middle: at the centroid it jumps at a polygon's edge. OFF is the original's
  bilinear filter, and 1998 ORIGINAL has that.
- **ASPECT and HUD POSITION** (`vkp_set_view`; The Lost World Native's `aspect` and its five values, Sega Rally 2 Native's
  ratios, hints and `hud`). The game has its own 16:9, SPB.ini's `USE_16x9` (the exe's 0x5f4690 & 0x2000, read each race
  frame at 0x475900): the race drawn 16:9 between black bars in the 4:3 frame, for a television that zooms in, with the HUD
  inside it (RenderD3D5's 0x10003060 cuts the view's height to its width x 0.5625). ASPECT above 4:3 sets that bit and shows
  only the band, at the frame's own scale; the views that have it are noted in `_Affichage3D@28`, so the menus, the results
  and the camera that has no 16:9 (mode 4) stay 4:3. Wider (21:9, 32:9, AUTO; as wide as the window, between 16:9 and that):
  the screen's view is given more pixels across, from 0, as the renderer clips at twice its centre whatever its left, and the
  cut that keeps the band as high. The projection is the same, so more is seen at the sides (the TL vertices reach x 839 at
  21:9) and Vulkan draws past the 640 of the frame. The HUD is the renderer's letters, needles and pictures
  (`fn_vDisplayForGrndPolice@28`, `...PoliceRot@36`, `fn_vDisplayPoliceQuadrilatere@4`), drawn at once: what each draws in
  its third of the 640 goes to the HUD's place, as Sega Rally 2 Native's: the picture's corners (WIDE: with a wider view the
  right third out to the right edge, the middle third half as far) or a 4:3 picture's in its middle (4:3, at 16:9 too).
  A window narrower than 16:9 (a 16:10 monitor's) is filled, as Sega Rally 2 Native's ASPECT is a most: the view as wide
  and its band higher (cut 1/shape, up to the whole frame at 4:3), so more is seen above and below; the game itself puts
  the HUD's top and bottom at the band's edges. It draws the HUD from the 4:3 frame's layout made as low as the band
  (0.75 in 16:9) but as wide as in 4:3, so it came out flattened (the gauges were ovals); outside 1998 ORIGINAL each piece
  is made as much narrower (`tl_frame_place`), towards the side its third is at, so it keeps its shape. A mirror's view is not made wider. The window is first given 16:9 at most, and the monitor's modes of Sega Rally 2
  Native's shapes are offered. 1998 ORIGINAL leaves the bit as its SPB.ini has it, and still shows the band when it is on.
- **HUD SIZE** (DISPLAY, settings.ini `hud_size = small / medium / large / extra_large`; Sergi's, none of the other
  ports has it): 0.8, 1 (the game's), 1.25 and 1.5 times the HUD's size. In `hud_out`, after HUD POSITION has placed a draw call by the third
  of the frame it is in, it is made that much larger across from the same side (left, middle or right) and up or down
  from the band's top (its middle up to 0.28 of the band), middle or bottom (from 0.6), so a dial's or a box's pieces
  stay together and their gap to the edges grows with them. Measured in a race, the same in 16:9 and 4:3: CHECKPOINT
  0.07, the time 0.21, the start lights 0.29, the damage signs and percentages 0.36 and 0.5, the minimap's box from
  0.69. (By thirds the car's sign went with the top and the tyres' with the middle, and they met.) The damage signs
  (the right third's middle) are never made larger than at LARGE (1.25), Sergi's choice. With ASPECT 4:3 (no
  16:9 bit) the whole view is noted for it. 1998 ORIGINAL: 1.
- **VSYNC and MAX FPS** (`vkp_set_vsync`, `d3d_frame_rate`; Sega Rally 2 Native's values, hints and `vsync`/`max_fps`).
  The game measures each frame itself (0x477fa0: the time since the last one, in 1/65536 s at 0x66c87c) and Sleeps
  when it is shorter than 546 of those, so it draws 120 a second at most, and the race goes in real time at any rate.
  That limit stays: without it the race clock was still right at 350 frames a second, but the car gathered speed
  far more slowly (the physics are not made for so short a step). VSYNC picks the present mode (ON FIFO, ADAPTIVE
  FIFO_RELAXED, OFF MAILBOX, else IMMEDIATE) and remakes the swapchain; MAX FPS waits before each picture is
  presented (`pace` in `d3d_present`: Sleep, then the rest on the QPC). MONITOR is the refreshes with VSYNC, and that
  many a second without it; UNLIMITED is the game's own 120. Measured on a 60 Hz monitor: OFF + 30, 60 or MONITOR
  gives 30, 60 and 59 frames a second; OFF + UNLIMITED 116; ON or ADAPTIVE 60. MOTION (pictures between the game's
  frames, for monitors above 120 Hz) is still COMING SOON. 1998 ORIGINAL is VSYNC ON, nothing of ours.
- **SYNC TO MONITOR** (GAME > EXPERIMENTAL; Sega Rally 2 Native's, `sync_to_monitor = 1`). With VSYNC ON the
  game's frame clock (0x477fa0) is ours (`frame_clock` in `guest_modules.cpp`): each frame's step is a whole number of
  refreshes (as long as DWM says one is, `window_refresh_period`), added up so that they keep to the time that went by,
  as emulators synced to the monitor do. The game's own reads the time whenever its loop gets there: with VSYNC ON at
  60 Hz its steps went from 458 to over 4000 (1/65536 s) in a race, ours are 1093 or 1094, and 4.003 s of game for
  4.003 s of clock. At most 120 a second, as the game's own (every other refresh above 120 Hz), and MAX FPS too. A gap
  of a quarter of a second or more is a step of 0x514, as the game's own.
- **The window's title** (`title_stats` in `winapi_d3d.cpp`, Sega Rally 2 Native's words): once a second, pictures
  a second, the game's frame, its polygons, and in ms a picture the game (between pictures), render (ours) and GPU
  (waiting for the GPU and the screen; `vkp_take_waited`). MAX FPS's own waits count in none of them.
- **Pictures waiting for the screen** (`vkp_set_queue`, `queue_present` in `vk_present.c`; Sega Rally 2 Native's
  `limit_queue`). With VK_KHR_present_id and _wait, after each present the game waits until no more than N pictures are
  still to reach the screen: 2 (Sega Rally 2 Native's), 1 with SYNC TO MONITOR, so the game's next frame starts as this
  one reaches the screen, the least latency VSYNC can have. Two missed refreshes within 2 s: one more for 10 s. On the test PC,
  windowed at 60 Hz, 1 missed one refresh in 30 (58 frames a second) and so goes to 2 most of the time; 2 keeps 60.
  1998 ORIGINAL: the whole swapchain, as before. SPB_QUEUE=N tries another.
- **The window is made by us before the game runs** (`menu_host.cpp`), and the game's `CreateWindowEx`
  gets the same one. The menus are shown by the window's thread, which is the game's first: from where
  the game takes its messages, never inside the window procedure, where the engine's `SendMessage`
  could be waiting for an answer.
- **The game stands still under the pause** (`guest_freeze`): each of its other threads at its next
  call out of the translated code. Its clock stops too, and its sounds where they are. In a race
  (2026-12-04) 10 s in the pause took 0.5 s of the race's clock, which is what the pictures compared are apart.
- **QUIT TO MAIN MENU and another EXPERIENCE start the program again** (`--after <pid>`): the game's
  memory is as it left it, and it was never made to start twice. Leaving so from
  its main menu left the same saved files as its normal end; after a championship race that is not checked.
  The one before keeps its window until the new one's menu is on the screen (an event named by its id),
  so the desktop is not seen in between (2026-12-06: the two windows were up together for 0.6 s, never
  none); the new one waits for it to end before the game runs.
- **The game's main page (page 0 of `menu.dll`) is never shown** (`menu_hides`): while the game is at it,
  ours is up. PLAY presses the game's own buttons there (`winapi_menu.cpp` has their numbers and the
  settings' places), so the game does all it did; LOADING stays until the next page is drawn. Its MAIN and BACK lead
  there, and so to ours. Multiplayer, deleting a saved championship and the keys of its options are only in 1998 ORIGINAL yet.
- **The game's menus are the engine's thread's**: the window's procedure only queues the mouse and the
  keys for it (0x418320, 0x418400). Buttons pressed from the window's thread crashed in
  `_Menu_PreparePage` (2026-12-04), so ours, and the gamepads' arrows, wait for that thread to have
  shown a picture (`menus_do`, `menus_work`).
- For tests: `SPB_MENU=0` goes straight to the game without them (as `tools/host_run.py` does),
  `SPB_MENU_KEYS=13,w,40` presses keys in them by itself, `SPB_MENU_DUMP=<file>` writes what
  they look like as a .bmp.

## HD HUD

- **A texture of a pack replaces the game's** (`src/runtime/texture_pack.h`, Sega Rally 2 Native's
  texture packs): each texture Direct3D is given is hashed as the renderer gets it (FNV-1a over its
  size and its 0xAARRGGBB pixels, after the colour key), and `textures/hud/<hash>.png` next to `res/`
  is drawn in its place, at its own size. HD HUD in GRAPHICS > GAME ART turns them on (ON in PC
  EDITION, OFF in 1998 ORIGINAL, settings.ini `hd_hud`).
- The pictures are drawn for this port, never made from the game's (LICENSE): `tools/make_hud_dials.py`
  draws the speedometer and the rev counter as vectors, 4 times larger, with the ticks where the
  game's are, since it draws the needles over them. They are kept in Nico HD Packs
  (`nicosb/`), as SR2's are (cmake/hd_pack.cmake).
- To find a texture's hash: `SPB_TEXTURE_DUMP=<folder>` writes every texture the game uses there once,
  as `<hash>.png` (out/, never committed). In a race (2026-12-05): the speedometer in KM/H
  9becd1f7fafa6e0f (128 x 128; in MPH ddd56159da006058), the rev counter acaad5f15f4ade07 (64 x 64), and a 256 x 256 sheet
  with the HUD's letters, digits and panels (POS, LAP, RADAR, LAST and BEST) 6f0061d381645e48.
- `tools/make_hud_sheet.py` draws that sheet again: every letter and digit in the box the game's has
  there (the gear's letter, POS and LAP, the times, the damage percentages are made of them), in a
  chrome italic with a black outline, and the panels' metal frames. The game takes a piece by u and v
  that are its pixels over 255, so it shows texels x * 256 / 255, and the digits from a pixel up and
  left of their ink: each piece is drawn inside what is shown (SEEN, logged in a race), or the
  outline was cut at a side. `tools/make_hud_panels.py` draws
  the boxes with gold words, other textures: CHECKPOINT d082329b3494e004 (128 x 64), and the
  minimap's box, POS a73b798b9c73eabc and LAP 9013b6670d5338ce at its top and bottom (128 x 32)
  and its sides 2f4963d233982cc4 (128 x 16, stretched between them). Their frames must meet:
  all four have the left side at x 0 to 4 and the right side ending at x 119.
- `tools/make_hud_signs.py` draws the signs: the damage diamonds (car 30916ae6bb191976, tyres
  0a055e72c5555941, 64 x 64), the co-driver's bend plate e7b5c10b14298210 (64 x 64; the game turns
  it for left bends) and WRONG WAY 55b3a2a2f45d73fa (128 x 32). WRONG WAY shows when the car faces
  back: in an automated run, gas from 21 s and left from 24 s to 28.5 s turned it round at the
  California start.

## How it is checked

The oracle stays: the same translated code runs in the original process with the
real Windows and DirectX. The renderer's traces (`spb_render_proxy`) of a run there
and of the same inputs in the 64-bit program must match call for call; the import
log of milestone 1 is also the reference for each API's arguments and results.
Each milestone's build is played on a 120 Hz PC as well as a 60 Hz one:
frame-rate-dependent bugs have only shown there.

## Open questions

- **Sega Rally 2 Native's host** ([SegaRally2Native](https://github.com/snicolast/SegaRally2Native)): its guest memory, its `rt_call` and its threading are the model to copy;
  milestone 2 starts by reading them.
- **0x10007780** (`KEEP_NATIVE`): in the 64-bit program it is translated, its calls answered by
  our DirectDraw, and nothing wrong has shown (milestone 4). Why it differs in the oracle
  is still not known.
- **The fog** that the race asks for is drawn by us and not by Windows 11's Direct3D
  (docs/render_abi.md, "Our own 3D"). Sergi has played with ours since 2026-11-29. Whether the
  cards of 1998 drew it, and which is the "original" look, is for phase C.
