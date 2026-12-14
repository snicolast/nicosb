// DirectX's objects (COM), as DirectDraw, Direct3D and DirectSound have them here
// (winapi_ddraw.cpp): guest memory with a pointer to a table of thunks, its count,
// and the number of ours it is of.
#pragma once
#include <vector>

#include "winapi.h"

namespace spb {

struct Method {
    const char* name;
    int nargs;                  // `this` included
    ApiFn fn;                   // null: not implemented, the run stops and names it
};
// A new object of an interface, counted once; its table is made the first time
uint32_t new_object(const char* interface_name, const std::vector<Method>& methods, uint32_t* table, uint32_t number = 0);
void com_AddRef(Ctx* c);
void com_Release(Ctx* c);
void com_ok(Ctx* c);            // a method with nothing to do here

}  // namespace spb
