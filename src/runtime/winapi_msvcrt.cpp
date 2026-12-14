// MSVCRT, the C runtime's DLL: only the renderer uses it (the exe and menu.dll
// carry their own inside). All cdecl: the caller removes the arguments.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "winapi.h"

namespace spb {
namespace {

void malloc_(Ctx* c) { c->eax = guest_malloc(ARG(0), false); }
void free_(Ctx* c) { guest_free(ARG(0)); }
void memmove_(Ctx* c) {
    std::memmove(ptr(ARG(0)), ptr(ARG(1)), ARG(2));
    c->eax = ARG(0);
}
void stricmp_(Ctx* c) {
    const unsigned char *a = ptr<unsigned char>(ARG(0)), *b = ptr<unsigned char>(ARG(1));
    auto low = [](int ch) { return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch; };
    while (*a && low(*a) == low(*b)) a++, b++;
    c->eax = (uint32_t)(low(*a) - low(*b));
}
void initterm_(Ctx* c) {
    // (from, to): the C++ initialisers' table
    for (uint32_t p = ARG(0), end = ARG(1); p < end; p += 4)
        if (uint32_t fn = RD32(p)) guest_call(c, fn, {});
}
void ftol_(Ctx* c) {
    // st(0) as a 64-bit integer in edx:eax, cut towards zero
    double v = fpop(c);
    int64_t r = v > -9223372036854775808.0 && v < 9223372036854775808.0 ? (int64_t)v : INT64_MIN;
    c->eax = (uint32_t)r;
    c->edx = (uint32_t)(r >> 32);
}
void CIpow_(Ctx* c) {
    double y = fpop(c), x = fpop(c);
    fpush(c, std::pow(x, y));
}
uint32_t g_seed = 1;
void srand_(Ctx* c) { g_seed = ARG(0); }
void rand_(Ctx* c) {
    g_seed = g_seed * 214013u + 2531011u;       // the Microsoft runtime's
    c->eax = (g_seed >> 16) & 0x7fff;
}

// printf's text for the guest's format, its arguments at `arg` on the guest's stack
std::string format(const std::string& f, uint32_t arg) {
    std::string out;
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i] != '%') { out += f[i]; continue; }
        if (f[i + 1] == '%') { out += '%'; i++; continue; }
        std::string spec = "%";
        char buf[512], size = 0;
        for (i++; i < f.size() && std::strchr("-+ #0123456789.*lhI", f[i]); i++) {
            if (f[i] == '*') {
                spec += std::to_string((int32_t)RD32(arg));
                arg += 4;
            } else if (f[i] == 'l' || f[i] == 'h' || f[i] == 'I') size = f[i];     // (a long is an int here)
            else spec += f[i];
        }
        char kind = i < f.size() ? f[i] : 0;
        if (kind && std::strchr("diouxXc", kind)) {
            uint32_t v = RD32(arg);
            arg += 4;
            if (size == 'h') v = kind == 'd' || kind == 'i' ? (uint32_t)(int32_t)(int16_t)v : (uint16_t)v;
            std::snprintf(buf, sizeof buf, (spec + kind).c_str(), v);
            out += buf;
        } else if (kind && std::strchr("eEfgG", kind)) {
            std::snprintf(buf, sizeof buf, (spec + kind).c_str(), RDF64(arg));
            arg += 8;
            out += buf;
        } else if (kind == 's') {
            std::string s = RD32(arg) ? guest_str(RD32(arg)) : "(null)";
            arg += 4;
            int n = std::snprintf(nullptr, 0, (spec + "s").c_str(), s.c_str());
            std::string t((size_t)n + 1, '\0');
            std::snprintf(&t[0], t.size(), (spec + "s").c_str(), s.c_str());
            t.resize((size_t)n);
            out += t;
        } else {
            throw GuestStop(false, "sprintf: " + spec + (kind ? std::string(1, kind) : "") + " is not implemented");
        }
    }
    return out;
}
void sprintf_(Ctx* c) {
    std::string s = format(guest_str(ARG(1)), c->esp + 8);
    std::memcpy(ptr(ARG(0)), s.c_str(), s.size() + 1);
    c->eax = (uint32_t)s.size();
}

const ApiDef MSVCRT[] = {
    {"MSVCRT", "malloc", 0, malloc_},
    {"MSVCRT", "free", 0, free_},
    {"MSVCRT", "memmove", 0, memmove_},
    {"MSVCRT", "_stricmp", 0, stricmp_},
    {"MSVCRT", "_initterm", 0, initterm_},
    {"MSVCRT", "_adjust_fdiv", API_DATA, nullptr},
    {"MSVCRT", "_ftol", 0, ftol_},
    {"MSVCRT", "_CIpow", 0, CIpow_},
    {"MSVCRT", "srand", 0, srand_},
    {"MSVCRT", "rand", 0, rand_},
    {"MSVCRT", "sprintf", 0, sprintf_},
};

}  // namespace

void winapi_msvcrt_register() { api_register(MSVCRT, (int)(sizeof MSVCRT / sizeof MSVCRT[0])); }

}  // namespace spb
