// DirectSound, as far as the game's sound DLL uses it (WAVx2BVR.dll: two
// dimensions, no notifications), over our own audio output (src/audio).
//
// A buffer is guest memory the game fills and a place in it that moves as it
// plays. They are mixed here, 10 ms at a time, by a thread that goes by the
// clock and not by the sound card: the places move the same with no card at
// all, and the output (Sega Rally 2 Native's) makes up for the difference
// between both clocks. The numbers are what Windows 11 answers on the PC the
// translation was checked on (2026-12-04), which mixes in steps of 10 ms too.
// Addresses are WAVx2BVR.dll's at its own base, 0x10000000.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>

#include "audio_out.h"
#include "menu_music.h"
#include "winapi.h"
#include "winapi_com.h"

namespace spb {
namespace {

constexpr int RATE = AudioStream::kInRate, STEP = RATE / 100;       // what is mixed, and how much at a time
constexpr uint32_t DSERR_INVALIDPARAM_ = 0x80070057, DSERR_CONTROLUNAVAIL_ = 0x8878001e;
enum { FLAG_PRIMARY = 1, FLAG_SOFTWARE = 8, FLAG_FREQUENCY = 0x20, FLAG_PAN = 0x40, FLAG_VOLUME = 0x80 };
enum { STATUS_PLAYING = 1, STATUS_LOOPING = 4 };
constexpr uint32_t WAVEFORMAT_BYTES = 16;

// The samples: one block for a buffer and the ones made from it (DuplicateSoundBuffer)
struct Samples {
    uint32_t at = 0, bytes = 0;         // in the guest's memory
    ~Samples() { guest_free(at); }
};

struct Sound {
    uint32_t object = 0, flags = 0;
    std::shared_ptr<Samples> samples;   // none for the primary one, which is the mix itself
    // WAVEFORMATEX, plain samples. The game changes the primary one's as it reads it (0x1000e1b5), which
    // is this in Windows until then: 22050 frames a second, 2 channels, 8 bits
    uint8_t format[18] = {1, 0, 2, 0, 0x22, 0x56, 0, 0, 0x44, 0xac, 0, 0, 2, 0, 8, 0, 0, 0};
    int channels = 2, bits = 16, rate = 22050;
    uint32_t frequency = 22050;
    int volume = 0, pan = 0;            // hundredths of a dB; pan: to the right
    bool playing = false, looping = false;
    double place = 0;                   // in frames
    float left = 0, right = 0;          // how loud it last was on each side: it changes along a step, not at once
    bool fresh = true;                  // it starts: nothing to change from

