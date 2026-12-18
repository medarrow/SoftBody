// Soft body module: jiggle rules on character and creature bones. Spring bones (chests) lag and bounce;
// chain bones (hair, ears, tails, skirt flaps) swing behind their parent.
#pragma once

#include <string>

namespace px::softbody {

void registerModule();  // adds the model handler; before models::installHooks()

// Kicks bone `bone` of models matching `filter` by (x, y, z) yards/s (world), to find which bone is which.
// Returns the number of model types that match.
int poke(const std::string& filter, int bone, float x, float y, float z);

}  // namespace px::softbody
