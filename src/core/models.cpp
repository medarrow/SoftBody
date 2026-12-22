// The model pass (see models.h): CM2Model::Animate post-hook, model type cache, scene bookkeeping, per-instance
// timing, and the dispatch to the modules' handlers.

#include "models.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "MinHook.h"
#include "common.h"
#include "config.h"
#include "units.h"

namespace px::models {

namespace {

CRITICAL_SECTION g_cs;
bool g_csInit = false;

struct Inst {
  uintptr_t shared = 0, scene = 0;
  uint32_t lastMs = 0;
  DWORD lastSeen = 0;
};

struct SceneData {
  uintptr_t scene = 0;
  uint32_t frame = 0;
  std::vector<Pusher> cur, prev;  // characters (world) this frame / last frame
  int cModels = 0, pModels = 0;   // models animated this / last frame (the world scene has the most)
  int cCount[kCounters] = {}, pCount[kCounters] = {};
  V3 cam{};
  float bestCamDist = 1e9f;   // nearest character this frame (player guess)
  V3 nearestCur{}, nearestPrev{};
  uintptr_t nearestSharedCur = 0, nearestSharedPrev = 0;  // its model type
  bool haveNearestPrev = false;
};

struct Fake {
  Pusher p;
  DWORD until;
};

std::unordered_map<uintptr_t, TypeInfo> g_types;
uintptr_t g_lastScene = 0;  // a scene seen recently (for meshInfo's render path flag)
std::unordered_map<uintptr_t, Inst> g_inst;
std::unordered_map<uintptr_t, DWORD> g_seen;  // every animated model -> last tick (for units::findModelOffset)
bool g_trackSeen = false;
std::unordered_map<uintptr_t, SceneData> g_scenes;
std::vector<Fake> g_fakes;
std::vector<Pusher> g_fakeList;
std::vector<Handler> g_handlers;
int g_pathOff = -1;   // CM2Shared offset of the model path

LONGLONG s_ticks = 0;
DWORD s_lastPrune = 0;

typedef void(__fastcall* AnimateFn)(void* self, void* edx, void* parent, void* scale, void* pos, float uni);
AnimateFn oAnimate = nullptr;

// ------------------------------------------------------------------ model type
std::string modelPath(uintptr_t shared, uintptr_t hdr) {
  // CM2Shared+0x20: the file name, char[0x104] (copied in by the M2 cache at 0x706C65)
  const char* s = reinterpret_cast<const char*>(shared + m2::SharedPath);
  size_t n = strnlen(s, 0x104);
  bool ok = n >= 3 && n < 0x104;
  for (size_t i = 0; ok && i < n; ++i) ok = (unsigned char)s[i] >= 0x20 && (unsigned char)s[i] < 0x7F;
  if (ok) {
    g_pathOff = m2::SharedPath;
    return cfg::normPath(std::string(s, n));
  }
  // fall back on the internal name in the header
  uint32_t nn = rd<uint32_t>(hdr + m2::HdrNameCount);
  uintptr_t p = rd<uintptr_t>(hdr + m2::HdrName);
  if (nn > 0 && nn < 128 && validPtr(p)) return cfg::normPath(std::string(reinterpret_cast<const char*>(p), strnlen((const char*)p, nn)));
  return std::string();
}

// Fills `t` for a model type. Under the lock.
void buildType(TypeInfo& t, uintptr_t shared, uintptr_t hdr) {
  t.hdr = 0;  // set at the end, so a fault part way leaves it to be rebuilt
  t.boneCount = (int)rd<uint32_t>(hdr + m2::HdrBoneCount);
  if (t.boneCount < 0 || t.boneCount > 4096) t.boneCount = 0;
  uintptr_t bones = rd<uintptr_t>(hdr + m2::HdrBones);
  if (!validPtr(bones)) t.boneCount = 0;
  t.parent.resize(t.boneCount);
  t.pivot.resize(t.boneCount);
  for (int i = 0; i < t.boneCount; ++i) {
    uintptr_t b = bones + (uintptr_t)i * m2::BoneSize;
    t.parent[i] = rd<int16_t>(b + m2::BoneParent);
    t.pivot[i] = rd<V3>(b + m2::BonePivot);
  }
  if (t.path.empty()) t.path = modelPath(shared, hdr);
  t.character = t.path.rfind("character\\", 0) == 0 || t.path.rfind("creature\\", 0) == 0;
  V3 bmin = rd<V3>(hdr + 0xB4), bmax = rd<V3>(hdr + 0xC0);
  t.height = std::max(0.0f, bmax.z - bmin.z);
  t.halfWidth = std::max(0.0f, std::max(bmax.x - bmin.x, bmax.y - bmin.y) * 0.5f);
  if (!(t.height < 1000)) t.height = 0;
  if (!(t.halfWidth < 1000)) t.halfWidth = 0;
  t.foliage = false;
  if (!t.character && !t.path.empty()) {
    for (const auto& m : cfg::v.folMatch)
      if (t.path.find(m) != std::string::npos) t.foliage = true;
    for (const auto& x : cfg::v.folExclude)
      if (t.foliage && t.path.find(x) != std::string::npos) t.foliage = false;
  }
  t.gen = cfg::generation;
  t.hdr = t.boneCount > 0 ? hdr : 0;  // not parsed (yet): try again next frame
  if (cfg::v.debugLog && !t.logged) {
    t.logged = true;
    PX_LOG("model %s: %d bones%s, height %.2f", t.path.c_str(), t.boneCount,
           t.foliage ? ", foliage" : (t.character ? ", character" : ""), t.height);
  }
}

// The work for one animated model. Under the lock; may fault on a bad pointer (caught by the caller).
void process(uintptr_t model) {
  if (!cfg::v.enabled) return;
  uintptr_t shared = rd<uintptr_t>(model + m2::ModelShared);
  uintptr_t scene = rd<uintptr_t>(model + m2::ModelScene);
  if (!validPtr(shared) || !validPtr(scene) || !validPtr(rd<uintptr_t>(model + m2::ModelBones))) return;
  uintptr_t hdr = rd<uintptr_t>(shared + m2::SharedHeader);
  if (!validPtr(hdr)) return;

  TypeInfo& t = g_types[shared];
  if (t.hdr != hdr || t.gen != cfg::generation) {
    if (t.hdr != hdr) t = TypeInfo();
    buildType(t, shared, hdr);
  }
  if (t.boneCount == 0) return;
  t.lastSeen = GetTickCount();

  g_lastScene = scene;
  const float* view = reinterpret_cast<const float*>(scene + m2::SceneView);
  const float* invView = reinterpret_cast<const float*>(scene + m2::SceneInvView);
  const float* mv = reinterpret_cast<const float*>(model + m2::ModelViewMatrix);
  V3 cam{invView[12], invView[13], invView[14]};
  V3 base = xformP(V3{mv[12], mv[13], mv[14]}, invView);
  float scale = len(V3{mv[0], mv[1], mv[2]});
  if (!(scale > 1e-4f && scale < 1e4f)) scale = 1;

  // scene frame bookkeeping (character list for the plants)
  uint32_t frame = rd<uint32_t>(scene + m2::SceneFrame);
  SceneData& sd = g_scenes[scene];
  if (sd.frame != frame) {
    sd.prev.swap(sd.cur);
    sd.cur.clear();
    sd.haveNearestPrev = sd.bestCamDist < 1e8f;
    sd.nearestPrev = sd.nearestCur;
    sd.nearestSharedPrev = sd.nearestSharedCur;
    sd.bestCamDist = 1e9f;
    sd.frame = frame;
    sd.scene = scene;
    sd.cam = cam;
    sd.pModels = sd.cModels;
    sd.cModels = 0;
    memcpy(sd.pCount, sd.cCount, sizeof sd.cCount);
    memset(sd.cCount, 0, sizeof sd.cCount);
  }
  ++sd.cModels;
  if (g_trackSeen) g_seen[model] = GetTickCount();
  float camDist = len(base - cam);
  if (camDist > (float)cfg::v.distance) return;
  if (t.character) {
    float r = t.halfWidth * scale * 0.5f;
    sd.cur.push_back(Pusher{base, r < 0.25f ? 0.25f : (r > 2.0f ? 2.0f : r)});
    if (camDist < sd.bestCamDist) sd.bestCamDist = camDist, sd.nearestCur = base, sd.nearestSharedCur = shared;
  }

  bool want[16] = {};
  bool any = false;
  for (size_t i = 0; i < g_handlers.size() && i < 16; ++i) any |= want[i] = g_handlers[i].wants(shared, t);
  if (!any) return;

  Inst& in = g_inst[model];
  uint32_t nowMs = rd<uint32_t>(scene + m2::SceneTimeMs);
  bool fresh = in.shared != shared || in.scene != scene;
  float dt = (float)(int32_t)(nowMs - in.lastMs) * 0.001f * (float)cfg::v.timeScale;
  bool restart = fresh || dt > 0.25f || dt < 0;
  if (restart) dt = 0;
  in.shared = shared, in.scene = scene;
  in.lastMs = nowMs;
  in.lastSeen = GetTickCount();

  Ctx c{model, shared, scene, &t, view, invView, cam, base, scale, dt, nowMs, frame, fresh, units::whoOf(model), restart, &sd.prev, sd.haveNearestPrev,
        sd.nearestPrev, sd.cCount};
  for (size_t i = 0; i < g_handlers.size() && i < 16; ++i)
    if (want[i]) g_handlers[i].run(c);
}

int filterSafe(uintptr_t model) {
  __try {
    process(model);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 1;
  }
}

void prune() {
  DWORD now = GetTickCount();
  if (now - s_lastPrune < 2000) return;
  s_lastPrune = now;
  for (auto it = g_inst.begin(); it != g_inst.end();)
    if (now - it->second.lastSeen > 5000)
      it = g_inst.erase(it);
    else
      ++it;
  if (g_scenes.size() > 64) g_scenes.clear();
  if (g_types.size() > 20000) g_types.clear();
  if (!g_fakes.empty()) {
    for (size_t i = 0; i < g_fakes.size();)
      if ((int)(now - g_fakes[i].until) > 0)
        g_fakes.erase(g_fakes.begin() + i);
      else
        ++i;
  }
  g_fakeList.clear();
  for (const Fake& f : g_fakes) g_fakeList.push_back(f.p);
}

int g_faults = 0;

void __fastcall hkAnimate(void* self, void* edx, void* parent, void* scale, void* pos, float uni) {
  uintptr_t m = reinterpret_cast<uintptr_t>(self);
  uint32_t before = 0;
  bool ok = validPtr(m);
  if (ok) before = rd<uint32_t>(m + m2::ModelFrame);
  oAnimate(self, edx, parent, scale, pos, uni);
  if (!ok || !cfg::v.enabled) return;
  if (rd<uint32_t>(m + m2::ModelLoaded) == 0 || rd<uint32_t>(m + m2::ModelFrame) == before) return;
  LARGE_INTEGER a, b;
  QueryPerformanceCounter(&a);
  EnterCriticalSection(&g_cs);
  if (filterSafe(m) && g_faults++ < 20) PX_LOG_ALWAYS("fault while simulating model %p", self);
  prune();
  QueryPerformanceCounter(&b);
  s_ticks += b.QuadPart - a.QuadPart;
  LeaveCriticalSection(&g_cs);
}

// The scene with the most models last frame: the 3D world (UI model frames have their own small scenes).
const SceneData* worldScene() {
  const SceneData* best = nullptr;
  for (auto& kv : g_scenes)
    if (!best || kv.second.pModels > best->pModels) best = &kv.second;
  return best;
}

}  // namespace

bool contains(const std::string& s, const std::string& sub) { return sub == "*" || s.find(sub) != std::string::npos; }

float* boneMat(uintptr_t model, int i) { return reinterpret_cast<float*>(rd<uintptr_t>(model + m2::ModelBones) + (uintptr_t)i * 64); }

M44 toView(const M44& W, const float* view, const float* invView) {
  M44 iv, v;
  memcpy(iv.m, invView, 64);
  memcpy(v.m, view, 64);
  return mul(mul(iv, W), v);
}

void addHandler(const Handler& h) { g_handlers.push_back(h); }

void worldPushers(std::vector<Pusher>& out) {
  out.clear();
  if (const SceneData* w = worldScene()) {
    if (cfg::v.folPlayerOnly) {
      if (w->haveNearestPrev) out.push_back(Pusher{w->nearestPrev, 0.4f});
    } else {
      out = w->prev;
    }
  }
  out.insert(out.end(), g_fakeList.begin(), g_fakeList.end());
}

bool worldCamera(V3& out) {
  const SceneData* w = worldScene();
  if (!w) return false;
  out = w->cam;
  return true;
}

bool worldView(M44& out) {
  const SceneData* w = worldScene();
  if (!w || !w->scene) return false;
  memcpy(out.m, reinterpret_cast<const float*>(w->scene + m2::SceneView), 64);
  return true;
}

bool worldNearest(V3& out) {
  const SceneData* w = worldScene();
  if (!w || !w->haveNearestPrev) return false;
  out = w->nearestPrev;
  return true;
}

void liveModels(std::unordered_set<uintptr_t>& out) {
  lock();
  if (!g_trackSeen) {  // first call: start recording, ask again in a moment
    g_trackSeen = true;
    unlock();
    Sleep(0);
    return;
  }
  DWORD now = GetTickCount();
  for (auto& kv : g_seen)
    if (now - kv.second < 1000) out.insert(kv.first);
  if (g_seen.size() > 5000) g_seen.clear();
  unlock();
}

std::string nearestPath() {
  lock();
  std::string out;
  if (const SceneData* w = worldScene()) {
    auto it = g_types.find(w->nearestSharedPrev);
    if (w->haveNearestPrev && it != g_types.end()) out = it->second.path;
  }
  unlock();
  return out;
}

void fakePush(V3 pos, float radius, float seconds) {
  lock();
  g_fakes.push_back(Fake{Pusher{pos, radius}, GetTickCount() + (DWORD)(seconds * 1000)});
  g_fakeList.push_back(Pusher{pos, radius});
  unlock();
}

const std::vector<Pusher>& fakes() { return g_fakeList; }

void lock() { EnterCriticalSection(&g_cs); }
void unlock() { LeaveCriticalSection(&g_cs); }

bool installHooks() {
  if (!g_csInit) InitializeCriticalSectionAndSpinCount(&g_cs, 4000), g_csInit = true;
  bool ok = MH_CreateHook(reinterpret_cast<void*>(addr::M2ModelAnimate), reinterpret_cast<void*>(&hkAnimate),
                          reinterpret_cast<void**>(&oAnimate)) == MH_OK;
  (ok ? logf : logAlways)("models: CM2Model::Animate hook %s, %d modules", ok ? "created" : "FAILED", (int)g_handlers.size());
  return ok;
}

Stats stats() {
  Stats s{};
  lock();
  s.sharedTypes = (int)g_types.size();
  s.instances = (int)g_inst.size();
  if (const SceneData* w = worldScene()) {
    memcpy(s.counters, w->pCount, sizeof s.counters);
    s.pushers = (int)w->prev.size();
  }
  s.pathOffset = g_pathOff;
  static LONGLONG lastTicks = 0;
  static DWORD lastTime = 0;
  static double lastUs = 0;
  DWORD now = GetTickCount();
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  if (lastTime && now - lastTime > 0) lastUs = (double)(s_ticks - lastTicks) * 1e6 / f.QuadPart / ((now - lastTime) / 1000.0);
  lastTicks = s_ticks;
  lastTime = now;
  s.usPerSec = lastUs;
  unlock();
  return s;
}

// ------------------------------------------------------------------ dumps
namespace {

void dumpHeader(uintptr_t hdr) {
  __try {
    PX_LOG_ALWAYS("  header %p:", (void*)hdr);
    for (int o = 0; o < 0x60; o += 16)
      PX_LOG_ALWAYS("  +%02X: %08X %08X %08X %08X", o, rd<uint32_t>(hdr + o), rd<uint32_t>(hdr + o + 4), rd<uint32_t>(hdr + o + 8),
             rd<uint32_t>(hdr + o + 12));
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    PX_LOG_ALWAYS("  (fault reading header %p)", (void*)hdr);
  }
}

int dumpBonesInner(const TypeInfo& t) {
  uintptr_t hdr = t.hdr;
  uintptr_t bones = rd<uintptr_t>(hdr + m2::HdrBones);
  uint32_t nKey = rd<uint32_t>(hdr + m2::HdrKeyBoneCount);
  uintptr_t keys = rd<uintptr_t>(hdr + m2::HdrKeyBones);
  for (int i = 0; i < t.boneCount; ++i) {
    uintptr_t b = bones + (uintptr_t)i * m2::BoneSize;
    int keyAt = -1;
    for (uint32_t k = 0; k < nKey && k < 256; ++k)
      if (rd<int16_t>(keys + k * 2) == i) keyAt = (int)k;
    V3 pv = rd<V3>(b + m2::BonePivot);
    PX_LOG_ALWAYS("  bone %3d parent %3d keyId %3d key %3d flags %08X pivot %7.3f %7.3f %7.3f", i, rd<int16_t>(b + m2::BoneParent),
           rd<int32_t>(b + m2::BoneKeyId), keyAt, rd<uint32_t>(b + m2::BoneFlags), pv.x, pv.y, pv.z);
  }
  // Skin weights: which bones actually move vertices, how many and where (all geosets, i.e. every hairstyle).
  uint32_t nv = rd<uint32_t>(hdr + m2::HdrVertexCount);
  uintptr_t verts = rd<uintptr_t>(hdr + m2::HdrVertices);
  if (nv && nv < 200000 && validPtr(verts)) {
    struct Acc {
      int n = 0;
      V3 sum{0, 0, 0}, lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    };
    std::vector<Acc> acc(t.boneCount);
    for (uint32_t v = 0; v < nv; ++v) {
      uintptr_t vp = verts + (uintptr_t)v * m2::VertexSize;
      V3 pos = rd<V3>(vp);
      for (int k = 0; k < 4; ++k) {
        uint8_t w = rd<uint8_t>(vp + m2::VertexWeights + k), bi = rd<uint8_t>(vp + m2::VertexBones + k);
        if (!w || bi >= t.boneCount) continue;
        Acc& A = acc[bi];
        ++A.n;
        A.sum = A.sum + pos;
        A.lo = V3{std::min(A.lo.x, pos.x), std::min(A.lo.y, pos.y), std::min(A.lo.z, pos.z)};
        A.hi = V3{std::max(A.hi.x, pos.x), std::max(A.hi.y, pos.y), std::max(A.hi.z, pos.z)};
      }
    }
    PX_LOG_ALWAYS("  %u vertices; weighted bones:", nv);
    for (int i = 0; i < t.boneCount; ++i) {
      const Acc& A = acc[i];
      if (!A.n) continue;
      PX_LOG_ALWAYS("  skin %3d verts %5d center %7.3f %7.3f %7.3f  x %6.3f..%6.3f y %6.3f..%6.3f z %6.3f..%6.3f", i, A.n,
             A.sum.x / A.n, A.sum.y / A.n, A.sum.z / A.n, A.lo.x, A.hi.x, A.lo.y, A.hi.y, A.lo.z, A.hi.z);
    }
  }
  return 0;
}

int dumpBones(const TypeInfo& t) {
  __try {
    return dumpBonesInner(t);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 1;
  }
}

}  // namespace

int dump(const std::string& filter) {
  std::string f = cfg::normPath(filter);
  int n = 0;
  lock();
  for (auto& kv : g_types) {
    const TypeInfo& t = kv.second;
    if (!f.empty() && t.path.find(f) == std::string::npos) continue;
    ++n;
    PX_LOG_ALWAYS("dump %s (CM2Shared %p): %d bones, bbox height %.3f, half width %.3f", t.path.c_str(), (void*)kv.first,
           t.boneCount, t.height, t.halfWidth);
    dumpHeader(rd<uintptr_t>(kv.first + m2::SharedHeader));
    if (dumpBones(t)) PX_LOG_ALWAYS("  (fault reading bones)");
  }
  unlock();
  return n;
}

int listModels(const std::string& filter, std::string* firstOut) {
  std::string f = cfg::normPath(filter);
  int n = 0;
  lock();
  for (auto& kv : g_types) {
    const TypeInfo& t = kv.second;
    if (!f.empty() && t.path.find(f) == std::string::npos) continue;
    if (n == 0 && firstOut) *firstOut = t.path;
    ++n;
    std::string extra;
    for (const Handler& h : g_handlers)
      if (h.describe) {
        std::string d = h.describe(kv.first);
        if (!d.empty()) extra += ", " + d;
      }
    PX_LOG_ALWAYS("model %s: %d bones%s%s%s", t.path.c_str(), t.boneCount, t.foliage ? ", foliage" : "",
           t.character ? ", character" : "", extra.c_str());
  }
  unlock();
  return n;
}

namespace {
// Vertex counts per bone (0 for bones that move no vertex). False on a bad pointer.
bool vertexCountsInner(uintptr_t hdr, int boneCount, int* out) {
  uint32_t nv = rd<uint32_t>(hdr + m2::HdrVertexCount);
  uintptr_t verts = rd<uintptr_t>(hdr + m2::HdrVertices);
  if (!nv || nv >= 200000 || !validPtr(verts)) return false;
  for (uint32_t v = 0; v < nv; ++v) {
    uintptr_t vp = verts + (uintptr_t)v * m2::VertexSize;
    for (int k = 0; k < 4; ++k) {
      uint8_t w = rd<uint8_t>(vp + m2::VertexWeights + k), bi = rd<uint8_t>(vp + m2::VertexBones + k);
      if (w && bi < boneCount) ++out[bi];
    }
  }
  return true;
}
bool vertexCounts(uintptr_t hdr, int boneCount, int* out) {
  __try {
    return vertexCountsInner(hdr, boneCount, out);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
}  // namespace

namespace {

int meshInner(uintptr_t shared, uintptr_t hdr, char* out, size_t n) {
  uintptr_t skin = rd<uintptr_t>(shared + 0x138);
  if (!validPtr(skin)) return snprintf(out, n, "no skin profile");
  uint32_t nIdx = rd<uint32_t>(skin + 0), nTri = rd<uint32_t>(skin + 8), nProp = rd<uint32_t>(skin + 0x10);
  uint32_t nSub = rd<uint32_t>(skin + 0x18), nTex = rd<uint32_t>(skin + 0x20), lod = rd<uint32_t>(skin + 0x28);
  int k = snprintf(out, n,
                   "hdrVerts %u | skin %p: vertexList %u, triIndices %u, props %u, submeshes %u, texUnits %u, lod %u | "
                   "IB %p/%p VB %p/%p flag150 %u sub158 %p copies15C %u | scene32F0 %u",
                   rd<uint32_t>(hdr + m2::HdrVertexCount), (void*)skin, nIdx, nTri, nProp, nSub, nTex, lod,
                   (void*)rd<uintptr_t>(shared + 0x140), (void*)rd<uintptr_t>(shared + 0x144),
                   (void*)rd<uintptr_t>(shared + 0x148), (void*)rd<uintptr_t>(shared + 0x14C), rd<uint32_t>(shared + 0x150),
                   (void*)rd<uintptr_t>(shared + 0x158), rd<uint32_t>(shared + 0x15C),
                   g_lastScene ? rd<uint32_t>(g_lastScene + 0x32F0) : 0xFFFFFFFFu);
  uintptr_t subs = rd<uintptr_t>(skin + 0x1C), copy = rd<uintptr_t>(shared + 0x158);
  for (uint32_t i = 0; i < nSub && i < 6 && k < (int)n - 120; ++i) {
    uintptr_t s = subs + i * 0x20;
    k += snprintf(out + k, n - k, " | sub%u id %u v %u+%u t %u+%u bones %u+%u infl %u", i, rd<uint16_t>(s), rd<uint16_t>(s + 4),
                  rd<uint16_t>(s + 6), rd<uint16_t>(s + 8), rd<uint16_t>(s + 0xA), rd<uint16_t>(s + 0xE), rd<uint16_t>(s + 0xC),
                  rd<uint16_t>(s + 0x10));
    if (validPtr(copy)) k += snprintf(out + k, n - k, " (copy t %u)", rd<uint16_t>(copy + i * 0x20 + 8));
  }
  return k;
}

int meshSafe(uintptr_t shared, uintptr_t hdr, char* out, size_t n) {
  __try {
    return meshInner(shared, hdr, out, n);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return snprintf(out, n, "fault reading the mesh");
  }
}
}  // namespace

void typeList(std::vector<TypeRef>& out) {
  lock();
  out.clear();
  for (auto& kv : g_types)
    if (kv.second.hdr && kv.second.boneCount > 0)
      out.push_back(TypeRef{kv.first, kv.second.hdr, kv.second.path, kv.second.parent, kv.second.lastSeen});
  unlock();
}

std::string meshInfo(const std::string& filter) {
  std::string f = cfg::normPath(filter);
  char buf[2048] = {0};
  std::string path;
  lock();
  for (auto& kv : g_types)
    if (kv.second.hdr && (f.empty() || kv.second.path.find(f) != std::string::npos)) {
      path = kv.second.path;
      meshSafe(kv.first, kv.second.hdr, buf, sizeof buf);
      break;
    }
  unlock();
  if (path.empty()) return "no model type matches";
  std::string r = path + ": " + buf;
  PX_LOG_ALWAYS("mesh: %s", r.c_str());
  return r;
}

bool meshRebuild(const std::string& filter) {
  typedef void(__fastcall * FreeBuffersFn)(uintptr_t shared, void* edx);
  const auto pFree = reinterpret_cast<FreeBuffersFn>(0x71DFF0);  // thiscall CM2Shared::FreeBuffers
  std::string f = cfg::normPath(filter);
  uintptr_t shared = 0;
  lock();
  for (auto& kv : g_types)
    if (kv.second.hdr && (f.empty() || kv.second.path.find(f) != std::string::npos)) {
      shared = kv.first;
      break;
    }
  unlock();
  if (!shared) return false;
  pFree(shared, nullptr);
  PX_LOG_ALWAYS("mesh: freed the buffers of %p", (void*)shared);
  return true;
}

bool boneList(const std::string& filter, std::string& path, int& count, std::string& list) {
  std::string f = cfg::normPath(filter);
  lock();
  const TypeInfo* t = nullptr;
  for (auto& kv : g_types)
    if (kv.second.hdr && (f.empty() || kv.second.path.find(f) != std::string::npos)) {
      t = &kv.second;
      break;
    }
  bool ok = t != nullptr;
  if (ok) {
    path = t->path;
    count = t->boneCount;
    std::vector<int> verts(t->boneCount, 0);
    vertexCounts(t->hdr, t->boneCount, verts.data());
    list.clear();
    char b[48];
    for (int i = 0; i < t->boneCount; ++i) {
      snprintf(b, sizeof b, "%s%d:%d:%d", i ? "," : "", i, (int)t->parent[i], verts[i]);
      list += b;
    }
  }
  unlock();
  return ok;
}

int countTypes(const std::string& filter) {
  int n = 0;
  for (auto& kv : g_types)
    if (contains(kv.second.path, filter)) ++n;
  return n;
}

}  // namespace px::models
