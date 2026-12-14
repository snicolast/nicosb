// The renderer (vk_present.h) as the program's threads share it: the game's engine draws in
// its own, and our menus in the window's or in one of theirs while the game loads.
#pragma once
#include <cstdint>
#include <mutex>

#define NOMINMAX
#include "vk_present.h"

namespace spb {

// Held by whoever calls any vkp_ function
std::recursive_mutex& video_lock();
// Vulkan on the game's window, the first time; false when it does not work on this PC.
// cache_file: the file of the pipelines compiled in earlier runs (vkp_set_pipeline_cache_file),
// the first time
bool video_start(const char* cache_file = nullptr);
// Start-up, after video_start: the pipelines earlier runs made are made (vkp_prepare). With
// wait, the window shows the game's logo (mark: 0xAARRGGBB, w x h) on a dark ground meanwhile,
// as NicoEngine's start-up, with a spinner under it, and "Compiling shaders" with a bar while
// they take long (no driver's cache: a new driver). It stays until video_wait_over
void video_prepare(bool wait, const uint32_t* mark, int mark_w, int mark_h);
// The program's own first picture is out: the logo's wait (its spinner) ends
void video_wait_over();

}  // namespace spb
