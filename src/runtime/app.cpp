// Speed Busters Native: the program's entry point.
//
// It finds the player's GOG install and reads the gamepads and wheels (inputs.h).
// With the game's translated code built in (build.bat,
// docs/phase5_plan.md) it shows our main menu (menu_host.h), and at PLAY it loads SpeedBusters.exe's image into the guest's
// memory and runs it, in our window and drawn by our renderer. A Windows function
// we do not implement yet stops the run and is named.
//
//   SpeedBusters                the main menu and the game (SPB_MENU=0: straight to the game, without our menus)
//   SpeedBusters --wheel-setup  sets the steering wheel's controls, step by step, without the game
//   SpeedBusters --boot-test    only to WinMain (ctest's "boot")
//   SpeedBusters --dialog-test  to the graphic options dialog answered (ctest's "dialog")
//   SpeedBusters --menu-test    to the main menu's picture in the window (ctest's "menu")
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <string>

#include <windows.h>

#include "clock.h"
#include "game_dir.h"
#include "inputs.h"
#ifdef SPB_HAVE_RECOMP
#include "game_files.h"
#include "guest.h"
#include "menu_host.h"
#include "texture_pack.h"
#include "window.h"
#include "winapi.h"
#endif

// ---- when it cannot go on --------------------------------------------------------------
// Started by NicoLauncher or a double click, the program has no console: its messages go to
// save/log.txt (console() below), and a start that fails or a crash says why in a message box
// that points at that file (Nico SB #19: "it says PLAYING and then stops", with nothing to read).
// With a console, a pipe or a file given (ctest, tools/host_run.py, "> sb_log.txt") they go
// there and no box stops the run.
static std::string g_log;                   // the log's path, when the messages go to it
static std::string g_fatal;                 // why the program could not go on

static void fatal_box(const std::string& why) {
    std::printf("Nico SB stopped: %s\n", why.c_str());
    std::fflush(stdout);
    if (g_log.empty()) return;
    std::string text = "Nico SB stopped: " + why + "\n\nThe details are in " + g_log +
                       "\n\nPlease attach that file to a report at github.com/snicolast/nicosb/issues";
    int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n : 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, w.data(), n);
    MessageBoxW(nullptr, w.c_str(), L"Nico SB", MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
}

// A crash of any thread (with llvm-mingw, NicoLauncher's compiler, a fault in the game's own
// code too: guest.cpp catches those only in Visual Studio's build)
static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep) {
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_EXECUTE_HANDLER;
    char what[300];
#ifdef SPB_HAVE_RECOMP
    spb::guest_describe_fault(ep, what, sizeof what);
#else
    std::snprintf(what, sizeof what, "exception 0x%08lx at %p", (unsigned long)ep->ExceptionRecord->ExceptionCode,
                  ep->ExceptionRecord->ExceptionAddress);
#endif
    fatal_box(std::string("a crash, ") + what);
    return EXCEPTION_EXECUTE_HANDLER;
}

#ifdef SPB_HAVE_RECOMP
// In the GOG build: the C runtime's entry (0x4879aa) calls WinMain at 0x487a85;
// WinMain calls what makes the game's window (at 0x483561) once the graphic
// options dialog (0x46b720) was closed with OK
constexpr uint32_t WINMAIN = 0x004833a0, MAKE_WINDOW = 0x00482d40;

// 0 when the game's code got as far as asked: to `stop_at`, or (0) to its end
static int boot(const std::string& game, const std::string& save, uint32_t stop_at) {
    std::string err;
    if (!spb::guest_init(&err)) {
        std::printf("guest: %s\n", err.c_str());
        g_fatal = "the game's memory could not be set up: " + err;
        return 2;
    }
    spb::files_init(game, save);
    uint32_t entry = spb::guest_load_exe(&err);
    if (!entry) {
        std::printf("guest: %s\n", err.c_str());
        g_fatal = "SpeedBusters.exe could not be loaded: " + err;
        return 2;
    }
    spb::GuestStop stop = spb::guest_run(entry, stop_at);
    spb::sound_end();
    if (stop_at && stop.ok)
        std::printf("guest: %s (%s)\n", stop_at == WINMAIN ? "the C runtime started and called WinMain"
                                                          : "the game is past its options and asks for its window",
                    stop.what());
    else
        std::printf("guest: stopped: %s\n", stop.what());
    if (!stop.ok) g_fatal = std::string("the game stopped: ") + stop.what();
    return stop.ok ? 0 : 2;
}

