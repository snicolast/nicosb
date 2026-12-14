# What the game calls of Windows and DirectX

Step 5, milestone 1 (`docs/phase5_plan.md`): the functions our own 64-bit program
has to answer. Made by `tools/api_inventory.py` from the oracle's API log
(`spb_run.py --api-log`): the title, the selection screen and a race in California, 100 s on the test PC, the original game through the display bridge, 2026-12-02.

**135 of the 239 imported functions were called.** A `*` marks a function the module
got with `GetProcAddress`. COM methods (DirectDraw, Direct3D, DirectInput and
DirectSound objects) are not imports: they are not counted here. Counts are of
this run; the menus' other screens, a championship, the network and the videos
call more.

| DLL | called | imported | calls |
|---|---|---|---|
| MSVCRT | 7 | 16 | 7,496,726 |
| KERNEL32 | 74 | 139 | 616,732 |
| WINMM | 3 | 7 | 26,232 |
| USER32 | 38 | 55 | 3,461 |
| DDRAW | 3 | 3 | 11 |
| DSOUND | 2 | 2 | 7 |
| ADVAPI32 | 2 | 3 | 7 |
| VERSION | 3 | 3 | 3 |
| GDI32 | 1 | 7 | 1 |
| DINPUT | 1 | 1 | 1 |
| COMCTL32 | 1 | 1 | 1 |
| WSOCK32 | 0 | 1 | 0 |
| OLE32 | 0 | 1 | 0 |

## MSVCRT

| function | calls | called by |
|---|---|---|
| `_ftol` | 4,014,916 | RenderD3D5.dll |
| `_stricmp` | 3,475,910 | RenderD3D5.dll |
| `_CIpow` | 5,856 | RenderD3D5.dll |
| `free` | 20 | RenderD3D5.dll |
| `malloc` | 20 | RenderD3D5.dll |
| `memmove` | 3 | RenderD3D5.dll |
| `sprintf` | 1 | RenderD3D5.dll |

Imported, not called: `_adjust_fdiv`, `_initterm`, `fclose`, `fopen`, `fwrite`, `qsort`, `rand`, `srand`, `time`.

## KERNEL32

