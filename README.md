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

<p align="center">
  <img src="docs/img/california_beach.jpg" alt="Racing along the beach road in California under the sun, with the co-driver sign of the next bend, in true widescreen with the HD HUD" width="100%">
</p>

> [!NOTE]
> More options (motion between frames, ray tracing, surround sound) are on the way: the menu shows them as COMING SOON until they are done.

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
- **Achievements and records**: 27 achievements, from finishing a race to busting all 18 radars, with a
  notice as you get them; RECORDS in the main menu has them with your totals and your best laps.
- **ENHANCED EDITION or 1998 ORIGINAL**: the new menus and graphics, or the game as it was, with its
  own main menu.

<table>
  <tr>
    <td><img src="docs/img/jungle_road.jpg" alt="Chasing a rival down a red dirt road through the jungle"></td>
    <td><img src="docs/img/stone_tunnel.jpg" alt="Side by side with a rival under the torch-lit stone arches of a tunnel"></td>
  </tr>
</table>

## ⚠️ Game not included

- Your own **[GOG edition](https://www.gog.com/game/speed_busters)** of Speed Busters (`SpeedBusters.exe` of 1999-10-05, with `RenderD3D5.dll`).
- The 1999 retail CD is a different program and will not work. The install is checked when the game is built.

## Install

<p align="center">
  <a href="https://github.com/snicolast/NicoLauncher-Hub"><img src="docs/img/nicolauncher.png" alt="NicoLauncher" width="480"></a>
</p>

You need Windows 10/11 (64-bit) and a GPU with a Vulkan 1.3 driver (most from 2016 on).

Install it with **[NicoLauncher](https://github.com/snicolast/NicoLauncher-Hub)**, a free app that
downloads, builds, updates and starts the game for you. No Visual Studio, nothing to set up by hand.

1. Download NicoLauncher, either one:
   - **[NicoLauncher-setup.exe](https://github.com/snicolast/NicoLauncher-Hub/releases/latest/download/NicoLauncher-setup.exe)**, the installer: run it.
   - **[NicoLauncher-portable.zip](https://github.com/snicolast/NicoLauncher-Hub/releases/latest/download/NicoLauncher-portable.zip)**, everything in one folder: unzip it anywhere and run `NicoLauncher.exe`
     ([portable mode](https://github.com/snicolast/NicoLauncher-Hub/blob/main/docs/portable.md)).
2. In the launcher, open **Nico SB**, press **Install** and, when it asks, choose the `SpeedBusters.exe` in your GOG
   Speed Busters folder. The game is read from there and that folder is never changed.
3. Press **Play**.

### Update

NicoLauncher tells you when there is something new. Press **Update**.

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

- Building it by hand, for developers: [docs/SETUP.md](docs/SETUP.md).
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
