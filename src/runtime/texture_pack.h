// Texture packs: replacement pictures for the game's textures (Sega Rally 2 Native's
// texture_pack.h, for the textures Direct3D is given here).
//
// Every texture is known by a hash of its pixels as the renderer gets them (0xAARRGGBB,
// after the colour key), so the same one is recognised whenever the game loads it again.
// A file named after that hash replaces it, at any resolution and with its own alpha:
// textures/hud/<hash>.png next to res/, for HD HUD. They are drawn for this port, never
// made from the game's own (LICENSE); SPB_TEXTURE_DUMP=<folder> writes each texture the
// game uses there once, <hash>.png, to find which hash a piece of the HUD has.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace spb {

// root: the folder that has res/ (and textures/)
void texture_pack_init(const std::string& root);
// HD HUD: whether textures/hud's pictures are used. A change counts up texture_pack_generation,
// and textures given before it are given again
void texture_pack_hud(bool on);
uint32_t texture_pack_generation();

uint64_t texture_hash(int w, int h, const unsigned* argb);
// The replacement of that texture, or null. Its pixels are 0xAARRGGBB, w x h
struct PackPicture {
    int w = 0, h = 0;
    std::vector<unsigned> argb;
};
const PackPicture* texture_pack_find(uint64_t hash);
// SPB_TEXTURE_DUMP: the texture written as <hash>.png, the first time it is met
void texture_pack_dump(uint64_t hash, int w, int h, const unsigned* argb);

}  // namespace spb