| function | calls | called by |
|---|---|---|
| `EnterCriticalSection` | 147,280 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `LeaveCriticalSection` | 147,280 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetLastError` | 66,730 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `TlsGetValue` | 66,488 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `SetLastError` | 66,444 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `WaitForSingleObject` | 33,240 | DXinput5.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `ReleaseMutex` | 22,458 | SpeedBusters.exe |
| `GetCurrentThreadId` | 22,450 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `ReadFile` | 11,535 | IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `ReleaseSemaphore` | 10,781 | DXinput5.dll, SpeedBusters.exe |
| `QueryPerformanceCounter` | 5,669 | SpeedBusters.exe, menu.dll |
| `SetFilePointer` | 3,061 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `VirtualAlloc` | 2,909 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `VirtualFree` | 2,849 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `FileTimeToLocalFileTime` | 1,140 | SpeedBusters.exe, menu.dll |
| `FileTimeToSystemTime` | 1,140 | SpeedBusters.exe, menu.dll |
| `HeapAlloc` | 1,087 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `HeapFree` | 888 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `CreateFileA` | 743 | IFORCE2.dll, SpeedBusters.exe, menu.dll |
| `CloseHandle` | 588 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetProcAddress` | 539 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, RenderD3D5.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetFileType` | 527 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `FindNextFileA` | 397 | SpeedBusters.exe, menu.dll |
| `Sleep` | 76 | APMMXbvr.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `FindFirstFileA` | 65 | SpeedBusters.exe, menu.dll |
| `GetPrivateProfileStringA` | 61 | RenderD3D5.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `TlsSetValue` | 47 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `FindClose` | 37 | SpeedBusters.exe, menu.dll |
| `GetCurrentDirectoryA` | 27 | SpeedBusters.exe, menu.dll |
| `WritePrivateProfileStringA` | 26 | SpeedBusters.exe, WAVX2bvr.dll |
| `InitializeCriticalSection` | 18 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `LoadLibraryA` | 11 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, RenderD3D5.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetLocalTime` | 10 | SpeedBusters.exe |
| `GetSystemTime` | 10 | SpeedBusters.exe |
| `MultiByteToWideChar` | 10 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `VirtualQuery` | 9 | SpeedBusters.exe |
| `WideCharToMultiByte` | 8 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `WriteFile` | 8 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetStdHandle` | 6 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `DeleteFileA` | 5 | SpeedBusters.exe, menu.dll |
| `FreeLibrary` | 5 | RenderD3D5.dll, SpeedBusters.exe |
| `GetModuleHandleA` | 5 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `LCMapStringW` | 5 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `CreateMutexA` | 3 | SpeedBusters.exe |
| `GetCPInfo` | 3 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetModuleFileNameA` | 3 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetStartupInfoA` | 3 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetVersionExA` | 3 | RenderD3D5.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `MoveFileA` | 3 | menu.dll |
| `CompareStringW` | 2 | APMMXbvr.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `CreateEventA` | 2 | DXinput5.dll, SpeedBusters.exe |
| `CreateSemaphoreA` | 2 | DXinput5.dll, SpeedBusters.exe |
| `CreateThread` | 2 | DXinput5.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `FreeEnvironmentStringsW` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetACP` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetCommandLineA` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetCurrentProcess` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetEnvironmentStringsW` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetStringTypeW` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `GetTimeZoneInformation` | 2 | APMMXbvr.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `GetVersion` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `HeapCreate` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `IsProcessorFeaturePresent` | 2 | SpeedBusters.exe*, WAVX2bvr.dll* |
| `SetHandleCount` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `SetPriorityClass` | 2 | DXinput5.dll, SpeedBusters.exe |
| `TlsAlloc` | 2 | APMMXbvr.dll, DXinput5.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll |
| `FormatMessageA` | 1 | SpeedBusters.exe |
| `GetSystemDirectoryA` | 1 | SpeedBusters.exe |
| `GlobalMemoryStatus` | 1 | SpeedBusters.exe |
| `LocalFree` | 1 | SpeedBusters.exe |
| `QueryPerformanceFrequency` | 1 | SpeedBusters.exe, menu.dll |
| `SetCurrentDirectoryA` | 1 | SpeedBusters.exe, menu.dll |
| `SetEnvironmentVariableA` | 1 | APMMXbvr.dll, IFORCE2.dll, SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `SetThreadPriority` | 1 | DXinput5.dll, SpeedBusters.exe |

Imported, not called: `ClearCommBreak`, `ClearCommError`, `CompareStringA`, `CreateDirectoryA`, `DebugBreak`, `DeleteCriticalSection`, `ExitProcess`, `ExitThread`, `FatalAppExitA`, `FindResourceA`, `FlushFileBuffers`, `FreeEnvironmentStringsA`, `GetCommConfig`, `GetCommProperties`, `GetCommState`, `GetCurrentThread`, `GetDriveTypeA`, `GetEnvironmentStrings`, `GetFileAttributesA`, `GetFileSize`, `GetFullPathNameA`, `GetLocaleInfoA`, `GetLocaleInfoW`, `GetOEMCP`, `GetOverlappedResult`, `GetPrivateProfileIntA`, `GetStringTypeA`, `GetTickCount`, `GetUserDefaultLCID`, `GetVolumeInformationA`, `GetWindowsDirectoryA`, `HeapDestroy`, `HeapReAlloc`, `HeapValidate`, `InterlockedDecrement`, `InterlockedIncrement`, `IsBadReadPtr`, `IsBadWritePtr`, `IsValidCodePage`, `IsValidLocale`, `LCMapStringA`, `LoadResource`, `LockResource`, `MulDiv`, `OutputDebugStringA`, `PurgeComm`, `RaiseException`, `ResetEvent`, `ResumeThread`, `RtlUnwind`, `SetCommState`, `SetCommTimeouts`, `SetConsoleCtrlHandler`, `SetEndOfFile`, `SetEvent`, `SetFileAttributesA`, `SetStdHandle`, `SetupComm`, `SuspendThread`, `TerminateProcess`, `TerminateThread`, `TlsFree`, `UnhandledExceptionFilter`, `WaitForMultipleObjects`, `WritePrivateProfileSectionA`.

## WINMM

| function | calls | called by |
|---|---|---|
| `timeGetTime` | 17,495 | SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `timeSetEvent` | 8,733 | WAVX2bvr.dll, menu.dll |
| `timeKillEvent` | 4 | menu.dll |

Imported, not called: `timeBeginPeriod`, `timeEndPeriod`, `timeGetDevCaps`, `waveOutGetDevCapsA`.

## USER32

| function | calls | called by |
|---|---|---|
| `GetCursorPos` | 1,308 | SpeedBusters.exe, menu.dll |
| `ScreenToClient` | 1,308 | SpeedBusters.exe, menu.dll |
| `GetWindowRect` | 445 | SpeedBusters.exe |
| `DefWindowProcA` | 78 | SpeedBusters.exe |
| `GetMessageA` | 41 | SpeedBusters.exe, WAVX2bvr.dll, menu.dll |
| `DispatchMessageA` | 39 | SpeedBusters.exe, menu.dll |
| `TranslateAcceleratorA` | 39 | SpeedBusters.exe |
| `TranslateMessage` | 39 | SpeedBusters.exe, menu.dll |
| `SetDlgItemTextA` | 36 | SpeedBusters.exe |
| `SendDlgItemMessageA` | 25 | SpeedBusters.exe |
| `IsDlgButtonChecked` | 21 | SpeedBusters.exe |
| `CheckDlgButton` | 19 | SpeedBusters.exe |
| `GetKeyNameTextA` | 13 | SpeedBusters.exe, menu.dll |
| `SetWindowPos` | 7 | RenderD3D5.dll, SpeedBusters.exe |
| `AdjustWindowRectEx` | 6 | RenderD3D5.dll |
| `GetDlgItem` | 4 | SpeedBusters.exe |
| `SetWindowTextA` | 4 | SpeedBusters.exe |
| `KillTimer` | 3 | menu.dll |
| `PtInRect` | 3 | SpeedBusters.exe, menu.dll |
| `RegisterWindowMessageA` | 3 | SpeedBusters.exe, WAVX2bvr.dll |
| `IntersectRect` | 2 | RenderD3D5.dll |
| `ShowCursor` | 2 | RenderD3D5.dll, SpeedBusters.exe, menu.dll |
| `ClientToScreen` | 1 | RenderD3D5.dll, SpeedBusters.exe, menu.dll |
| `ClipCursor` | 1 | SpeedBusters.exe |
| `CreatePopupMenu` | 1 | SpeedBusters.exe |
| `CreateWindowExA` | 1 | SpeedBusters.exe |
| `DialogBoxParamA` | 1 | SpeedBusters.exe |
| `EnableWindow` | 1 | SpeedBusters.exe |
| `EndDialog` | 1 | SpeedBusters.exe |
| `GetClientRect` | 1 | RenderD3D5.dll |
| `GetDesktopWindow` | 1 | SpeedBusters.exe |
| `LoadCursorA` | 1 | SpeedBusters.exe |
| `LoadIconA` | 1 | SpeedBusters.exe |
| `MoveWindow` | 1 | SpeedBusters.exe |
| `RegisterClassA` | 1 | SpeedBusters.exe |
| `SetRect` | 1 | SpeedBusters.exe, menu.dll |
| `ShowWindow` | 1 | SpeedBusters.exe |
| `UpdateWindow` | 1 | SpeedBusters.exe |

Imported, not called: `DestroyWindow`, `DrawTextA`, `GetAsyncKeyState`, `GetDlgCtrlID`, `IsIconic`, `MessageBoxA`, `MessageBoxW`, `MsgWaitForMultipleObjects`, `PeekMessageA`, `PostMessageA`, `PostQuitMessage`, `PostThreadMessageA`, `SendMessageA`, `SendMessageCallbackA`, `SetCursorPos`, `SetTimer`, `WaitMessage`.

## DDRAW

| function | calls | called by |
|---|---|---|
| `DirectDrawCreateClipper` | 6 | RenderD3D5.dll |
| `DirectDrawCreate` | 4 | RenderD3D5.dll, RenderD3D5.dll* |
| `DirectDrawEnumerateA` | 1 | RenderD3D5.dll |

## DSOUND

| function | calls | called by |
|---|---|---|
| `DirectSoundCreate` | 6 | WAVX2bvr.dll |
| `DirectSoundEnumerateA` | 1 | WAVX2bvr.dll |

## ADVAPI32

| function | calls | called by |
|---|---|---|
| `RegOpenKeyExA` | 4 | SpeedBusters.exe |
| `RegCloseKey` | 3 | SpeedBusters.exe |

Imported, not called: `RegQueryValueExA`.

## VERSION

| function | calls | called by |
|---|---|---|
| `GetFileVersionInfoA` | 1 | SpeedBusters.exe |
| `GetFileVersionInfoSizeA` | 1 | SpeedBusters.exe |
| `VerQueryValueA` | 1 | SpeedBusters.exe |

## GDI32

| function | calls | called by |
|---|---|---|
| `GetStockObject` | 1 | SpeedBusters.exe |

Imported, not called: `CreateFontA`, `DeleteObject`, `SelectObject`, `SetBkMode`, `SetMapMode`, `SetTextColor`.

## DINPUT

| function | calls | called by |
|---|---|---|
| `DirectInputCreateA` | 1 | DXinput5.dll, RenderD3D5.dll*, SpeedBusters.exe |

## COMCTL32

| function | calls | called by |
|---|---|---|
| `#17` | 1 | SpeedBusters.exe |

## WSOCK32


Imported, not called: `#116`.

## OLE32


Imported, not called: `CLSIDFromString`.
