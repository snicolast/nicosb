// The menus' music (menu_music.cpp): a bank made here with two APM streams of
// a tune (IMA ADPCM, encoded here) has its longest one found and decoded back
// to the tune; mixed, it comes in, plays at its gain and goes out; a 16-bit
// .wav is read too.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "menu_music.h"

static int g_failed = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            printf("FAILED line %d: %s\n", __LINE__, #cond);            \
            g_failed++;                                                 \
        }                                                               \
    } while (0)

namespace {
constexpr double kPi = 3.14159265358979323846;

const int STEPS[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
    1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
const int INDEX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

struct Encoder {
    int last = 0, index = 7;
    int nibble(int sample) {
        int step = STEPS[index], diff = sample - last, n = 0;
        if (diff < 0) n = 8, diff = -diff;
        int got = step >> 3;
        if (diff >= step) n |= 4, diff -= step, got += step;
        if (diff >= step >> 1) n |= 2, diff -= step >> 1, got += step >> 1;
        if (diff >= step >> 2) n |= 1, got += step >> 2;
        last = n & 8 ? last - got : last + got;
        last = last < -32768 ? -32768 : last > 32767 ? 32767 : last;
        index += INDEX[n & 7];
        index = index < 0 ? 0 : index > 88 ? 88 : index;
        return n;
    }
};

void put32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; i++) b[at + size_t(i)] = uint8_t(v >> (8 * i));
}

// Left a 440 Hz tone, right 660 Hz, `frames` (even) at 22050 Hz
double tone(int side, size_t frame) { return 0.5 * std::sin(2 * kPi * (side ? 660.0 : 440.0) * double(frame) / 22050.0); }

std::vector<uint8_t> apm(size_t frames) {
    std::vector<uint8_t> s(0x64 + frames, 0);
    s[0] = 0x00, s[1] = 0x20, s[2] = 2;
    put32(s, 4, 22050);
    std::memcpy(&s[0x14], "vs12", 4);
    for (int c = 0; c < 2; c++) put32(s, 0x2c + size_t(c) * 0x0c, 7);   // step index 7, last sample 0
    std::memcpy(&s[0x60], "DATA", 4);
    Encoder e[2];
    for (size_t f = 0; f < frames; f += 2)
        for (int c = 0; c < 2; c++) {
            int hi = e[c].nibble(int(std::lround(tone(c, f) * 32767)));
            int lo = e[c].nibble(int(std::lround(tone(c, f + 1) * 32767)));
            s[0x64 + f + size_t(c)] = uint8_t(hi << 4 | lo);
        }
    return s;
}

std::vector<uint8_t> bank(size_t short_frames, size_t long_frames) {
    std::vector<uint8_t> a = apm(short_frames), b = apm(long_frames);
    const size_t table = 0x20, data = table + 3 * 0x5c;
    std::vector<uint8_t> k(data, 0);
    put32(k, 0x0c, uint32_t(table));
    put32(k, 0x10, 3);
    // one that is not a stream (plain samples), bigger than both
    put32(k, table + 12, 0x100000);
    put32(k, table + 16, 0);
    put32(k, table + 0x5c + 12, uint32_t(a.size()));
    put32(k, table + 0x5c + 16, uint32_t(data));
    put32(k, table + 2 * 0x5c + 12, uint32_t(b.size()));
    put32(k, table + 2 * 0x5c + 16, uint32_t(data + a.size()));
    k.insert(k.end(), a.begin(), a.end());
    k.insert(k.end(), b.begin(), b.end());
    return k;
}
}  // namespace

int main() {
    {
        MenuMusic m;
        CHECK(m.load_bank(bank(2000, 22050 * 2)));
        CHECK(m.rate() == 22050);
        CHECK(m.length() == 22050 * 2);   // the longer stream
        double err = 0;
        size_t n = 0;
        for (size_t f = 2000; f < m.length(); f++)
            for (int c = 0; c < 2; c++, n++) err += std::pow(m.pcm()[f * 2 + size_t(c)] - tone(c, f), 2);
        err = std::sqrt(err / double(n));
        printf("decoded: %zu frames, error %.4f\n", m.length(), err);
        CHECK(err < 0.01);

        // mixed at 44100: in in a second, at its gain, out in half a second
        const int rate = 44100, channels = 4;
        std::vector<float> out(size_t(rate) * 2 * channels, 0.0f);
        m.set(true, 0.5f, 0.25f);
        CHECK(!m.on(false) && m.on(true));
        m.mix(out.data(), size_t(rate) * 2, channels, rate, true);
        double sum[2] = {};
        for (size_t i = size_t(rate) * 3 / 2; i < size_t(rate) * 2; i++)
            for (int c = 0; c < 2; c++) sum[c] += double(out[i * channels + size_t(c)]) * out[i * channels + size_t(c)];
        double rms[2] = {std::sqrt(sum[0] / (rate / 2)), std::sqrt(sum[1] / (rate / 2))};
        printf("mixed: rms %.3f %.3f (want %.3f %.3f)\n", rms[0], rms[1], 0.5 * 0.5 / std::sqrt(2), 0.25 * 0.5 / std::sqrt(2));
        CHECK(std::fabs(rms[0] - 0.5 * 0.5 / std::sqrt(2)) < 0.005);
        CHECK(std::fabs(rms[1] - 0.25 * 0.5 / std::sqrt(2)) < 0.005);
        CHECK(std::fabs(out[10 * channels]) < 0.001);   // (it starts from nothing)
        CHECK(out[2] == 0 && out[3] == 0);              // nothing behind
        std::fill(out.begin(), out.end(), 0.0f);
        m.mix(out.data(), size_t(rate), channels, rate, false);   // a race: out
        float tail = 0;
        for (size_t i = size_t(rate) / 2 + 10; i < size_t(rate); i++) tail = std::fmax(tail, std::fabs(out[i * channels]));
        CHECK(tail == 0);
    }
    {
        // a mono 16-bit .wav
        std::vector<uint8_t> w(44 + 200, 0);
        std::memcpy(&w[0], "RIFF", 4), std::memcpy(&w[8], "WAVEfmt ", 8);
        put32(w, 16, 16), put32(w, 20, 0x00010001), put32(w, 24, 32000), put32(w, 28, 64000), put32(w, 32, 0x00100002);
        std::memcpy(&w[36], "data", 4), put32(w, 40, 200);
        w[44] = 0x00, w[45] = 0x40;   // 0.5
        MenuMusic m;
        CHECK(m.load_wav(w));
        CHECK(m.rate() == 32000 && m.length() == 100);
        CHECK(m.pcm()[0] == 0.5f && m.pcm()[1] == 0.5f);
        CHECK(!m.load_bank(bank(100, 200)));   // read already
    }
    if (g_failed) printf("%d FAILED\n", g_failed);
    else printf("all passed\n");
    return g_failed ? 1 : 0;
}
