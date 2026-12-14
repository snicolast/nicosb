#include "menu_music.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace {

bool read_file(const std::filesystem::path& path, std::vector<uint8_t>& bytes) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    std::streamoff size = f.tellg();
    if (size <= 0 || size >= (256ll << 20)) return false;
    bytes.resize(size_t(size));
    f.seekg(0);
    return bool(f.read(reinterpret_cast<char*>(bytes.data()), size));
}

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

const int16_t STEPS[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
    1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
const int8_t INDEX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

// One IMA ADPCM nibble of a channel: its next sample
int adpcm(int nibble, int& last, int& index) {
    int step = STEPS[index], diff = step >> 3;
    if (nibble & 4) diff += step;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 1) diff += step >> 2;
    last = std::clamp(nibble & 8 ? last - diff : last + diff, -32768, 32767);
    index = std::clamp(index + INDEX[nibble & 7], 0, 88);
    return last;
}

// An APM stream (menu_music.h) of `bytes` at `p`, as stereo
bool decode_apm(const uint8_t* p, size_t bytes, std::vector<float>& pcm, int& rate) {
    if (bytes <= 0x64 || le16(p) != 0x2000 || std::memcmp(p + 0x14, "vs12", 4) != 0) return false;
    int channels = le16(p + 2);
    rate = int(le32(p + 4));
    if (channels < 1 || channels > 2 || rate < 8000 || rate > 96000) return false;
    int last[2], index[2];
    for (int c = 0; c < channels; c++) {
        const uint8_t* state = p + 0x2c + (channels - 1 - c) * 0x0c;
        index[c] = std::clamp(int(le32(state)), 0, 88);
        last[c] = std::clamp(int(int32_t(le32(state + 4))), -32768, 32767);
    }
    const uint8_t* data = p + 0x64;
    size_t n = (bytes - 0x64) / size_t(channels);   // bytes of each channel: two samples each
    pcm.assign(n * 4, 0.0f);
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < channels; c++) {
            uint8_t b = data[i * size_t(channels) + size_t(c)];
            float hi = float(adpcm(b >> 4, last[c], index[c])) / 32768.0f;
            float lo = float(adpcm(b & 15, last[c], index[c])) / 32768.0f;
            for (int side = c; side < (channels == 1 ? 2 : c + 1); side++) {
                pcm[i * 4 + size_t(side)] = hi;
                pcm[i * 4 + 2 + size_t(side)] = lo;
            }
        }
    return n > 0;
}

}  // namespace

bool MenuMusic::load_bank(const std::vector<uint8_t>& b) {
    if (ready_ || b.size() < 0x14) return false;
    uint32_t table = le32(&b[0x0c]), count = le32(&b[0x10]);
    const uint8_t* best = nullptr;
    size_t best_bytes = 0;
    for (uint32_t i = 0; i < count && table + (i + 1) * 0x5cull <= b.size(); i++) {
        const uint8_t* e = &b[table + i * 0x5c];
        uint32_t bytes = le32(e + 12), at = le32(e + 16);
        if (at < b.size() && bytes <= b.size() - at && bytes > best_bytes && bytes > 0x64 && le16(&b[at]) == 0x2000 &&
            std::memcmp(&b[at + 0x14], "vs12", 4) == 0)
            best = &b[at], best_bytes = bytes;
    }
    std::vector<float> pcm;
    int rate = 0;
    if (!best || !decode_apm(best, best_bytes, pcm, rate)) return false;
    pcm_ = std::move(pcm);
    rate_ = rate;
    ready_.store(true, std::memory_order_release);
    return true;
}

