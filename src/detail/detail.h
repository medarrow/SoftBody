// Mesh detail module: smooth (Loop) subdivision of model meshes, for whole models or near chosen bones, from
// [detail:*] rules. It works on a model type's skin profile (see docs/mesh-research.md): a denser copy is built,
// swapped in (header vertex array, CM2Shared+0x138, the submesh copy at +0x158) and the type's buffers are freed so
// the next draw rebuilds them. Everything runs on the main thread, from the Lua tick. Kept self-contained so it can
// move to its own DLL later (T52).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace px::detail {

void tick();                                 // main thread: apply, change or undo rules (one model type per call)
void restoreAll();                           // put every original mesh back (DLL unload)
std::string report(const std::string& filter);  // what is applied to the first matching type
std::string totals();                        // every applied type: count, triangles added, memory
// For the debug view: per skin vertex, 1 = made by subdivision (nullptr if the type has no mesh detail).
const std::vector<char>* newFlags(uintptr_t shared);

// Debug view (debugview.cpp): lines drawn over one unit's model after the world's opaque models.
enum View { Wire = 1, FaceNormals = 2, VertexNormals = 4, Flipped = 8, Borders = 16, Weights = 32, Hidden = 64 };
bool installHooks();                         // before MH_EnableHook(MH_ALL_HOOKS)
void setView(int mask, const std::string& unit);  // 0 = off
std::string viewReport();

}  // namespace px::detail
