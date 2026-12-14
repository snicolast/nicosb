<h1 align="center">Nico SB</h1>

<p align="center">
  <b>An unofficial, fan-made recompilation of the 1998 PC game Speed Busters.</b><br>
  Not an emulator or a wrapper: the original program, recompiled to C++ on your own PC from your own copy, with a modern Vulkan renderer.
</p>

> [!IMPORTANT]
> **Unofficial fan project.** Not affiliated with, endorsed or sponsored by Ubisoft or any of the
> car makers in the game. Nothing from the original game is in this repository: no program, no
> data, no music or voices. To play you need your own copy of the **GOG edition** of Speed Busters,
> and the game is built from it on your PC.

<p align="center">
  <a href="https://www.youtube.com/@snicolast"><img src="https://img.shields.io/badge/YouTube-@snicolast-red?logo=youtube&logoColor=white" alt="YouTube: snicolast"></a>
  <a href="https://buymeacoffee.com/snicolast8u"><img src="https://img.shields.io/badge/Buy_me_a_coffee-snicolast8u-FFDD00?logo=buymeacoffee&logoColor=black" alt="Buy me a coffee"></a>
</p>

> [!NOTE]
> Work in progress. The original program runs recompiled to 64 bits, its menus and races included,
> but building it still needs a developer's step (the list of the game's functions, made once with
> Ghidra). What the menus show as COMING SOON is not done yet.

## What you get

- **True widescreen**, 16:9, 21:9 and 32:9, not stretched: more of each track at the sides, and the
  HUD at the corners or in a 4:3 place in the middle (HUD POSITION).
- **Sharp picture** at any resolution: MSAA or FXAA, anisotropic filtering, RENDER SCALE, sharpen.
- **Sun light and shadows**, **HDR lighting**, ambient occlusion and **bloom**.
- **HD HUD**, redrawn for this port, in four sizes (HUD SIZE).
- **Smooth frame pacing**: VSYNC (ON, ADAPTIVE, OFF), MAX FPS, and SYNC TO MONITOR.
- **Gamepads and steering wheels**, plugged in at any time: vibration with the ground under the
  wheels, trigger rumble on Xbox One / Series pads, and the game's own force feedback on a wheel.
- **New menus** over the game at any time, and championships saved after each race.
- **ENHANCED EDITION or 1998 ORIGINAL**: the new menus and graphics, or the game as it was, with its
  own main menu.

## ⚠️ Game not included

You need your own **GOG edition** of Speed Busters (`SpeedBusters.exe` of 1999-10-05, MSVC 6, with
`RenderD3D5.dll`). The 1999 retail CD is a different program and is not supported. Nothing of the
game is in this repository; `tools/game.py` finds your install and checks it.

## Build

You need Windows 10/11 (64-bit), a GPU with a Vulkan 1.3 driver, Visual Studio 2022 Build Tools
with the C++ tools, Python 3.10 or later, and, once, Ghidra 12.2 with a JDK 25 to list the game's
functions. In cmd:

```
py -3 -m pip install capstone pyghidra
py -3 tools\game.py --set "D:\Games\Speed Busters"
py -3 tools\ghidra_functions.py
build.bat
```

