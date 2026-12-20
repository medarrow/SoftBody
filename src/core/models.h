// The model pass: a hook after CM2Model::Animate (0x714260) sees every model once per scene frame, right after
// its bone matrices (bone-local -> view space) are computed and before anything reads them (attachments,
// rendering). The core keeps what every module needs (the model type's bones and path, the scene's cameras
// and characters, per-instance timing) and hands each model to the modules that registered a handler.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "mathx.h"

namespace px::models {

bool installHooks();

// Global lock: held while models are simulated (possibly on the client's animation threads) and while
// settings change.
void lock();
void unlock();

// A model type (one CM2Shared): parsed once, rebuilt when the settings change.
struct TypeInfo {
  uintptr_t hdr = 0;
  int boneCount = 0;
  long gen = 0;
  std::string path;          // normalised (lower case, '\')
  bool character = false;    // character\ or creature\ model: pushes plants
  bool foliage = false;      // path matches foliage.match and not foliage.exclude
  float height = 0, halfWidth = 0;  // bounding box, model units
  std::vector<int16_t> parent;
  std::vector<V3> pivot;
  bool logged = false;
  DWORD lastSeen = 0;        // GetTickCount() of its last Animate
};

// A copy of a live model type's identity, for main-thread work outside the model pass.
struct TypeRef {
  uintptr_t shared, hdr;
  std::string path;
  std::vector<int16_t> parent;
  DWORD lastSeen;
};
void typeList(std::vector<TypeRef>& out);  // takes lock()

// Characters and creatures near the camera in a scene (world positions, yards).
struct Pusher {
  V3 pos;
  float radius;
};

// Per-frame counters a module can bump; Stats reports the world scene's last frame.
enum Counter { JiggleModels, JiggleBones, PlantsBent, kCounters };

// One animated model, as handed to the modules. Valid during the call, under the lock.
struct Ctx {
  uintptr_t model, shared, scene;
  TypeInfo* type;
  const float* view;      // world -> view
  const float* invView;   // view -> world
  V3 cam, base;           // camera and model origin, world
  float scale;            // model scale
  float dt;               // seconds since this instance's last frame (0 = start over)
  uint32_t nowMs;         // scene time
  uint32_t frame;          // the scene's frame counter
  bool fresh;             // a new instance, or it moved to another model type or scene: drop old state
  uint8_t who;            // units::Who of this model (0 = not a unit's)
  bool restart;           // fresh, or it missed frames (gap over 0.25 s): start springs over
  const std::vector<Pusher>* pushers;  // characters last frame (excluding fakes)
  bool haveNearest;       // the character nearest the camera last frame (a guess at the player)
  V3 nearest;
  int* counters;          // this frame's Counter slots
};

struct Handler {
  const char* name;
  // Cheap check before the instance's timing is worked out: does this module want the model? May fill
  // the module's own per-type cache.
  bool (*wants)(uintptr_t shared, TypeInfo& type);
  void (*run)(Ctx& c);
  // Optional: extra text for Models() lines ("16 jiggle bones").
  std::string (*describe)(uintptr_t shared);
};
void addHandler(const Handler& h);  // before installHooks()

// Bone matrices of a model (bone-local -> view space).
float* boneMat(uintptr_t model, int i);
// D (view space) = invView * W * view, for a world-space affine W.
M44 toView(const M44& W, const float* view, const float* invView);

// The world scene (the one with the most models last frame), for the grass module and Lua.
void worldPushers(std::vector<Pusher>& out);  // characters plus fake pushers; under lock()
bool worldCamera(V3& out);                     // under lock()
bool worldView(M44& out);                      // under lock()
bool worldNearest(V3& out);                    // the character nearest the camera; under lock()

// A virtual character at a world position for `seconds` (testing, or addons that want to stir plants).
void liveModels(std::unordered_set<uintptr_t>& out);  // models animated in the last second
std::string nearestPath();  // model path of the character nearest the camera (usually the player)
void fakePush(V3 pos, float radius, float seconds);
const std::vector<Pusher>& fakes();            // live fake pushers; under lock()

// True if `s` contains `sub` ("*" matches anything).
bool contains(const std::string& s, const std::string& sub);

struct Stats {
  int sharedTypes;     // model types seen
  int instances;       // tracked model instances
  int counters[kCounters];
  int pushers;         // characters near the camera
  int pathOffset;      // where the model path lives in CM2Shared (-1 unknown)
  double usPerSec;     // simulation cost, microseconds per second of wall time
};
Stats stats();

// Logs every bone (and the bones' skin weights) of model types whose path contains `filter`. Returns the
// number of model types dumped.
int dump(const std::string& filter);

// Lists model type paths containing `filter` into the log; returns how many.
int listModels(const std::string& filter, std::string* firstOut);

// Number of model types whose path contains `filter`. Under lock().
int countTypes(const std::string& filter);
// For the bone picker: the first model type matching `filter`, its bone count, and "bone:parent:vertices" for
// every bone, comma separated (vertices = how many vertices it moves, over every geoset).
bool boneList(const std::string& filter, std::string& path, int& count, std::string& list);

// Debug (T49 mesh research): the first model type matching `filter`: its skin profile, buffers and the render
// path, as one report line (also logged).
std::string meshInfo(const std::string& filter);
// Debug: frees the model type's index/vertex buffers (CM2Shared 0x71DFF0) so the next draw rebuilds them.
bool meshRebuild(const std::string& filter);

}  // namespace px::models
