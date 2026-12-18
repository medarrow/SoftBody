#pragma once

#include <string>
#include <vector>

#include "mathx.h"

namespace sb::phys {

bool installHooks();
void shutdown();

// Global lock: held while models are simulated (possibly on the client's animation threads) and while
// settings change.
void lock();
void unlock();

// Characters and creatures near the camera in the world scene, last frame (world positions, yards).
struct Pusher {
  V3 pos;
  float radius;
};
void worldPushers(std::vector<Pusher>& out);  // call under lock()
bool worldCamera(V3& out);
bool worldView(M44& out);                      // world -> view matrix of the world scene; under lock()                     // camera position of the world scene; under lock()

// A virtual character at a world position for `seconds` (testing, or addons that want to stir plants).
void fakePush(V3 pos, float radius, float seconds);

struct Stats {
  int sharedTypes;     // model types seen
  int instances;       // tracked model instances
  int jiggleModels;    // models with jiggle bones last frame
  int jiggleBones;
  int foliageModels;   // plants bent last frame
  int pushers;         // characters pushing plants
  int pathOffset;      // where the model path lives in CM2Shared (-1 unknown)
  double usPerFrame;   // simulation cost
};
Stats stats();

// Logs every bone of model types whose path contains `filter` (all types seen if empty). Returns the
// number of model types dumped.
int dump(const std::string& filter);

// Lists model type paths containing `filter` into the log; returns how many.
int listModels(const std::string& filter, std::string* firstOut);

// Kicks bone `bone` of models matching `filter` by (x, y, z) yards/s (world), to find which bone is which.
int poke(const std::string& filter, int bone, float x, float y, float z);

}  // namespace sb::phys