The whole setup, step by step and with what to do when a step fails, is in
[docs/SETUP.md](docs/SETUP.md). The port's art (the HD HUD, the menus' pictures, the button
pictures) is downloaded by the build from [Nico HD Packs](https://github.com/snicolast/nicohdpacks).

## Menus

The main menu comes up first, and over the game at any time: **Esc** (or START on a gamepad) in a
race, **F1** anywhere. The game stands still meanwhile, and RACE MENU there is the game's own pause
(start the race again, leave it). **PLAY** goes straight to the arcade's cars and tracks, to a new
championship or to one saved (the 8 latest).

- **GAME**: the driver's name, who changes gear, and kilometres or miles. EXPERIENCE: ENHANCED
  EDITION, or 1998 ORIGINAL: straight to the game with its own main menu.
- **DISPLAY**: a window or the whole screen (also Alt+Enter or F11), ASPECT, HUD POSITION and HUD
  SIZE, ANTI-ALIASING, ANISOTROPIC FILTER, RENDER SCALE, VSYNC and MAX FPS.
- **AUDIO**: the volume of it all, of the music, the effects and the engines.
- **CONTROLS** and **WHEEL**: what is plugged in, the gamepad's buttons, the wheel's controls step by step.

They are kept in `save/settings.ini`. A `logo.png` and a `background.png` of your own in
`third_party/menu/` take the place of the drawn ones.

## Controls

| | Gamepad |
|---|---|
| Steering | left stick or d-pad |
| Accelerator, brake | RT, LT |
| Gear up, down | RB, LB |
| Nitro, horn | A, B |
| Hand brake, camera | X, Y |
| Reverse | Back with the car stopped, then the accelerator; RB to leave it |
| Our menu (the pause) | START |
| Menus | d-pad or left stick, A to accept, B to go back |

The keyboard keeps working. OPTIONS > CONTROLS changes the car's buttons (`save/controls.ini`), how
strong the gamepad vibrates and the triggers' motors. For a steering wheel, WHEEL SETUP in
OPTIONS > WHEEL (or `SpeedBusters.exe --wheel-setup`) asks for each control in turn (pedals,
paddles, an H shifter, a hand brake, on any USB device) and keeps them in `save/wheel.ini`; the
`wheel.ini` of Sega Rally 2 Native works here as it is. An H shifter needs the manual transmission.

The wheel's force feedback (OPTIONS > WHEEL > FFB MODE) is the game's own by default (ORIGINAL).
ENHANCED, as Sega Rally 2 Native's, works the force out from what the car does instead: the tyres
pull the wheel where the car goes (heavy in the bends, light when the front lets go, into the
counter-steer in a slide), the ground under the wheels, bumps, and the game's own hits and landings,
each to its side, with SELF ALIGNING, ROAD FEEL, IMPACTS and DAMPER for their strengths.

## More

- **Graphics problem?** F9 saves a snapshot of the frame in `out\snaps\`: attach it to an issue.
- `SpeedBusters.exe --debug` shows DEBUG in the main menu: with TRACKS at ALL, ARCADE can choose
  every track, locked or not, for as long as the game runs. Nothing is saved.
- [How it works](docs/ARCHITECTURE.md), the [recompilation](docs/recomp_plan.md), the
  [64-bit program](docs/phase5_plan.md) and the [renderer](docs/render_abi.md).
- The HD HUD is drawn by `tools/make_hud_*.py` into `textures/hud/`; to change it for everyone, its
  pictures go to `nicosb/` in Nico HD Packs.
- Other recompiled games: [Sega Rally 2](https://github.com/snicolast/SegaRally2Native),
  [Virtua Cop 2](https://github.com/snicolast/nicovc2),
  [The Lost World](https://github.com/snicolast/LostWorldNative) and
  [Star Wars Trilogy](https://github.com/snicolast/StarWarsTrilogyNative).

## Support

If you enjoy the port and want to help with the time and tools behind it, you can buy me a coffee.
Entirely optional: it supports the work on this project, not the game, which belongs to its owners.

<a href="https://buymeacoffee.com/snicolast8u"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" alt="Buy Me a Coffee" height="50"></a>

## License

The code in this repository is under the [MIT License, with additional terms](LICENSE). The
libraries and fonts in `third_party/` keep their own licenses. The port's own art (the HD HUD, the
menus' pictures, the gamepad button and wheel pictures) is in
[Nico HD Packs](https://github.com/snicolast/nicohdpacks), downloaded when the game is built; the
button pictures are [Controller Input Icons](https://opengameart.org/content/controller-input-icons)
by ElDuderino (CC0), and the PlayStation-style ones were drawn from their shapes.
The game itself (program, data, music and voices) is not included and stays the property of its
owners: you need your own copy of the GOG edition.

**No prebuilt downloads.** The license does not allow anyone to share a compiled build of this
port, the game's files, or anything made from them. I have never published any of them: everyone
builds the game themselves from their own copy. Any ready-to-play download you find elsewhere is
not from me, breaks the license, and is at your own risk.

<sub>A fan project for personal use, not affiliated with or endorsed by Ubisoft. Speed Busters is a
trademark of its owners.</sub>
