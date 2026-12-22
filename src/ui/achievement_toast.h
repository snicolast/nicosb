// The notice of a new achievement, Sega Rally 2 Native's: a small panel that slides in from the
// right edge to the bottom right corner with a short chime, stays a few seconds and slides out,
// over the game, one achievement after another. Drawn on the CPU like the menus (frontend.cpp), in
// a picture of the window's corner that video/vk_ui.inc puts there. All of it from one thread.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

class AchievementToast {
public:
    bool init(const std::wstring& font_dir);
    void shutdown();
    void push(const std::wstring& name, const std::wstring& text) { queue_.push_back({name, text}); }
    bool showing() const { return !queue_.empty(); }
    void set_volume(float v) { volume_ = v; }   // 0..1, 0: no chime
    // How far from the window's bottom it stands, in pixels of a 1080 high one: over the speedometer
    void set_above(float y) { above_ = y; }
    // The picture for a window w x h: true when it changed. pic_w x pic_h of premultiplied BGRA, for
    // the window's bottom right corner; 0 x 0 when nothing is shown. `now` in seconds: a gap in the
    // calls (our pause) stops the notice's clock
    bool draw(int w, int h, double now, std::vector<uint32_t>& out, int& pic_w, int& pic_h);

private:
    struct Mask {
        int w = 0, h = 0, pad = 0, text_w = 0, ascent = 0;
        std::vector<uint8_t> a;
    };
    enum Family { TITLE, TEXT };
    HFONT font(Family f, int px);
    const Mask& mask(Family f, int px, const std::wstring& s);
    void text(Family f, int px, const std::wstring& s, int x, int y, uint32_t top, uint32_t bottom, float alpha);
    void fill(int x0, int y0, int x1, int y1, uint32_t rgb, float alpha);
    void shine(int x0, int y0, int x1, int y1, float pos);
    void chime();

    struct Notice { std::wstring name, text; };
    std::deque<Notice> queue_;
    double shown_at_ = -1, last_ = -1;   // when the front notice appeared; the last draw
    bool drawn_ = false;                 // the last picture has a panel...
    int win_w_ = 0, win_h_ = 0;          // ... in a window of this size
    float volume_ = 1, above_ = 48;
    std::vector<uint8_t> wav_;           // the chime, played from memory

    std::vector<HANDLE> font_handles_;
    std::vector<std::vector<char>> font_data_;
    std::map<std::pair<int, int>, HFONT> fonts_;
    std::map<std::wstring, Mask> masks_;
    HDC dc_ = nullptr;
    int w_ = 0, h_ = 0;
    uint32_t* px_ = nullptr;
};