    uint32_t frame() const { return (uint32_t)(channels * bits / 8); }
    bool music() const { return samples && samples->bytes >= (uint32_t)rate * frame() / 2; }
    uint32_t frames() const { return samples ? samples->bytes / frame() : 0; }
};

std::mutex g_mutex;                     // all below
std::unordered_map<uint32_t, std::unique_ptr<Sound>> g_sounds;
uint32_t g_next;

std::once_flag g_started;
AudioOut g_out;
std::thread g_mixer;
std::atomic<bool> g_run;
std::atomic<float> g_volume{1};
std::atomic<bool> g_game_on;            // the game made its DirectSound: its memory is there to look at
MenuMusic g_menu_music;
// Hushed while the menus' music plays: the game's music, its one buffer of half a second or more
// (0.8 s: the effects' is 0.2 s). The mixing thread's
bool g_hush_music;
float g_music_peak;                     // how loud the game's music was in the last step

// ---- the mix -----------------------------------------------------------------------------
float decibels(int hundredths) { return hundredths <= -10000 ? 0.0f : std::pow(10.0f, (float)hundredths / 2000.0f); }

float sample(const Sound& s, int64_t frame, int channel) {
    int64_t n = s.frames();
    if (frame < 0 || frame >= n) {
        if (!s.looping) return 0;
        frame = ((frame % n) + n) % n;
    }
    const uint8_t* p = g_guest + s.samples->at + frame * s.frame() + (channel < s.channels ? channel : 0) * s.bits / 8;
    if (s.bits == 8) return (float)(*p - 128) / 128.0f;
    int16_t v;
    std::memcpy(&v, p, 2);
    return (float)v / 32768.0f;
}

// One step of one buffer, on top of `out` (STEP frames of AudioStream's channels)
void mix(Sound& s, float* out) {
    int64_t n = s.frames();
    if (!n) return;
    float hush = g_hush_music && s.music() ? 0.0f : 1.0f;
    float left = decibels(s.volume) * decibels(s.pan > 0 ? -s.pan : 0) * hush;
    float right = decibels(s.volume) * decibels(s.pan < 0 ? s.pan : 0) * hush;
    if (s.fresh) s.left = left, s.right = right, s.fresh = false;
    double step = (double)s.frequency / RATE;
    // (the game's music is looked at hushed too: whether it still plays)
    bool silent = left == 0 && right == 0 && s.left == 0 && s.right == 0 && !s.music();
    for (int i = 0; i < STEP; i++) {
        if (!silent) {
            int64_t k = (int64_t)s.place;
            float t = (float)(s.place - (double)k), at = (float)(i + 1) / STEP;
            float v[2] = {};
            for (int ch = 0; ch < s.channels; ch++) {
                // between its samples: a curve through the four around it (Catmull-Rom)
                float a = sample(s, k - 1, ch), b = sample(s, k, ch), d = sample(s, k + 1, ch), e = sample(s, k + 2, ch);
                v[ch] = b + 0.5f * t * (d - a + t * (2 * a - 5 * b + 4 * d - e + t * (3 * (b - d) + e - a)));
            }
            if (s.channels == 1) v[1] = v[0];
            if (s.music()) g_music_peak = std::max({g_music_peak, std::fabs(v[0]), std::fabs(v[1])});
            out[0] += v[0] * (s.left + (left - s.left) * at);
            out[1] += v[1] * (s.right + (right - s.right) * at);
        }
        out += AudioStream::kInChannels;
        s.place += step;
        if (s.place >= (double)n) {
            if (!s.looping) {
                s.playing = false;
                s.place = 0;
                break;
            }
            s.place = std::fmod(s.place, (double)n);
        }
    }
    s.left = left;
    s.right = right;
}

// SPB_AUDIO_DUMP=<file>: everything mixed, as a .wav (the sizes in its header are right once it ends well)
struct Dump {
    FILE* f = nullptr;
    uint32_t bytes = 0;
    void open() {
        if (const char* path = std::getenv("SPB_AUDIO_DUMP"); path && *path) f = std::fopen(path, "wb");
        if (f) header();
    }
    void header() {
        uint32_t h[11] = {0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00020001, RATE, RATE * 4, 0x00100004, 0x61746164, bytes};
        std::fseek(f, 0, SEEK_SET);
        std::fwrite(h, 4, 11, f);
        std::fseek(f, 0, SEEK_END);
    }
    void write(const float* frames) {
        if (!f) return;
        int16_t out[STEP * 2];
        for (int i = 0; i < STEP; i++)
            for (int ch = 0; ch < 2; ch++)
                out[i * 2 + ch] = (int16_t)std::lround(std::clamp(frames[i * AudioStream::kInChannels + ch], -1.0f, 1.0f) * 32767.0f);
        std::fwrite(out, 4, STEP, f);
        bytes += sizeof out;
    }
    void close() {
        if (!f) return;
        header();
        std::fclose(f);
        f = nullptr;
    }
} g_dump;

void mixer() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    timeBeginPeriod(1);
    LARGE_INTEGER hz, t;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&t);
    LONGLONG next = t.QuadPart;
    float out[STEP * AudioStream::kInChannels];
    float game = 0, volume = 0;
    int quiet = 0, hushed_for = 0;              // steps the game's music was silent, and hushed out of the menus
    auto ramp = [&](float before, float after) {     // along a step, as a sound's own
        for (int i = 0; i < STEP; i++)
            for (int ch = 0; ch < AudioStream::kInChannels; ch++)
                out[i * AudioStream::kInChannels + ch] *= before + (after - before) * (float)(i + 1) / STEP;
    };
    while (g_run) {
        std::memset(out, 0, sizeof out);
        // the game frozen (our menus) goes silent in a step, and no place moves after it
        float game_before = game, before = volume;
        game = guest_frozen() ? 0.0f : 1.0f;
        volume = g_volume;
        // the menus' music: not in a race (nor in the pause over it). The game's is hushed until
        // its menu music is over: as the race loads it stops it, and starts the race's after a
        // silence of seconds (a race can start a moment before that)
        bool allowed = !(g_game_on && race_on());
        quiet = game == 0 ? quiet : g_music_peak < 1e-4f ? quiet + 1 : 0;
        if (g_menu_music.on(allowed)) g_hush_music = true, hushed_for = 0;
        else if (g_hush_music && (quiet >= 10 || ++hushed_for >= 1000)) g_hush_music = false;      // (or 10 s)
        g_music_peak = 0;
        if (game_before != 0 || game != 0) {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (auto& s : g_sounds)
                if (s.second->playing) mix(*s.second, out);
        }
        ramp(game_before, game);
        g_menu_music.mix(out, STEP, AudioStream::kInChannels, RATE, allowed);
        ramp(before, volume);                       // VOLUME, over both
        g_out.push(out, STEP);
        g_dump.write(out);
        next += hz.QuadPart / 100;
        QueryPerformanceCounter(&t);
        if (t.QuadPart > next + hz.QuadPart) next = t.QuadPart;         // the PC slept
        while (t.QuadPart < next) {
            Sleep((DWORD)((next - t.QuadPart) * 1000 / hz.QuadPart) + 1);
            QueryPerformanceCounter(&t);
        }
    }
    timeEndPeriod(1);
}

