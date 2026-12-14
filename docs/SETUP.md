# Setting up and building Speed Busters Native

Step by step, on a clean Windows 10 or 11 PC (64-bit). All the commands are for **cmd**
(Command Prompt), not PowerShell. The examples use `D:\Games\Speed Busters` for the game
and `D:\Dev\nicosb` for this repository: use your own folders.

## 1. The game: the GOG edition

Install **Speed Busters from GOG** and leave its files as they are. The build reads the
original `SpeedBusters.exe` (MSVC 6.0, linked 1999-10-05, with `RenderD3D5.dll`) and checks
its SHA256: only that exact program can be recompiled. The **1999 retail CD** (and the
archive.org copies of it) is a different program (Watcom, with RenderD3D6 / Render3Dfx /
rendergl3) where every function and address differs, and it is refused.

Check it at any time with `py -3 tools\game.py` (step 5 onwards): it prints which build it
found and where.

## 2. Tools

| What | Version | Notes |
|---|---|---|
| [Python](https://www.python.org/downloads/windows/) | 3.10 or later | Tick "Add python.exe to PATH" (the `py` launcher is installed too). The Microsoft Store alias does not count. |
| [Build Tools for Visual Studio 2022](https://visualstudio.microsoft.com/downloads/#build-tools-for-visual-studio-2022) | 2022 (17.x) or later | Workload **Desktop development with C++**, keeping its **MSVC x64/x86**, **C++ CMake tools for Windows** and **Windows 11 SDK** components ticked. VS 2017/2019 are not used. Any full Visual Studio 2022 edition works as well. |
| [Ghidra](https://github.com/NationalSecurityAgency/ghidra/releases) | 12.2 | Unzip it anywhere, e.g. `C:\Apps\ReverseEng\ghidra\ghidra_12.2_PUBLIC`. |
| JDK | 25 | For Ghidra 12.2, e.g. [Eclipse Temurin 25](https://adoptium.net/temurin/releases/?version=25) (x64, zip or msi). |
| [Git](https://git-scm.com/download/win) | any | To clone the repository. |

CMake, Ninja, glslang and the Vulkan headers come with Visual Studio or with the repository,
and SDL3 is downloaded by the build itself (`third_party\deps.txt`). No Vulkan SDK is needed;
to play you need a graphics driver with Vulkan 1.1.

## 3. Python packages

The recompiler needs **capstone** and the function list needs **pyghidra**. Install them
into the same Python the build uses (`py -3`, which `build.bat` tries first):

```
py -3 -m pip install capstone
py -3 -m pip install --no-index -f "C:\Apps\ReverseEng\ghidra\ghidra_12.2_PUBLIC\Ghidra\Features\PyGhidra\pypkg\dist" pyghidra
```

The second line installs the PyGhidra that comes with your Ghidra (use your own Ghidra folder),
so that the two always match; `py -3 -m pip install pyghidra` from PyPI also works.

## 4. The repository

```
git clone https://github.com/snicolast/nicosb.git D:\Dev\nicosb
cd /d D:\Dev\nicosb
```

## 5. Tell it where the game is

```
py -3 tools\game.py --set "D:\Games\Speed Busters"
```

It writes `game.path` (git-ignored) and prints the build it found: it must say
`GOG edition (MSVC 6.0, 1999-10-05, RenderD3D5)`. Every tool and the game itself read
`game.path` from now on. A GOG install in its usual folder is also found by itself, but
setting it is the safe way. Do this **before** step 6: the function list reads the game's
exe from there.

## 6. The list of the game's functions (Ghidra, once)

Ghidra is found in `C:\Apps\ReverseEng\ghidra\ghidra_12.2_PUBLIC` and the JDK in
`C:\Apps\ReverseEng\jdk\jdk-25...`. Anywhere else, set `SPB_GHIDRA` (the
`ghidra_12.2_PUBLIC` folder) and `JAVA_HOME` (the JDK folder; its path must contain
`jdk-25`, as Temurin's and Oracle's do) in the same cmd window first:

```
set "SPB_GHIDRA=C:\Tools\ghidra_12.2_PUBLIC"
set "JAVA_HOME=C:\Program Files\Eclipse Adoptium\jdk-25.0.1.8-hotspot"
py -3 tools\ghidra_functions.py
```

It takes about a minute and ends with `NNNN functions -> ...\out\decomp\SpeedBusters.exe_functions.txt`.
Only `SpeedBusters.exe` needs it: the DLLs (`menu.dll`, `RenderD3D5.dll` and the two sound DLLs)
are translated without Ghidra. Run it again only if `out\` is deleted.

Without this list `build.bat` still finishes, but it says
`No function list ... building without the game's code`, and that `SpeedBusters.exe` cannot
run the game.

## 7. Build

```
build.bat
```

(`build.bat "D:\Games\Speed Busters"` does step 5 and the build in one go.) It translates the
game's code, downloads SDL3 the first time, builds the 64-bit `SpeedBusters.exe` in the
repository's folder and runs the tests. It ends with `Done: SpeedBusters.exe`. A first build
takes several minutes; later ones only rebuild what changed.

Run `build.bat` again after every `git pull`, and after any change to the recompiler or the
game code: it is the only build needed to play.

`tools\build_oracle.bat` is **not** part of this: it builds the 32-bit developer tools that run
inside the original game (spbloader, spbhook, the renderer proxy) to compare against it, and
nobody needs it to build or play.

## 8. Play

```
SpeedBusters.exe
```

from the repository's folder (or a double click on it). The game is read from the folder in
`game.path`; settings and saves go to `save\` here. The first
launch after a new graphics driver shows "Compiling shaders" for a while.

## When something fails

- `Python 3.10 or later not found`: install Python from python.org (step 2), open a new cmd.
- `No module named 'capstone'` or `'pyghidra'`: step 3, with `py -3 -m pip`.
- `Speed Busters not found` or `not a Speed Busters install`: step 5 with the folder that has
  `SpeedBusters.exe` and `DataBin`.
- The game is reported as the retail CD or an unknown build: it is not the GOG edition, or its
  `SpeedBusters.exe` was replaced (a patch or a crack); reinstall it from GOG.
- `Visual Studio 2022 with the x64 C++ tools and CMake not found` / `no Windows SDK`: add the
  components of step 2 in the Visual Studio Installer (Modify > Individual components).
- Ghidra or Java errors in step 6: check `SPB_GHIDRA` and `JAVA_HOME` (a JDK 25, not a JRE or an
  older JDK).
- SDL3 does not download (proxy, antivirus): save the file from the URL in `third_party\deps.txt`
  into `third_party\downloads\` with the same name and run `build.bat` again.
