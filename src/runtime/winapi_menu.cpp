// The game's menus, which are CPA's menu.dll: the gamepads' d-pad (and the wheel's) in them,
// and what our own main menu does in the place of their first page.
//
// The menus were made for the mouse. Their arrow keys go from a button to the one its page
// names as its neighbour (_Menu_SelectNextDownObject, 0x1002c7e0), and most name none: in the
// main menu the first arrow chooses OPTIONS and no other leaves it, and in the sound's options
// they go round the three volumes. So an arrow from a pad chooses the nearest button that way,
// with the mouse's pointer taken to it, and only moves volumes and the lines of a list as the
// game does. The keyboard's own arrows stay as they are.
//
// The menu's data, in menu.dll (0x10000000):
//   8d4d8  the page: 38 how many areas, 3c them       8d480  the object chosen (0 none)
//   8d4d4  the area that has the mouse to itself, when 8d680 is not 0 (a question)
//   8d6f4  the text being written                     8fd28  0 while nothing can be chosen
// An area: 4 whether it is shown, 8 and c where, 3c how many objects, 40 them.
// An object: 0 its four corners (x, y, to its area), 30 its number, 34 its kind (7 a slider, c a list), 38
// whether it can be chosen at all, 50 a function that shows it chosen or not, 58 one that says
// if it can be chosen now, 3c and 40 the button pressed and let go. A slider: 120 not 0 when it goes up and down, 134 and 138 where it is,
// 140 how much an arrow moves it.
// A list: 130 the line chosen.
//
// The main page is page 0, and its LOAD GAME and OPTIONS are areas of it, not shown at first.
// The buttons of ours (number: what they run):
//   f44b8 ARCADE (0x100013c0), to page 1       f44b9 CHAMPIONSHIP (0x10003a90), to page 7
//   f4241 LOAD GAME, which lists the files of PlayerData/Championships (0x10007c70): 7a328 how many,
//   6a080 their names, 7a324 the list, whose a4 is the line taken. f47b9 loads it (0x10008190) and
//   goes to page 2. (f47b8, under it, deletes it.)
// Its settings (PlayerData/settings.sav, the exe reads them from the same place, 0x5affc4):
//   60e64  the player's name, 32 bytes         682f1  1 miles, 0 kilometres (button 0x10008640)
//   682f2  1 automatic gears, 0 manual (0x10008660)
//   68314, 6831c, 68324  the effects', music's and engine's volumes, 0 to 255 (0x10014120, 0x100141f0,
//   0x100148e0); the exe's 0x44cc20 takes them to the sound, which is all those buttons ask of it
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

#include "game_files.h"
#include "guest.h"
#include "winapi.h"
#include "window.h"