void start() {
    std::call_once(g_started, [] {
        g_dump.open();
        g_run = true;
        g_out.set_speakers(AudioStream::Speakers::Front);
        g_out.start();
        g_mixer = std::thread(mixer);
    });
}

// ---- a buffer --------------------------------------------------------------------------------
Sound& self(Ctx* c) {                   // with g_mutex held
    auto it = g_sounds.find(RD32(ARG(0) + 8));
    if (it == g_sounds.end()) throw GuestStop(false, "a sound buffer that is not there");
    return *it->second;
}
#define SOUND                                    \
    std::lock_guard<std::mutex> lock(g_mutex);   \
    Sound& s = self(c);                          \
    c->eax = 0

void set_format(Sound& s, uint32_t format) {
    // WAVEFORMATEX: what it is, channels, frames a second, bytes a second, bytes a frame, bits
    uint32_t rate = RD32(format + 4);
    int channels = RD16(format + 2), bits = RD16(format + 14);
    if (RD16(format) != 1 || channels < 1 || channels > 2 || (bits != 8 && bits != 16) || !rate)
        throw GuestStop(false, "a sound buffer of kind " + std::to_string(RD16(format)) + ", " + std::to_string(channels) +
                                   " channels, " + std::to_string(bits) + " bits is not implemented");
    std::memcpy(s.format, ptr(format), WAVEFORMAT_BYTES);
    s.channels = channels;
    s.bits = bits;
    s.rate = (int)rate;
    s.frequency = rate;
}

