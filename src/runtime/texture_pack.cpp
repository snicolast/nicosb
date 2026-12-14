// Texture packs (texture_pack.h)
#include "texture_pack.h"

#include <windows.h>
#include <wincodec.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#pragma comment(lib, "windowscodecs.lib")

namespace spb {
namespace {

namespace fs = std::filesystem;

std::mutex g_mutex;
fs::path g_hud_dir;
std::unordered_set<uint64_t> g_hud_files;                   // the hashes textures/hud has
std::unordered_map<uint64_t, std::unique_ptr<PackPicture>> g_loaded;  // (null: it could not be read)
std::atomic<bool> g_hud;
std::atomic<uint32_t> g_generation{1};
std::unordered_set<uint64_t> g_dumped;

IWICImagingFactory* wic() {
    static IWICImagingFactory* factory = [] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IWICImagingFactory* f = nullptr;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
        return f;
    }();
    return factory;
}

// Any picture Windows can read, as BGRA with straight alpha (Frontend::load_image's)
bool read_picture(const fs::path& path, PackPicture& out) {
    IWICImagingFactory* f = wic();
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    UINT w = 0, h = 0;
    bool ok = f && SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
              SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(f->CreateFormatConverter(&conv)) &&
              SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                         WICBitmapPaletteTypeCustom)) &&
              SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 8192 && h <= 8192;
    if (ok) {
        out.w = (int)w, out.h = (int)h;
        out.argb.resize((size_t)w * h);
        ok = SUCCEEDED(conv->CopyPixels(nullptr, w * 4, (UINT)(out.argb.size() * 4), reinterpret_cast<BYTE*>(out.argb.data())));
    }
    for (IUnknown* p : {(IUnknown*)conv, (IUnknown*)frame, (IUnknown*)dec})
        if (p) p->Release();
    return ok;
}

bool write_png(const fs::path& path, int w, int h, const unsigned* argb) {
    IWICImagingFactory* f = wic();
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    bool ok = f && SUCCEEDED(f->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
              SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) &&
              SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize((UINT)w, (UINT)h)) &&
              SUCCEEDED(frame->SetPixelFormat(&format)) && format == GUID_WICPixelFormat32bppBGRA &&
              SUCCEEDED(frame->WritePixels((UINT)h, (UINT)w * 4, (UINT)(w * h * 4), (BYTE*)argb)) &&
              SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    for (IUnknown* p : {(IUnknown*)frame, (IUnknown*)enc, (IUnknown*)stream})
        if (p) p->Release();
    return ok;
}

std::string hex(uint64_t hash) {
    char name[17];
    std::snprintf(name, sizeof name, "%016llx", (unsigned long long)hash);
    return name;
}

}  // namespace

void texture_pack_init(const std::string& root) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_hud_dir = fs::u8path(root) / "textures" / "hud";
    std::error_code e;
    for (const auto& f : fs::directory_iterator(g_hud_dir, e)) {
        std::string name = f.path().stem().string();
        if (f.path().extension() != ".png" || name.size() != 16) continue;
        g_hud_files.insert(std::strtoull(name.c_str(), nullptr, 16));
    }
    if (!g_hud_files.empty()) std::printf("textures: %zu HD HUD pictures in %s\n", g_hud_files.size(), g_hud_dir.u8string().c_str());
}

void texture_pack_hud(bool on) {
    if (g_hud.exchange(on) != on) ++g_generation;
}
uint32_t texture_pack_generation() { return g_generation; }

// FNV-1a over the size and the pixels
uint64_t texture_hash(int w, int h, const unsigned* argb) {
    uint64_t x = 0xcbf29ce484222325ull;
    auto add = [&](uint32_t v) {
        for (int i = 0; i < 4; i++) x = (x ^ ((v >> (8 * i)) & 0xff)) * 0x100000001b3ull;
    };
    add((uint32_t)w), add((uint32_t)h);
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) add(argb[i]);
    return x;
}

const PackPicture* texture_pack_find(uint64_t hash) {
    if (!g_hud) return nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_hud_files.count(hash)) return nullptr;
    auto [it, fresh] = g_loaded.try_emplace(hash);
    if (fresh) {
        auto p = std::make_unique<PackPicture>();
        fs::path path = g_hud_dir / (hex(hash) + ".png");
        if (read_picture(path, *p)) it->second = std::move(p);
        else std::printf("textures: %s could not be read\n", path.u8string().c_str());
    }
    return it->second.get();
}

void texture_pack_dump(uint64_t hash, int w, int h, const unsigned* argb) {
    static const char* dir = std::getenv("SPB_TEXTURE_DUMP");
    if (!dir || !*dir) return;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_dumped.insert(hash).second) return;
    }
    std::error_code e;
    fs::create_directories(fs::u8path(dir), e);
    write_png(fs::u8path(dir) / (hex(hash) + ".png"), w, h, argb);
}

}  // namespace spb