// The folder with our menus' fonts and pictures: the program's, or one above it (the repository
// of a build in it)
static std::string menu_files(const std::string& exe_dir) {
    for (std::string up = exe_dir; up.size() < exe_dir.size() + 16; up += "../")
        if (std::filesystem::exists(std::filesystem::u8path(up + "third_party/fonts"))) return up;
    return exe_dir;
}

// QUIT TO MAIN MENU and RESTART NOW start the program again (below). The one before keeps its
// window until the new one's first picture is out (this event, named by the one before's id), so
// the desktop is not seen in between; only then does it go, and the new one waits for that before
// the game runs (its memory, its single-instance mutex)
static std::wstring shown_event(DWORD pid) { return L"Local\\SpeedBustersNative.shown." + std::to_wstring(pid); }
static HANDLE g_shown_event;
static void tell_shown() {
    if (g_shown_event) SetEvent(g_shown_event);
}

// Our menu and the game after it, as the player plays it
static int play(const std::string& game, const std::string& save, const std::string& exe_dir, int argc, char** argv) {
    const char* no_menu = std::getenv("SPB_MENU");
    bool menu = !(no_menu && !std::strcmp(no_menu, "0"));
    bool again = argc > 2 && !std::strcmp(argv[1], "--after");
    DWORD before_id = again ? (DWORD)std::strtoul(argv[2], nullptr, 10) : 0;
    // (both now, while the one before waits for us: later its id could be another program's)
    HANDLE before = again ? OpenProcess(SYNCHRONIZE, FALSE, before_id) : nullptr;
    if (again) g_shown_event = OpenEventW(EVENT_MODIFY_STATE, FALSE, shown_event(before_id).c_str());
    spb::menu_shown(tell_shown);
    // started by the one before (below), which must be gone before the game runs
    auto before_gone = [&] {
        tell_shown();                   // (1998 ORIGINAL: no menu)
        if (before) WaitForSingleObject(before, 10000), CloseHandle(before), before = nullptr;
    };
    spb::files_init(game, save);            // (the menu lists the championships saved)
    inputs_start(save, {spb::window_active, spb::car_driven, spb::window_press, spb::menu_on, spb::menu_pad_key, spb::menu_pause});
    int code = 0;
    bool logo = !again;
    spb::texture_pack_init(menu_files(exe_dir));
    boot_log("saves, controllers, HD art");
    if (menu && !spb::menu_init(save, menu_files(exe_dir), logo)) {
        code = 2;
        g_fatal = "the window or Vulkan could not start (a graphics driver with Vulkan 1.1 is needed)";
    }
    else if (!menu || spb::menu_launch(logo)) before_gone(), code = boot(game, save, 0);
    before_gone();
    spb::sound_end();                       // (the menus' music, when the game never started)
    inputs_stop();
    if (!spb::menu_end()) return code;
    // The game's memory is as it left it, so the main menu and another experience are a new program
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(exe) + L"\" --after " + std::to_wstring(GetCurrentProcessId());
    if (std::getenv("SPB_DEBUG_MENU")) line += L" --debug";
    HANDLE shown = CreateEventW(nullptr, TRUE, FALSE, shown_event(GetCurrentProcessId()).c_str());
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        g_fatal = "the main menu could not start again (error " + std::to_string(GetLastError()) + ")";
        return 2;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    // our window until the new one's first picture (or it ended, or 10 s went by)
    HANDLE wait[2] = {shown, pi.hProcess};
    if (shown) WaitForMultipleObjects(2, wait, FALSE, 10000);
    if (shown) CloseHandle(shown);
    CloseHandle(pi.hProcess);
    return code;
}
#endif