void Sound_Release(Ctx* c) {
    uint32_t left = RD32(ARG(0) + 4) - 1;
    WR32(ARG(0) + 4, left);
    c->eax = left;
    if (left) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sounds.erase(RD32(ARG(0) + 8));
    guest_free(ARG(0));
}
void Sound_GetCaps(Ctx* c) {
    // (this, DSBCAPS: size, flags, bytes, how fast it unlocks, how much it takes of the processor)
    SOUND;
    WR32(ARG(1) + 4, s.flags | FLAG_SOFTWARE);
    WR32(ARG(1) + 8, s.samples ? s.samples->bytes : 0x8000);
    WR32(ARG(1) + 12, 0);
    WR32(ARG(1) + 16, 0);
}
uint32_t play_bytes(const Sound& s) { return (uint32_t)s.place * s.frame(); }
// Where the game may write from: what is mixed next is behind it
uint32_t write_bytes(const Sound& s) {
    uint32_t n = s.frames();
    if (!n) return 0;
    return (uint32_t)(((uint64_t)s.place + (s.playing ? s.frequency / 50 : 0)) % n) * s.frame();
}
void Sound_GetCurrentPosition(Ctx* c) {
    // (this, where it plays, from where it can be written), both in bytes
    SOUND;
    if (ARG(1)) WR32(ARG(1), play_bytes(s));
    if (ARG(2)) WR32(ARG(2), write_bytes(s));
}
void Sound_GetFormat(Ctx* c) {
    // (this, WAVEFORMATEX, its size, where the size written goes)
    SOUND;
    uint32_t n = std::min<uint32_t>(ARG(2), sizeof s.format);
    if (ARG(1)) std::memcpy(ptr(ARG(1)), s.format, n);
    if (ARG(3)) WR32(ARG(3), ARG(1) ? n : (uint32_t)sizeof s.format);
}
void Sound_GetVolume(Ctx* c) { SOUND; WR32(ARG(1), (uint32_t)s.volume); }
void Sound_GetPan(Ctx* c) { SOUND; WR32(ARG(1), (uint32_t)s.pan); }
void Sound_GetFrequency(Ctx* c) { SOUND; WR32(ARG(1), s.frequency); }
void Sound_GetStatus(Ctx* c) {
    SOUND;
    WR32(ARG(1), s.playing ? STATUS_PLAYING | (s.looping ? STATUS_LOOPING : 0) : 0);
}
void Sound_Lock(Ctx* c) {
    // (this, from, bytes, address, its bytes, address of the rest at the start, its bytes, flags)
    SOUND;
    if (!s.samples) throw GuestStop(false, "Lock of the primary sound buffer is not implemented");
    uint32_t total = s.samples->bytes, from = ARG(1), n = ARG(2), flags = ARG(7);
    if (flags & 1) from = write_bytes(s);               // DSBLOCK_FROMWRITECURSOR
    if (flags & 2) n = total;                           // DSBLOCK_ENTIREBUFFER
    if (from >= total || !n || n > total) { c->eax = DSERR_INVALIDPARAM_; return; }
    uint32_t first = std::min(n, total - from);
    WR32(ARG(3), s.samples->at + from);
    WR32(ARG(4), first);
    if (ARG(5)) WR32(ARG(5), n > first ? s.samples->at : 0);
    if (ARG(6)) WR32(ARG(6), n - first);
}
void Sound_Play(Ctx* c) {
    // (this, 0, priority, 1: again and again)
    SOUND;
    if (!s.samples) return;                             // the primary one: the mix always goes on
    s.fresh = !s.playing;
    s.looping = (ARG(3) & 1) != 0;
    s.playing = true;
}
void Sound_SetCurrentPosition(Ctx* c) {
    SOUND;
    uint32_t frame = ARG(1) / s.frame();
    if (frame >= s.frames()) { c->eax = DSERR_INVALIDPARAM_; return; }
    s.place = frame;
}
void Sound_SetFormat(Ctx* c) {
    // Only the primary one has it: in what it mixes, which for us is always the same
    SOUND;
    set_format(s, ARG(1));
}
void Sound_SetVolume(Ctx* c) {
    SOUND;
    if (!(s.flags & FLAG_VOLUME)) { c->eax = DSERR_CONTROLUNAVAIL_; return; }
    if ((int32_t)ARG(1) > 0 || (int32_t)ARG(1) < -10000) { c->eax = DSERR_INVALIDPARAM_; return; }
    s.volume = (int32_t)ARG(1);
}
void Sound_SetPan(Ctx* c) {
    SOUND;
    if (!(s.flags & FLAG_PAN)) { c->eax = DSERR_CONTROLUNAVAIL_; return; }
    if ((int32_t)ARG(1) > 10000 || (int32_t)ARG(1) < -10000) { c->eax = DSERR_INVALIDPARAM_; return; }
    s.pan = (int32_t)ARG(1);
}
void Sound_SetFrequency(Ctx* c) {
    // (this, frames a second; 0: its own)
    SOUND;
    if (!(s.flags & FLAG_FREQUENCY)) { c->eax = DSERR_CONTROLUNAVAIL_; return; }
    uint32_t f = ARG(1) ? ARG(1) : (uint32_t)s.rate;
    if (f < 100 || f > 200000) { c->eax = DSERR_INVALIDPARAM_; return; }
    s.frequency = f;
}
void Sound_Stop(Ctx* c) {
    SOUND;
    s.playing = false;
}

uint32_t new_sound(std::unique_ptr<Sound> s) {
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, nullptr}, {"AddRef", 1, com_AddRef}, {"Release", 1, Sound_Release}, {"GetCaps", 2, Sound_GetCaps},
        {"GetCurrentPosition", 3, Sound_GetCurrentPosition}, {"GetFormat", 4, Sound_GetFormat}, {"GetVolume", 2, Sound_GetVolume},
        {"GetPan", 2, Sound_GetPan}, {"GetFrequency", 2, Sound_GetFrequency}, {"GetStatus", 2, Sound_GetStatus},
        {"Initialize", 3, nullptr}, {"Lock", 8, Sound_Lock}, {"Play", 4, Sound_Play},
        {"SetCurrentPosition", 2, Sound_SetCurrentPosition}, {"SetFormat", 2, Sound_SetFormat}, {"SetVolume", 2, Sound_SetVolume},
        {"SetPan", 2, Sound_SetPan}, {"SetFrequency", 2, Sound_SetFrequency}, {"Stop", 1, Sound_Stop}, {"Unlock", 5, com_ok},
        {"Restore", 1, com_ok},
    };
    std::lock_guard<std::mutex> lock(g_mutex);
    uint32_t id = ++g_next;
    uint32_t object = s->object = new_object("IDirectSoundBuffer", METHODS, &table, id);
    g_sounds[id] = std::move(s);
    return object;
}

