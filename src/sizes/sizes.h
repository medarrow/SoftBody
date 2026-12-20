// Sizes module: [scale:*] rules make bones of matching models bigger or smaller, by scaling their bone
// matrices about the bone's pivot (and, with children=1, its descendants' too). Runs before the soft body
// module, which reads sizeOf() so a bigger part swings proportionally further.
#pragma once

#include <cstdint>

namespace px::sizes {

void registerModule();                       // before softbody::registerModule()
float sizeOf(uintptr_t shared, int bone);     // average factor applied to `bone` (1 = normal); under lock()

}  // namespace px::sizes
