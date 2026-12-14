// Music for the menus, as Sega Rally 2 Native has it: your own
// third_party/menu/music.wav if there is one, else the game's menu music, the
// long stream of DataBin/RESSON/Bnk_17.bnm, decoded from the player's install
// when the menu first opens. It loops while a menu is up and fades out when a
// race starts (winapi_dsound.cpp mixes it with the game's sound).
//
// The game itself only starts that music when the player has chosen ARCADE or
// CHAMPIONSHIP (its car choice), from the start. Ours goes on through there
// instead, and the game's own is hushed meanwhile (winapi_dsound.cpp).
//
// The bank: a table of 0x5c-byte entries (at the offset in its 0x0c, as many
// as its 0x10 says): 0 the sound's id, 3 its bytes, 4 where they are. A
// streamed one is Ubisoft's APM: 0x2000, its channels and rate, "vs12" at
// 0x14, each channel's ADPCM state at 0x2c (the last channel first: step
// index, last sample), and from 0x64 IMA ADPCM, high nibble first, a byte of
// each channel in turn. Portable C++: tests/test_menu_music.cpp.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <thread>
#include <vector>

class MenuMusic {
public:
    ~MenuMusic() { close(); }
    // The first of these files that can be read (a 16-bit PCM .wav, or the game's bank),
    // read on a thread of its own so nothing waits for it
    void open(std::vector<std::filesystem::path> files);
    void close();
    // One file, now: false if it is neither
    bool load(const std::filesystem::path& file);
    // From a bank's bytes: its longest stream. False if it has none
    bool load_bank(const std::vector<uint8_t>& bank);
    bool load_wav(const std::vector<uint8_t>& wav);

    // Any thread: whether it is wanted (in the menus), and how loud on each side
    // (1: the stream's full scale)
    void set(bool want, float left, float right);
    // Whether it plays (or is about to): wanted, read, and `allowed` (not in a race)
    bool on(bool allowed) const { return want_.load(std::memory_order_relaxed) && allowed && ready_.load(std::memory_order_acquire); }

    // The mixing thread: adds the music to `frames` frames of `channels` floats at
    // `rate` Hz (the first two the front pair). It comes in in a second, and when
    // not wanted or not allowed goes in half a second; faded out, it waits where it was
    void mix(float* out, size_t frames, int channels, int rate, bool allowed);

    int rate() const { return rate_; }
    size_t length() const { return pcm_.size() / 2; }   // frames
    const std::vector<float>& pcm() const { return pcm_; }

private:
    std::thread loader_;
    std::vector<std::filesystem::path> files_;

    // Written before ready_ is set, only read afterwards
    std::vector<float> pcm_;   // stereo, full scale = 1
    int rate_ = 0;
    std::atomic<bool> ready_{false};

    std::atomic<bool> want_{false};
    std::atomic<float> left_{0}, right_{0};

    // The mixing thread
    double pos_ = 0;    // frames into pcm_
    float level_ = 0;   // the fade, 0..1
};