namespace spb {
namespace {

constexpr uint32_t KEY_DOWN = 0x2f110;              // _Menu_fn_vProcessKeyDownMessage(VK_, l)
constexpr uint32_t TEXT_MOUSE = 0x2dca0;            // _Menu_EditBoxMouseMove
enum { SLIDER = 7, LIST = 12 };
// The buttons that go back: BACK, in the same place in all the pages of the main menu; NO, when it asks
// whether to leave the game; and MAIN, where the race is chosen
constexpr float BACK_X = 232, BACK_Y = 240;
constexpr uint32_t NO_QUIT = 0xf4358, TO_MAIN = 0xf45c6;
constexpr uint32_t ARCADE = 0xf44b8, CHAMPIONSHIP = 0xf44b9, LOAD_GAME = 0xf4241, LOAD_IT = 0xf47b9, NAME_BOX = 0xf4240;
constexpr uint32_t MAIN_PAGE = 0xd570;              // (to page 0, its areas as at first)
constexpr uint32_t NAME_WRITTEN = 0x3ff0;           // what the name's box runs when it is left
constexpr uint32_t EXE_VOLUMES = 0x44cc20;

struct Box {
    uint32_t object;
    float left, top, right, bottom;
    float x() const { return (left + right) / 2; }
    float y() const { return (top + bottom) / 2; }
};

float rdf(uint32_t a) {
    uint32_t v = RD32(a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

Box box_of(uint32_t area, uint32_t o) {
    Box b = {o, 1e9f, 1e9f, -1e9f, -1e9f};
    for (int i = 0; i < 4; i++) {
        float x = rdf(area + 8) + rdf(o + 8 * i), y = rdf(area + 12) + rdf(o + 8 * i + 4);
        b.left = std::fmin(b.left, x), b.right = std::fmax(b.right, x);
        b.top = std::fmin(b.top, y), b.bottom = std::fmax(b.bottom, y);
    }
    return b;
}

// What can be chosen in the page as it is now; `chosen`: where the object chosen is, if it still can be seen
std::vector<Box> choices(uint32_t menu, uint32_t selected, Box* chosen) {
    std::vector<Box> all;
    uint32_t page = RD32(menu + 0x8d4d8), only = RD32(menu + 0x8d680) ? RD32(menu + 0x8d4d4) : 0;
    for (uint32_t i = 0, n = RD32(page + 0x38); i < n; i++) {
        uint32_t area = RD32(RD32(page + 0x3c) + 4 * i);
        if (!area || !RD32(area + 4) || (only && area != only)) continue;
        for (uint32_t j = 0, m = RD32(area + 0x3c); j < m; j++) {
            uint32_t o = RD32(RD32(area + 0x40) + 4 * j);
            if (!o || !RD32(o + 0x38)) continue;
            if (o == selected) *chosen = box_of(area, o);
            else if (RD32(o + 0x34) == SLIDER && RD32(o + 0x120)) continue;     // a list's bar, which follows its lines
            else if (RD32(o + 0x58) && guest_callback(RD32(o + 0x58), {o})) all.push_back(box_of(area, o));
        }
    }
    return all;
}

// By taking the game's pointer there: a button chosen looks almost as one that is not
void choose(uint32_t menu, const Box& b) {
    uint32_t o = b.object;
    window_point((int)(b.x() - (b.right - b.left) * 0.3f), (int)b.y());
    if (uint32_t selected = RD32(menu + 0x8d480); selected != o) {          // something else is in front of it there
        if (selected && RD32(selected + 0x50)) guest_callback(RD32(selected + 0x50), {selected, 0});
        WR32(menu + 0x8d480, o);
        guest_callback(RD32(o + 0x50), {o, 1});
    }
    static const bool log = std::getenv("SPB_INPUT_LOG") != nullptr;
    if (log) std::printf("[menu] object %x\n", RD32(o + 0x30));
}

// The menus with a page up: their base, or 0
uint32_t menus() {
    uint32_t menu = module_handle("menu.dll");
    return menu && RD32(menu + 0x8d4d8) ? menu : 0;
}

// An object of the page up, shown or not (_Menu_fn_pFindObject, 0x10024980)
uint32_t object_of(uint32_t menu, uint32_t number) {
    uint32_t page = RD32(menu + 0x8d4d8);
    for (uint32_t i = 0, n = RD32(page + 0x38); i < n; i++)
        if (uint32_t area = RD32(RD32(page + 0x3c) + 4 * i))
            for (uint32_t j = 0, m = RD32(area + 0x3c); j < m; j++)
                if (uint32_t o = RD32(RD32(area + 0x40) + 4 * j); o && RD32(o + 0x30) == number) return o;
    return 0;
}

// Chosen, pressed and let go, which is when it does its work
bool press(uint32_t menu, uint32_t number) {
    uint32_t o = object_of(menu, number);
    if (!o) return false;
    if (uint32_t selected = RD32(menu + 0x8d480); selected && selected != o && RD32(selected + 0x50))
        guest_callback(RD32(selected + 0x50), {selected, 0});
    WR32(menu + 0x8d480, o);
    guest_callback(RD32(o + 0x50), {o, 1});
    guest_callback(RD32(o + 0x3c), {o, 0, 0});
    guest_callback(RD32(o + 0x40), {o, 0, 0});
    return true;
}

std::mutex g_work_mutex;
std::deque<std::function<bool()>> g_work;

}  // namespace

void menus_do(std::function<bool()> work) {
    std::lock_guard<std::mutex> lock(g_work_mutex);
    g_work.push_back(std::move(work));
}
void menus_work() {
    static bool working;                    // what it runs in the game may show pictures itself
    if (working) return;
    working = true;
    for (bool done = true; done; ) {
        std::function<bool()> work;
        {
            std::lock_guard<std::mutex> lock(g_work_mutex);
            if (g_work.empty()) break;
            work = g_work.front();
        }
        done = work();                      // (without the lock: the window's thread may leave more)
        std::lock_guard<std::mutex> lock(g_work_mutex);
        if (done) g_work.pop_front();
    }
    working = false;
}
bool menus_up() {
    uint32_t menu = menus();
    return menu && RD32(menu + 0x8fd28);
}

bool game_main_page() {
    uint32_t menu = menus();
    // (89798: a question or a message over the page, which are the game's to show)
    return menu && RD32(RD32(menu + 0x8d4d8)) == 0 && !RD32(menu + 0x89798);
}
bool game_main_ready() { return game_main_page() && menus_up(); }
void game_main_go() {
    if (uint32_t menu = menus()) guest_callback(menu + MAIN_PAGE, {});
}

std::vector<std::string> game_saved() {
    std::vector<FileEntry> files = files_list("PlayerData\\Championships\\*.chm");
    std::stable_sort(files.begin(), files.end(), [](const FileEntry& a, const FileEntry& b) { return a.written > b.written; });
    std::vector<std::string> names;
    for (const FileEntry& f : files) names.push_back(f.name.substr(0, f.name.size() - 4));
    return names;
}

bool game_mode(GameMode mode, const std::string& saved) {
    uint32_t menu = menus();
    if (!menu) return false;
    if (mode != GameMode::Load) return press(menu, mode == GameMode::Arcade ? ARCADE : CHAMPIONSHIP);
    if (!press(menu, LOAD_GAME)) return false;
    for (uint32_t i = 0, n = RD32(menu + 0x7a328); i < n; i++) {
        if (guest_str(RD32(menu + 0x6a080 + 4 * i)) != saved) continue;
        WR32(RD32(menu + 0x7a324) + 0xa4, i);
        return press(menu, LOAD_IT);
    }
    std::printf("menu: no saved championship %s\n", saved.c_str());
    game_main_go();
    return false;
}

int g_manual_told = -1;                     // TRANSMISSION, as our menu last told the game (none: -1)
int game_manual_told() { return g_manual_told; }

// The tracks, the ambiances (time of day and weather), the paints and the race modes each say how far
// the player must have got to be chosen (the tracks' table, 60ff0, 0x54 each: its 28), and the menu
// asks 0x10012780 how far that is: the settings' 60eac (the championships won), or in a championship
// that one's own. ARCADE's arrows go past what is beyond it (0x100065f0). The cars ask 0x100127c0
// instead, so they stay as they are. 60fe4 is the menu's mode: 4 ARCADE (0x100010d0), 3 a championship
static std::atomic<bool> g_all_tracks;
void game_all_tracks(bool on) { g_all_tracks = on; }
uint32_t game_progress(uint32_t menu, uint32_t progress) {
    return g_all_tracks && g_guest[menu + 0x60fe4] == 4 ? 99 : progress;
}

void game_settings(const GameSettings& s) {
    uint32_t menu = menus();
    if (!menu) return;
    g_manual_told = s.manual;
    g_guest[menu + 0x682f1] = s.miles;
    g_guest[menu + 0x682f2] = !s.manual;
    if (uint32_t box = game_main_page() ? object_of(menu, NAME_BOX) : 0) {
        std::string name = s.name.substr(0, 31);
        std::memcpy(g_guest + box + 0xc8, name.c_str(), name.size() + 1);       // what it had, and what is written in it
        std::memcpy(g_guest + box + 0x1c9, name.c_str(), name.size() + 1);
        guest_callback(menu + NAME_WRITTEN, {box});
    }
    const uint32_t VOLUMES[][2] = {{0x68314, (uint32_t)s.effects}, {0x6831c, (uint32_t)s.music}, {0x68324, (uint32_t)s.engine}};
    bool other = false;
    for (const auto& v : VOLUMES) {
        other |= RD32(menu + v[0]) != v[1];
        WR32(menu + v[0], v[1]);
    }
    if (other) guest_callback(EXE_VOLUMES, {});
}

bool menu_key(int vk) {
    uint32_t menu = menus();
    if (!menus_up() || RD32(menu + 0x8d6f4)) return false;
    uint32_t selected = RD32(menu + 0x8d480);
    Box from = {};
    std::vector<Box> all = choices(menu, selected, &from);
    if (vk == VK_ESCAPE) {
        // Back, where Esc only asks whether to leave the game: the button that does it, pressed
        all.push_back(from);
        for (const Box& b : all) {
            if (!b.object) continue;
            uint32_t o = b.object;
            bool back = std::fabs(b.x() - BACK_X) < 8 && std::fabs(b.y() - BACK_Y) < 8;
            if (!back && RD32(o + 0x30) != NO_QUIT && RD32(o + 0x30) != TO_MAIN) continue;
            choose(menu, b);
            guest_callback(RD32(o + 0x3c), {o, 0, 0});
            guest_callback(RD32(o + 0x40), {o, 0, 0});
            return true;
        }
        return false;
    }
    if (!from.object) {                             // none, or one of a page that is gone
        // the first from the top, a text to write (the player's name) only if there is nothing else
        const Box* first = nullptr;
        for (const Box& b : all) {
            auto text = [&](const Box& x) { return RD32(x.object + 0x38) == menu + TEXT_MOUSE; };
            if (!first || (text(*first) && !text(b)) ||
                (text(*first) == text(b) && (b.y() < first->y() - 4 || (std::fabs(b.y() - first->y()) <= 4 && b.x() < first->x()))))
                first = &b;
        }
        if (!first) return false;
        choose(menu, *first);
        return true;
    }
    if (vk == VK_RETURN) return false;

    const uint32_t kind = RD32(selected + 0x34);
    const bool across = vk == VK_LEFT || vk == VK_RIGHT;
    const uint32_t arrow = menu + KEY_DOWN;
    if (kind == SLIDER && across) {
        uint32_t step = RD32(selected + 0x140);
        WR32(selected + 0x140, step * 8);                       // one of some 185 at a time, as it has it
        guest_callback(arrow, {(uint32_t)vk, 0});
        WR32(selected + 0x140, step);
        return true;
    }
    if (kind == LIST) {                                         // through its lines, and out of it at its end
        uint32_t line = RD32(selected + 0x130);
        guest_callback(arrow, {(uint32_t)vk, 0});
        if (RD32(selected + 0x130) != line) return true;
    }

    const Box* best = nullptr;
    float least = 0;
    for (const Box& b : all) {
        float dx = b.x() - from.x(), dy = b.y() - from.y();
        float ahead = vk == VK_LEFT ? -dx : vk == VK_RIGHT ? dx : vk == VK_UP ? -dy : dy;
        float aside = std::fabs(across ? dy : dx);
        // how far apart they are sideways: nothing when one is in front of the other
        float gap = across ? std::fmax(b.top - from.bottom, from.top - b.bottom) : std::fmax(b.left - from.right, from.left - b.right);
        if (ahead < 4 || ahead < aside * 0.3f) continue;
        float cost = ahead + 0.3f * aside + 2 * std::fmax(gap, 0.0f);
        if (!best || cost < least) best = &b, least = cost;
    }
    if (best) choose(menu, *best);
    return true;
}

}  // namespace spb