// ---- the sound card ------------------------------------------------------------------------------
void DirectSound_CreateSoundBuffer(Ctx* c) {
    // (this, DSBUFFERDESC: size, flags, bytes, 0, WAVEFORMATEX; where it goes, 0)
    uint32_t d = ARG(1), bytes = RD32(d + 8), format = RD32(d + 16);
    auto s = std::make_unique<Sound>();
    s->flags = RD32(d + 4);
    if (!(s->flags & FLAG_PRIMARY)) {
        if (!format || bytes < 4 || bytes > 0x0fffffff) { c->eax = DSERR_INVALIDPARAM_; return; }
        set_format(*s, format);
        s->samples = std::make_shared<Samples>();
        s->samples->bytes = bytes - bytes % s->frame();
        s->samples->at = guest_malloc(bytes, true);
        if (!s->samples->at) throw GuestStop(false, "no memory for a sound buffer");
    }
    WR32(ARG(2), new_sound(std::move(s)));
    c->eax = 0;
}
void DirectSound_DuplicateSoundBuffer(Ctx* c) {
    // (this, the one whose samples it plays too, where it goes)
    auto copy = std::make_unique<Sound>();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_sounds.find(RD32(ARG(1) + 8));
        if (it == g_sounds.end() || !it->second->samples) { c->eax = DSERR_INVALIDPARAM_; return; }
        *copy = *it->second;
    }
    copy->playing = false;
    copy->place = 0;
    WR32(ARG(2), new_sound(std::move(copy)));
    c->eax = 0;
}
void DirectSound_GetCaps(Ctx* c) {
    // (this, DSCAPS): flags, the slowest and fastest buffer, and one of each in the card
    uint32_t p = ARG(1), size = RD32(p);
    if (size < 96) { c->eax = DSERR_INVALIDPARAM_; return; }
    std::memset(ptr(p + 4), 0, size - 4);
    static const uint32_t CAPS[] = {0xf1f, 100, 200000, 1, 1, 1, 1};
    std::memcpy(ptr(p + 4), CAPS, sizeof CAPS);
    c->eax = 0;
}

void DirectSoundCreate_(Ctx* c) {
    // (card, where it goes, 0)
    static uint32_t table;
    static const std::vector<Method> METHODS = {
        {"QueryInterface", 3, nullptr}, {"AddRef", 1, com_AddRef}, {"Release", 1, com_Release},
        {"CreateSoundBuffer", 4, DirectSound_CreateSoundBuffer}, {"GetCaps", 2, DirectSound_GetCaps},
        {"DuplicateSoundBuffer", 3, DirectSound_DuplicateSoundBuffer}, {"SetCooperativeLevel", 3, com_ok},
        {"Compact", 1, com_ok}, {"GetSpeakerConfig", 2, nullptr}, {"SetSpeakerConfig", 2, com_ok}, {"Initialize", 2, com_ok},
    };
    g_game_on = true;
    start();
    WR32(ARG(1), new_object("IDirectSound", METHODS, &table));
    c->eax = 0;
}
void DirectSoundEnumerateA_(Ctx* c) {
    // (callback(guid, description, driver, context), context): the one the player chose in Windows, guid 0
    uint32_t callback = ARG(0), context = ARG(1);
    uint32_t what = guest_strdup("Primary Sound Driver"), driver = guest_strdup("");
    guest_call(c, callback, {0, what, driver, context});
    guest_free(what);
    guest_free(driver);
    c->eax = 0;
}

const ApiDef DSOUND[] = {
    {"DSOUND", "DirectSoundCreate", 3, DirectSoundCreate_},
    {"DSOUND", "DirectSoundEnumerateA", 2, DirectSoundEnumerateA_},
};

}  // namespace

void winapi_dsound_register() { api_register(DSOUND, (int)(sizeof DSOUND / sizeof DSOUND[0])); }

void sound_volume(float volume) { g_volume = volume; }

void sound_menu_music_open(const std::vector<std::filesystem::path>& files) { g_menu_music.open(files); }

void sound_menu_music(bool want, int music_255) {
    // As loud as the game plays it: measured against its own mix at MUSIC 10, on its car choice
    // (2026-12-06), 0.94 of the stream on the left and 0.97 on the right, and in step with MUSIC
    float k = (float)std::clamp(music_255, 0, 255) / 255.0f;
    g_menu_music.set(want, 0.94f * k, 0.97f * k);
    if (want) start();
}

void sound_end() {
    g_menu_music.close();
    if (!g_run.exchange(false)) return;
    g_mixer.join();
    g_out.stop();
    g_dump.close();
}

}  // namespace spb
