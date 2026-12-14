@echo off
rem Builds the oracle (docs/ARCHITECTURE.md, phase 1): the 32-bit spbloader.exe,
rem spbhook.dll and spb_render_proxy.dll in build\oracle\bin, which run inside the
rem original SpeedBusters.exe. Not needed to play: build.bat builds the game.
rem Then: python tools\spb_run.py --trace --proxy --seconds 30 --tag x
setlocal
cd /d "%~dp0.."
call tools\find_python.bat || (echo Python 3.10 or later not found & exit /b 1)
%BUILD_PY% tools\gen_abi.py build\oracle\gen || exit /b 1
rem The translated functions (phase B, docs/recomp_plan.md); SPB_RECOMP_FUNCS lists them
if not defined SPB_RECOMP_FUNCS set "SPB_RECOMP_FUNCS=all"
%BUILD_PY% tools\x86recomp.py build\oracle\gen %SPB_RECOMP_FUNCS% || exit /b 1
rem and the renderer's (out\decomp\RenderD3D5.dll_functions.txt), all of them
%BUILD_PY% tools\x86recomp.py build\oracle\gen all --module RenderD3D5.dll || exit /b 1
call tools\find_vs.bat
if errorlevel 2 (echo No Windows SDK in "%VSDIR%". & exit /b 1)
if not defined VSDIR (echo Visual Studio 2022 with the C++ tools not found. & exit /b 1)
set "PATH=%PATH:"=%"
rem amd64_x86: the 32-bit compiler, as the game is 32-bit
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" amd64_x86 >"%TEMP%\spb_oracle_vcvars.log" 2>&1 || (
    type "%TEMP%\spb_oracle_vcvars.log"
    exit /b 1
)
chcp 65001 >nul
set "CMAKE=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
"%CMAKE%" -S oracle -B build\oracle -G Ninja -DCMAKE_BUILD_TYPE=Release "-DSPB_ABI_DIR=%CD%\build\oracle\gen" || exit /b 1
"%CMAKE%" --build build\oracle || exit /b 1
echo Done: build\oracle\bin
exit /b 0
