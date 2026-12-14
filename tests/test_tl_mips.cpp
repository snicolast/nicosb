// The textures' smaller versions (tl_mips), with the colour key and without.
#include <cstdio>
#include <vector>

#include "tl_frame.h"

static int g_failed;
static void same(const char* what, unsigned got, unsigned wanted) {
    if (got == wanted) return;
    std::printf("%s: %08x, not %08x\n", what, got, wanted);
    g_failed++;
}

int main() {
    const unsigned GREEN = 0xff008000, KEY = 0x00ff00ff;   // (the key's colour: alpha 0, tl_pixels)

    same("room for 4 x 2", (unsigned)tl_mips_size(4, 2), 8 + 2 + 1);
    same("room for 1 x 1", (unsigned)tl_mips_size(1, 1), 1);

    // half a tree, then nothing
    std::vector<unsigned> px = {GREEN, KEY, KEY, KEY,
                                GREEN, KEY, KEY, KEY};
    px.resize((size_t)tl_mips_size(4, 2));
    std::vector<unsigned> keyed = px;
    same("levels", (unsigned)tl_mips(keyed.data(), 4, 2, 1), 3);
    same("the picture as it is", keyed[1], KEY);
    same("half of it there, in its own colour", keyed[8], 0x80008000);
    same("nothing there, the colour of what is beside it", keyed[9], 0x00008000);
    same("a quarter", keyed[10], 0x40008000);

    // drawn without the key its colour is one more
    tl_mips(px.data(), 4, 2, 0);
    same("without the key", px[8], 0x80804080);
    same("without the key, all of it", px[9], KEY);

    return g_failed != 0;
}