// A Windows program, with no console window of its own (NicoLauncher and a double click start it so,
// as the other games). Its messages go where they are sent (ctest, a pipe, a file); started from a
// console, to that console; --wheel-setup, which is only messages, opens one if there is none.
// Otherwise to `log` (save/log.txt): a new one for each start, added to by the program that QUIT TO
// MAIN MENU and RESTART NOW start again (`append`)
static void console(bool need, const std::string& log, bool append) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    bool given = out && out != INVALID_HANDLE_VALUE;
    DWORD type = given ? GetFileType(out) : FILE_TYPE_UNKNOWN, mode;
    if (type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE || (given && GetConsoleMode(out, &mode))) return;
    // NicoLauncher gives it NUL, where nobody reads them: as none at all (Nico SB #27)
    bool nul = type == FILE_TYPE_CHAR;
    FILE* f;
    if ((!nul && AttachConsole(ATTACH_PARENT_PROCESS)) || (need && AllocConsole())) {
        freopen_s(&f, "CONOUT$", "w", stdout);
        freopen_s(&f, "CONOUT$", "w", stderr);
        return;
    }
    std::error_code ec;
    std::filesystem::path path = std::filesystem::u8path(log);
    std::filesystem::create_directories(path.parent_path(), ec);
    // Both add to it, and it stays open to others (the _s ones lock it): the program started again
    // opens it while this one still has it
    if (!append) std::filesystem::remove(path, ec);
    if (!_wfreopen(path.c_str(), L"a", stdout)) return;
    _wfreopen(path.c_str(), L"a", stderr);
    // (nor does that one get what we were given, already closed)
    SetStdHandle(STD_OUTPUT_HANDLE, nullptr);
    SetStdHandle(STD_ERROR_HANDLE, nullptr);
    // each line in the file at once, so a crash loses none (SPB_API_TRACE's thousands a second: buffered)
    if (!std::getenv("SPB_API_TRACE")) setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    g_log = log;
    for (char& c : g_log)
        if (c == '/') c = '\\';
}

int main(int argc, char** argv) {
    std::string exe_dir = SDL_GetBasePath() ? SDL_GetBasePath() : ".";
    // what the game and we write: next to the program, as Sega Rally 2 Native's; the tests have their own
    const char* save_env = std::getenv("SPB_SAVE_DIR");
    std::string save = save_env && *save_env ? save_env : exe_dir + "save";
    console(argc > 1 && !std::strcmp(argv[1], "--wheel-setup"), save + "/log.txt",
            argc > 1 && !std::strcmp(argv[1], "--after"));
    SetUnhandledExceptionFilter(crash_filter);
    std::set_terminate([] {
        fatal_box("an error nobody handled");
        std::abort();
    });
    boot_log("start");
    // --debug, anywhere on the command line: the main menu's DEBUG (as SPB_DEBUG_MENU, frontend.cpp)
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], "--debug")) _putenv_s("SPB_DEBUG_MENU", "1");
    bool boot_test = argc > 1 && !std::strcmp(argv[1], "--boot-test");
    bool dialog_test = argc > 1 && !std::strcmp(argv[1], "--dialog-test");
    bool menu_test = argc > 1 && !std::strcmp(argv[1], "--menu-test");
    bool test = boot_test || dialog_test || menu_test;
    if (argc > 1 && !std::strcmp(argv[1], "--wheel-setup")) return wheel_setup_console(save);
    std::string game = spb::find_game_dir(exe_dir);
    if (game.empty()) {
        std::printf("Speed Busters (GOG edition) not found: run build.bat, or set SPB_GAME_DIR.\n");
        fatal_box("Speed Busters (GOG edition) was not found where game.path says. "
                  "Choose its SpeedBusters.exe again in NicoLauncher.");
        return 1;
    }
    std::printf("Speed Busters: %s\n", game.c_str());

#ifdef SPB_HAVE_RECOMP
    if (menu_test) spb::d3d_test_picture();
    if (!test) {
        int code = play(game, save, exe_dir, argc, argv);
        if (code && !g_fatal.empty()) fatal_box(g_fatal);
        return code;
    }
    return boot(game, save, boot_test ? WINMAIN : dialog_test ? MAKE_WINDOW : 0);
#else
    std::printf("Built without the game's translated code: make its function list "
                "(python tools/ghidra_functions.py) and run build.bat again.\n");
    return test ? 2 : 0;
#endif
}
