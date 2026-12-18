#pragma once

namespace px::grass {
bool installHooks();
// Nearest grass chunk (by its instances' bounding box) to a world point: centre and distance; false if none.
bool nearestChunk(float x, float y, float z, float& cx, float& cy, float& cz, float& dist, int& count);
void stats(int& refillsPerSec, int& bentPerSec, int& chunks, int& tufts);
}  // namespace px::grass
