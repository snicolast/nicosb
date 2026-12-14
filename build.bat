@echo off
rem Builds Speed Busters Native from your GOG edition of the game.
rem Usage: build.bat ["D:\Games\Speed Busters"]   (or set SPB_GAME_DIR; found by
rem itself when GOG installed it. Only needed the first time: recorded in game.path)
setlocal
cd /d "%~dp0"
rem Started with a double click (cmd /c): keep the window open at the end
set "PAUSE_AT_END="
for %%a in (%cmdcmdline%) do if /i "%%~a"=="/c" set PAUSE_AT_END=1
if defined SPB_NO_PAUSE set "PAUSE_AT_END="

call tools\find_python.bat || goto no_python
echo [1/5] Looking for Speed Busters
if "%~1"=="" (
    %BUILD_PY% tools\game.py || goto fail
) else (
    %BUILD_PY% tools\game.py --set "%~1" || goto fail
)
rem The game's code as C, from the player's SpeedBusters.exe (docs/phase5_plan.md).
rem It needs the list of the program's functions (out\decomp, made once with Ghidra:
rem python tools\ghidra_functions.py); without it the program is built without the game
if exist out\decomp\SpeedBusters.exe_functions.txt (
    echo [2/5] Translating the game's code
    %BUILD_PY% tools\x86recomp.py build\gen all --split || goto fail
    %BUILD_PY% tools\x86recomp.py build\gen all --split --module CPA/DLL/menu.dll || goto fail
    %BUILD_PY% tools\x86recomp.py build\gen all --split --module RenderD3D5.dll || goto fail
    %BUILD_PY% tools\x86recomp.py build\gen all --split --module CPA/DLL/WAVx2BVR.dll || goto fail
    %BUILD_PY% tools\x86recomp.py build\gen all --split --module CPA/DLL/APMP5BVR.dll || goto fail
) else (
    echo [2/5] No function list ^(python tools\ghidra_functions.py^): building without the game's code
)
rem SDL3: downloaded once into third_party\downloads, CMake builds from there
echo [3/5] Libraries
call tools\get_deps.bat || goto fail

call tools\find_vs.bat
if errorlevel 2 goto no_sdk
if not exist "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" goto no_vs
echo [4/5] Setting up Visual Studio ^("%VSDIR%"^)
rem A double quote in a PATH entry breaks vcvars64.bat once a later entry has "(x86)"
set "PATH=%PATH:"=%"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >"%TEMP%\spb_vcvars.log" 2>&1 || (
    type "%TEMP%\spb_vcvars.log"
    echo Visual Studio setup failed. Check that the "Windows 11 SDK" component is installed.
    goto fail
)
chcp 65001 >nul
set "CMAKE=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
set "CTEST=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"
if not exist "%CMAKE%" goto no_vs
echo [5/5] Building
"%CMAKE%" -S . -B build\cmake -G Ninja -DCMAKE_BUILD_TYPE=Release || goto fail
"%CMAKE%" --build build\cmake --target SpeedBusters || goto fail
copy /y build\cmake\SpeedBusters.exe SpeedBusters.exe >nul
set "TESTS_OK=1"
"%CMAKE%" --build build\cmake || set "TESTS_OK="
if defined TESTS_OK "%CTEST%" --test-dir build\cmake --output-on-failure || set "TESTS_OK="
echo.
echo Done: SpeedBusters.exe
if not defined TESTS_OK echo Warning: the tests did not build or did not pass ^(see above^).
if defined PAUSE_AT_END pause
exit /b 0

:fail
echo.
echo Build failed: see the message above.
if defined PAUSE_AT_END pause
exit /b 1

:no_python
echo Python 3.10 or later not found ^(an older Python or the Microsoft Store alias does not count^).
goto fail

:no_vs
echo Visual Studio 2022 with the x64 C++ tools and CMake not found. Install Build Tools for
echo Visual Studio 2022 with the "Desktop development with C++" workload.
goto fail
:no_sdk
echo Visual Studio is in "%VSDIR%" but there is no Windows SDK. Add "Windows 11 SDK" in the
echo Visual Studio Installer ^(Individual components^).
goto fail