// 16-bit PCM, one or two channels (Sega Rally 2 Native's)
bool MenuMusic::load_wav(const std::vector<uint8_t>& b) {
    if (ready_ || b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) return false;
    int channels = 0, bits = 0, format = 0, rate = 0;
    for (size_t p = 12; p + 8 <= b.size();) {
        size_t size = le32(&b[p + 4]), body = p + 8;
        size = std::min(size, b.size() - body);
        if (std::memcmp(&b[p], "fmt ", 4) == 0 && size >= 16) {
            format = le16(&b[body]);
            channels = le16(&b[body + 2]);
            rate = int(le32(&b[body + 4]));
            bits = le16(&b[body + 14]);
            if (format == 0xFFFE && size >= 26) format = le16(&b[body + 24]);   // extensible: the real format
        } else if (std::memcmp(&b[p], "data", 4) == 0) {
            if (format != 1 || bits != 16 || channels < 1 || channels > 2 || rate < 8000 || rate > 192000) return false;
            size_t frames = size / (size_t(channels) * 2);
            if (!frames) return false;
            std::vector<float> pcm(frames * 2);
            for (size_t i = 0; i < frames; i++) {
                const uint8_t* s = &b[body + i * size_t(channels) * 2];
                pcm[i * 2] = float(int16_t(le16(s))) / 32768.0f;
                pcm[i * 2 + 1] = channels == 2 ? float(int16_t(le16(s + 2))) / 32768.0f : pcm[i * 2];
            }
            pcm_ = std::move(pcm);
            rate_ = rate;
            ready_.store(true, std::memory_order_release);
            return true;
        }
        p = body + size + (size & 1);
    }
    return false;
}

bool MenuMusic::load(const std::filesystem::path& file) {
    std::vector<uint8_t> bytes;
    return read_file(file, bytes) && (load_wav(bytes) || load_bank(bytes));
}

void MenuMusic::open(std::vector<std::filesystem::path> files) {
    if (loader_.joinable() || ready_) return;
    files_ = std::move(files);
    loader_ = std::thread([this] {
        for (const auto& file : files_) {
            std::error_code ec;
            if (!std::filesystem::exists(file, ec)) continue;
            if (load(file)) {
                std::printf("menu: music %s (%.0f s at %d Hz)\n", file.filename().string().c_str(), double(length()) / rate_, rate_);
                return;
            }
            std::printf("menu: could not read the music %s: it is not a 16-bit .wav\n", file.filename().string().c_str());
        }
    });
}

void MenuMusic::close() {
    want_ = false;
    if (loader_.joinable()) loader_.join();
}

void MenuMusic::set(bool want, float left, float right) {
    left_.store(left, std::memory_order_relaxed);
    right_.store(right, std::memory_order_relaxed);
    want_.store(want, std::memory_order_relaxed);
}

void MenuMusic::mix(float* out, size_t frames, int channels, int rate, bool allowed) {
    if (!ready_.load(std::memory_order_acquire) || channels < 2 || rate <= 0) return;
    const bool want = want_.load(std::memory_order_relaxed) && allowed;
    if (!want && level_ <= 0) return;
    const float gain[2] = {left_.load(std::memory_order_relaxed), right_.load(std::memory_order_relaxed)};
    const float up = 1.0f / float(rate), down = 2.0f / float(rate);
    const double step = double(rate_) / rate;
    const size_t n = pcm_.size() / 2;
    for (size_t i = 0; i < frames; i++) {
        level_ = want ? std::min(1.0f, level_ + up) : std::max(0.0f, level_ - down);
        if (level_ <= 0 && !want) break;
        // between its samples a curve through the four around it, as the game's own (winapi_dsound.cpp);
        // the end runs into the start: it loops
        size_t k = size_t(pos_);
        float t = float(pos_ - double(k));
        size_t a = (k + n - 1) % n, b = k % n, d = (k + 1) % n, e = (k + 2) % n;
        float* o = out + i * size_t(channels);
        for (int c = 0; c < 2; c++) {
            float pa = pcm_[a * 2 + c], pb = pcm_[b * 2 + c], pd = pcm_[d * 2 + c], pe = pcm_[e * 2 + c];
            float v = pb + 0.5f * t * (pd - pa + t * (2 * pa - 5 * pb + 4 * pd - pe + t * (3 * (pb - pd) + pe - pa)));
            o[c] += v * gain[c] * level_;
        }
        pos_ += step;
        if (pos_ >= double(n)) pos_ -= double(n);
    }
}
