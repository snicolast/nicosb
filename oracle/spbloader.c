/* spbloader.exe: starts SpeedBusters.exe with spbhook.dll inside it.
 *
 * The game is created suspended, spbhook.dll (next to us) is loaded into it with
 * CreateRemoteThread(LoadLibraryW), and the game resumes. Nothing is written into
 * the game folder or the registry. 32-bit on purpose, like the game, so our
 * LoadLibraryW address is valid in it.
 *
 *   spbloader.exe <path to SpeedBusters.exe> [the game's arguments...]
 *
 * The logs go to <repository>\out\trace unless the caller set SPB_HOOK_LOG and
 * SPB_RENDER_LOG; the game's pid is written to out\trace\game.pid for the harness
 * (tools/spb_run.py), since the game's windows belong to it, not to us.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef HMODULE(WINAPI *PFN_LOADLIBRARYW)(LPCWSTR);

static int inject(HANDLE process, const char *dll_path)
{
    wchar_t wide[MAX_PATH];
    MultiByteToWideChar(CP_ACP, 0, dll_path, -1, wide, MAX_PATH);
    SIZE_T bytes = (wcslen(wide) + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(process, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { printf("spbloader: VirtualAllocEx failed (%lu)\n", GetLastError()); return 0; }
    if (!WriteProcessMemory(process, remote, wide, bytes, NULL)) {
        printf("spbloader: WriteProcessMemory failed (%lu)\n", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return 0;
    }
    /* same bitness and the same kernel32 mapping, so our own address is valid there */
    PFN_LOADLIBRARYW load_library = (PFN_LOADLIBRARYW)(void *)
        GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryW");
    HANDLE thread = load_library ? CreateRemoteThread(process, NULL, 0,
        (LPTHREAD_START_ROUTINE)load_library, remote, 0, NULL) : NULL;
    if (!thread) {
        printf("spbloader: CreateRemoteThread failed (%lu)\n", GetLastError());
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        return 0;
    }
    DWORD wait = WaitForSingleObject(thread, 10000);
    DWORD result = 0;
    GetExitCodeThread(thread, &result);
    CloseHandle(thread);
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    if (wait != WAIT_OBJECT_0 || result == 0 || result == STILL_ACTIVE) {
        printf("spbloader: LoadLibraryW of spbhook.dll failed in the game\n");
        return 0;
    }
    return 1;
}

static void default_env(const char *name, const char *trace_dir, const char *file)
{
    if (GetEnvironmentVariableA(name, NULL, 0)) return;
    char path[MAX_PATH * 3];
    _snprintf(path, sizeof path, "%s\\%s", trace_dir, file);
    SetEnvironmentVariableA(name, path);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: spbloader.exe <path to SpeedBusters.exe> [arguments]\n");
        return 2;
    }
    char dir[MAX_PATH], dll[MAX_PATH * 2], trace[MAX_PATH * 2];
    GetModuleFileNameA(NULL, dir, MAX_PATH);
    char *slash = strrchr(dir, '\\');
    if (slash) *slash = 0;
    _snprintf(dll, sizeof dll, "%s\\spbhook.dll", dir);
    if (GetFileAttributesA(dll) == INVALID_FILE_ATTRIBUTES) {
        printf("spbloader: %s not found (tools\\build_oracle.bat)\n", dll);
        return 2;
    }
    /* build\oracle\bin -> out\trace */
    _snprintf(trace, sizeof trace, "%s\\..\\..\\..\\out\\trace", dir);
    CreateDirectoryA(trace, NULL);
    default_env("SPB_HOOK_LOG", trace, "hook.log");
    default_env("SPB_RENDER_LOG", trace, "render.log");

    char exe[MAX_PATH * 2], cmdline[MAX_PATH * 4], workdir[MAX_PATH * 2];
    _snprintf(exe, sizeof exe, "%s", argv[1]);
    _snprintf(cmdline, sizeof cmdline, "\"%s\"", exe);
    for (int i = 2; i < argc; ++i) {
        strncat(cmdline, " ", sizeof cmdline - strlen(cmdline) - 1);
        strncat(cmdline, argv[i], sizeof cmdline - strlen(cmdline) - 1);
    }
    strcpy(workdir, exe);
    slash = strrchr(workdir, '\\');
    if (slash) *slash = 0; else strcpy(workdir, ".");

    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(exe, cmdline, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, workdir, &si, &pi)) {
        printf("spbloader: CreateProcess(\"%s\") failed (%lu)\n", exe, GetLastError());
        return 3;
    }
    char pidfile[MAX_PATH * 3];
    _snprintf(pidfile, sizeof pidfile, "%s\\game.pid", trace);
    FILE *f = fopen(pidfile, "w");
    if (f) { fprintf(f, "%lu\n", pi.dwProcessId); fclose(f); }

    int ok = inject(pi.hProcess, dll);
    printf("spbloader: pid %lu, spbhook %s\n", pi.dwProcessId, ok ? "injected" : "NOT injected");
    /* SPB_RECOMP: the translated functions go in now, while nothing of the game runs */
    if (GetEnvironmentVariableA("SPB_RECOMP", NULL, 0)) {
        char rdll[MAX_PATH * 2];
        _snprintf(rdll, sizeof rdll, "%s\\spb_recomp.dll", dir);
        printf("spbloader: spb_recomp %s\n", inject(pi.hProcess, rdll) ? "injected" : "NOT injected");
    }
    ResumeThread(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    printf("spbloader: game exited with %ld\n", (long)code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}
