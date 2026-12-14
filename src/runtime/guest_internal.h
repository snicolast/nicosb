// Between guest.cpp and guest_modules.cpp only.
#pragma once
#include "guest.h"

namespace spb {

// Where a translated function is: rt_call to `addr` runs `fn` (null: nothing there any more)
void code_set(uint32_t addr, RecompFn fn);

}  // namespace spb
