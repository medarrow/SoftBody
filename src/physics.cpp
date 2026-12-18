// The simulation. A hook after CM2Model::Animate (0x714260) sees every model once per scene frame, right after
// its bone matrices (bone-local -> view space) are computed and before anything reads them (attachments,
// rendering). For the bones picked by jiggle rules it runs a damped spring in world space and adds the
// result to the bone matrix (and its descendants'). Plants get a shear on all their bones: they lean away
// from nearby characters and spring back.

#include "physics.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "MinHook.h"
#include "common.h"
#include "config.h"
#include "mathx.h"

namespace sb::phys {

namespace {

CRITICAL_SECTION g_cs;
bool g_csInit = false;

struct Entry {
  int bone;
  int rule;                 // index into cfg::v.rules, -1 = a poke (default spring)
  std::vector<int> affected;  // the bone and (if the rule says so) its descendants
};

struct SharedInfo {
  uintptr_t hdr = 0;
  int boneCount = 0;
  long gen = 0;
  std::string path;         // normalised (lower case, '\')
  bool character = false;   // character\ or creature\ model: pushes plants
  bool foliage = false;
  float height = 0, halfWidth = 0;  // bounding box, model units
  std::vector<int16_t> parent;
  std::vector<V3> pivot;
  std::vector<Entry> entries;
  bool logged = false;
};

struct Particle {
  V3 x{}, v{}, prevT{};
  bool init = false;
};

struct Inst {
  uintptr_t shared = 0, scene = 0;
  uint32_t lastMs = 0;
  DWORD lastSeen = 0;
  long gen = 0;
  std::vector<Particle> p;   // one per SharedInfo::entries
  float bx = 0, by = 0, bvx = 0, bvy = 0;  // plant lean (slope) and its speed
  bool folInit = false;
};

struct SceneData {
  uintptr_t scene = 0;
  uint32_t frame = 0;
  std::vector<Pusher> cur, prev;  // characters (world) this frame / last frame
  int cModels = 0, pModels = 0;   // models animated this / last frame (the world scene has the most)
  int cJig = 0, cJigB = 0, cFol = 0, pJig = 0, pJigB = 0, pFol = 0;
  V3 cam{};
  float bestCamDist = 1e9f;   // nearest character this frame (player guess)
  V3 nearestCur{}, nearestPrev{};
  bool haveNearestPrev = false;
};

struct Poke {
  std::string filter;
  int bone;
  V3 vel;
  DWORD until;
  std::vector<uintptr_t> done;  // models already kicked
};

std::unordered_map<uintptr_t, SharedInfo> g_shared;
std::unordered_map<uintptr_t, Inst> g_inst;
std::unordered_map<uintptr_t, SceneData> g_scenes;
std::vector<Poke> g_pokes;
struct Fake {
  Pusher p;
  DWORD until;
};
std::vector<Fake> g_fakes;
int g_pathOff = -1;   // CM2Shared offset of the model path

LONGLONG s_ticks = 0, s_ticksLast = 0;
DWORD s_lastPrune = 0;

typedef void(__fastcall* AnimateFn)(void* self, void* edx, void* parent, void* scale, void* pos, float uni);
AnimateFn oAnimate = nullptr;

// ------------------------------------------------------------------ model path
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

bool contains(const std::string& s, const std::string& sub) { return sub == "*" || s.find(sub) != std::string::npos; }

void addEntry(SharedInfo& si, int bone, int rule, bool children) {
  if (bone < 0 || bone >= si.boneCount) return;
  for (const Entry& e : si.entries)
    if (e.bone == bone) return;  // first rule wins
  Entry e;
  e.bone = bone;
  e.rule = rule;
  e.affected.push_back(bone);
  if (children)
    for (int i = 0; i < si.boneCount; ++i) {
      int p = si.parent[i], guard = 0;
      while (p >= 0 && p < si.boneCount && p != bone && guard++ < 256) p = si.parent[p];
      if (p == bone && i != bone) e.affected.push_back(i);
    }
  si.entries.push_back(e);
}

// Fills `si` for a model type (rules matched against its path). Under the lock.
void buildShared(SharedInfo& si, uintptr_t shared, uintptr_t hdr) {
  si.hdr = 0;  // set at the end, so a fault part way leaves it to be rebuilt
  si.boneCount = (int)rd<uint32_t>(hdr + m2::HdrBoneCount);
  if (si.boneCount < 0 || si.boneCount > 4096) si.boneCount = 0;
  uintptr_t bones = rd<uintptr_t>(hdr + m2::HdrBones);
  if (!validPtr(bones)) si.boneCount = 0;
  si.parent.resize(si.boneCount);
  si.pivot.resize(si.boneCount);
  for (int i = 0; i < si.boneCount; ++i) {
    uintptr_t b = bones + (uintptr_t)i * m2::BoneSize;
    si.parent[i] = rd<int16_t>(b + m2::BoneParent);
    si.pivot[i] = rd<V3>(b + m2::BonePivot);
  }
  if (si.path.empty()) si.path = modelPath(shared, hdr);
  si.character = si.path.rfind("character\\", 0) == 0 || si.path.rfind("creature\\", 0) == 0;
  V3 bmin = rd<V3>(hdr + 0xB4), bmax = rd<V3>(hdr + 0xC0);
  si.height = std::max(0.0f, bmax.z - bmin.z);
  si.halfWidth = std::max(0.0f, std::max(bmax.x - bmin.x, bmax.y - bmin.y) * 0.5f);
  if (!(si.height < 1000)) si.height = 0;
  if (!(si.halfWidth < 1000)) si.halfWidth = 0;
  si.foliage = false;
  if (!si.character && !si.path.empty()) {
    for (const auto& m : cfg::v.folMatch)
      if (si.path.find(m) != std::string::npos) si.foliage = true;
    for (const auto& x : cfg::v.folExclude)
      if (si.foliage && si.path.find(x) != std::string::npos) si.foliage = false;
  }
  si.entries.clear();
  uint32_t nKey = rd<uint32_t>(hdr + m2::HdrKeyBoneCount);
  uintptr_t keys = rd<uintptr_t>(hdr + m2::HdrKeyBones);
  for (int r = 0; r < (int)cfg::v.rules.size(); ++r) {
    const cfg::Rule& rule = cfg::v.rules[r];
    if (!rule.enabled) continue;
    bool match = false;
    for (const auto& m : rule.models)
      if (contains(si.path, m)) match = true;
    if (!match) continue;
    for (int b : rule.bones) addEntry(si, b, r, rule.children);
    for (int k : rule.keyBones)
      if (k >= 0 && (uint32_t)k < nKey && nKey < 256 && validPtr(keys)) addEntry(si, rd<int16_t>(keys + k * 2), r, rule.children);
  }
  // parents before children, so chains see their parents' swing
  std::sort(si.entries.begin(), si.entries.end(), [](const Entry& a, const Entry& b) { return a.bone < b.bone; });
  si.gen = cfg::generation;
  si.hdr = si.boneCount > 0 ? hdr : 0;  // not parsed (yet): try again next frame
  if (cfg::v.debugLog && !si.logged) {
    si.logged = true;
    SB_LOG("model %s: %d bones, %d jiggle bones%s, height %.2f", si.path.c_str(), si.boneCount, (int)si.entries.size(),
           si.foliage ? ", foliage" : (si.character ? ", character" : ""), si.height);
  }
}

// ------------------------------------------------------------------ simulation helpers
const float* boneMat(uintptr_t model, int i) { return reinterpret_cast<float*>(rd<uintptr_t>(model + m2::ModelBones) + (uintptr_t)i * 64); }
float* boneMatW(uintptr_t model, int i) { return reinterpret_cast<float*>(rd<uintptr_t>(model + m2::ModelBones) + (uintptr_t)i * 64); }

// Damped spring toward a moving target; T goes linearly from p.prevT to T over the step.
void springStep(Particle& p, V3 T, float dt, float hz, float zeta, V3 accel) {
  V3 vt = (T - p.prevT) * (1.0f / dt);
  float w = 6.2831853f * hz;
  int n = (int)std::ceil(dt * 240.0f);
  n = std::min(std::max(n, 1), 16);
  float h = dt / n;
  for (int s = 1; s <= n; ++s) {
    V3 Ts = p.prevT + (T - p.prevT) * ((float)s / n);
    V3 a = (Ts - p.x) * (w * w) + (vt - p.v) * (2.0f * zeta * w) + accel;
    p.v = p.v + a * h;
    p.x = p.x + p.v * h;
  }
  p.prevT = T;
}

// D (view space) = invView * W * view, for a world-space affine W.
M44 toView(const M44& W, const float* view, const float* invView) {
  M44 iv, v;
  memcpy(iv.m, invView, 64);
  memcpy(v.m, view, 64);
  return mul(mul(iv, W), v);
}

void applyToBones(uintptr_t model, const std::vector<int>& bones, const M44& D) {
  for (int b : bones) postMul(boneMatW(model, b), D);
}

void kick(Particle& p, uintptr_t model, int bone, const std::string& path) {
  for (Poke& pk : g_pokes)
    if (pk.bone == bone && contains(path, pk.filter) &&
        std::find(pk.done.begin(), pk.done.end(), model) == pk.done.end()) {
      p.v = p.v + pk.vel;
      pk.done.push_back(model);
    }
}

float pokeDefaultHz = 3.0f, pokeDefaultZeta = 0.12f, pokeDefaultMax = 0.35f;

// The work for one animated model. Under the lock; may fault on a bad pointer (caught by the caller).
void process(uintptr_t model) {
  if (!cfg::v.enabled) return;
  uintptr_t shared = rd<uintptr_t>(model + m2::ModelShared);
  uintptr_t scene = rd<uintptr_t>(model + m2::ModelScene);
  if (!validPtr(shared) || !validPtr(scene) || !validPtr(rd<uintptr_t>(model + m2::ModelBones))) return;
  uintptr_t hdr = rd<uintptr_t>(shared + m2::SharedHeader);
  if (!validPtr(hdr)) return;

  SharedInfo& si = g_shared[shared];
  if (si.hdr != hdr || si.gen != cfg::generation) {
    if (si.hdr != hdr) si = SharedInfo();
    buildShared(si, shared, hdr);
  }
  if (si.boneCount == 0) return;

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
    sd.bestCamDist = 1e9f;
    sd.frame = frame;
    sd.scene = scene;
    sd.cam = cam;
    sd.pModels = sd.cModels, sd.pJig = sd.cJig, sd.pJigB = sd.cJigB, sd.pFol = sd.cFol;
    sd.cModels = sd.cJig = sd.cJigB = sd.cFol = 0;
  }
  ++sd.cModels;
  float camDist = len(base - cam);
  if (camDist > (float)cfg::v.distance) return;
  if (si.character) {
    float r = si.halfWidth * scale * 0.5f;
    sd.cur.push_back(Pusher{base, r < 0.25f ? 0.25f : (r > 2.0f ? 2.0f : r)});
    if (camDist < sd.bestCamDist) sd.bestCamDist = camDist, sd.nearestCur = base;
  }

  // pending pokes add temporary entries
  for (const Poke& pk : g_pokes)
    if (contains(si.path, pk.filter)) addEntry(si, pk.bone, -1, true);

  bool wantJiggle = cfg::v.characters && !si.entries.empty();
  bool wantFoliage = cfg::v.foliage && si.foliage;
  if (!wantJiggle && !wantFoliage) return;

  Inst& in = g_inst[model];
  uint32_t nowMs = rd<uint32_t>(scene + m2::SceneTimeMs);
  bool reset = in.shared != shared || in.scene != scene || in.gen != si.gen || in.p.size() != si.entries.size();
  float dt = (float)(int32_t)(nowMs - in.lastMs) * 0.001f * (float)cfg::v.timeScale;
  if (reset || dt > 0.25f || dt < 0) {
    if (in.shared != shared || in.scene != scene) in.folInit = false;
    in.p.assign(si.entries.size(), Particle());
    in.shared = shared, in.scene = scene, in.gen = si.gen;
    dt = 0;
  }
  in.lastMs = nowMs;
  in.lastSeen = GetTickCount();

  // ---------------------------------------------------------------- jiggle bones
  if (wantJiggle) {
    ++sd.cJig;
    for (size_t e = 0; e < si.entries.size(); ++e) {
      const Entry& en = si.entries[e];
      Particle& p = in.p[e];
      const cfg::Rule* r = en.rule >= 0 && en.rule < (int)cfg::v.rules.size() ? &cfg::v.rules[en.rule] : nullptr;
      float hz = r ? r->stiffness : pokeDefaultHz, zeta = r ? r->damping : pokeDefaultZeta;
      float maxOff = (r ? r->maxOffset : pokeDefaultMax), strength = r ? r->strength : 1.0f;
      bool chain = r && r->mode == cfg::Mode::Chain;
      V3 grav{0, 0, r ? -r->gravity : 0.0f};
      ++sd.cJigB;

      const float* M = boneMat(model, en.bone);
      V3 P = xformP(xformP(si.pivot[en.bone], M), invView);  // bone pivot, world

      if (!chain) {
        if (!p.init) p.x = P, p.v = {0, 0, 0}, p.prevT = P, p.init = true;
        if (dt > 0) springStep(p, P, dt, hz, zeta, grav);
        kick(p, model, en.bone, si.path);
        V3 off = p.x - P;
        float lim = maxOff * scale, l = len(off);
        if (l > lim && l > 0) {
          off = off * (lim / l);
          p.x = P + off;
        }
        off = off * strength;
        V3 offV = xformD(off, view);
        M44 D = translation(offV);
        applyToBones(model, en.affected, D);
      } else {
        // tip: the first child's pivot, else extend from the parent
        V3 tipLocal{};
        bool haveTip = false;
        for (int i = en.bone + 1; i < si.boneCount; ++i)
          if (si.parent[i] == en.bone) {
            tipLocal = si.pivot[i];
            haveTip = true;
            break;
          }
        if (!haveTip) {
          int pa = si.parent[en.bone];
          V3 dir = pa >= 0 ? si.pivot[en.bone] - si.pivot[pa] : V3{0, 0, -0.3f};
          if (len(dir) < 1e-4f) dir = {0, 0, -0.3f};
          tipLocal = si.pivot[en.bone] + dir;
        }
        V3 T = xformP(xformP(tipLocal, M), invView);
        float L = len(T - P);
        if (L < 1e-4f) continue;
        if (!p.init) p.x = T, p.v = {0, 0, 0}, p.prevT = T, p.init = true;
        if (dt > 0) springStep(p, T, dt, hz, zeta, grav);
        kick(p, model, en.bone, si.path);
        // keep the length
        V3 d = norm(p.x - P);
        if (len(d) < 0.5f) d = norm(T - P);
        p.x = P + d * L;
        V3 u = norm(T - P);
        V3 axis = cross(u, d);
        float s = len(axis), c = dot(u, d);
        float ang = std::atan2(s, c);
        float lim = maxOff > 0 ? maxOff : 1.0f;
        if (ang > lim) {
          ang = lim;
          // pull the particle back to the limit so it doesn't stick out
          M44 Rl = rotation(norm(axis), lim);
          p.x = P + xformD(u, Rl.m) * L;
        }
        ang *= strength;
        if (s < 1e-6f || std::fabs(ang) < 1e-6f) continue;
        M44 W = mul(mul(translation(P * -1.0f), rotation(axis * (1.0f / s), ang)), translation(P));
        applyToBones(model, en.affected, toView(W, view, invView));
      }
    }
  }

  // ---------------------------------------------------------------- plants
  if (wantFoliage) {
    float h = si.height * scale;
    float tx = 0, ty = 0;
    // wind
    if (cfg::v.folWind > 0) {
      float t = nowMs * 0.001f * (float)cfg::v.folWindSpeed;
      float ph = base.x * 0.21f + base.y * 0.17f;
      float g = std::sin(t + ph) * 0.6f + std::sin(t * 2.3f + ph * 1.7f) * 0.4f;
      float wd = (float)(cfg::v.folWindDir * 3.14159265 / 180.0);
      // x = north, y = west; 0 deg = north, counter-clockwise like GetPlayerFacing
      tx += std::cos(wd) * g * (float)cfg::v.folWind;
      ty += std::sin(wd) * g * (float)cfg::v.folWind;
    }
    // pushes
    if (h > 0.05f && h < (float)cfg::v.folMaxHeight) {
      float R = (float)cfg::v.folRadius + si.halfWidth * scale * 0.6f;
      auto pushFrom = [&](V3 u, float pr) {
        float dx = base.x - u.x, dy = base.y - u.y, dz = base.z - u.z;
        if (std::fabs(dz) > h + 2.5f) return;
        float d = std::sqrt(dx * dx + dy * dy);
        float RR = R + pr;
        if (d >= RR) return;
        float f = 1 - d / RR;
        f = f * f * (3 - 2 * f);
        float k = (float)cfg::v.folPush * f / std::max(0.6f, std::sqrt(h));
        if (d < 1e-3f) dx = 1, dy = 0, d = 1;
        tx += dx / d * k;
        ty += dy / d * k;
      };
      if (cfg::v.folPlayerOnly) {
        if (sd.haveNearestPrev) pushFrom(sd.nearestPrev, 0.4f);
      } else {
        for (const Pusher& u : sd.prev) pushFrom(u.pos, u.radius);
        for (const Fake& f : g_fakes) pushFrom(f.p.pos, f.p.radius);
      }
    }
    float mb = (float)cfg::v.folMaxBend;
    float tl = std::sqrt(tx * tx + ty * ty);
    if (tl > mb && tl > 0) tx *= mb / tl, ty *= mb / tl;
    if (!in.folInit) in.bx = tx, in.by = ty, in.bvx = in.bvy = 0, in.folInit = true;
    if (dt > 0) {
      float w = 6.2831853f * (float)cfg::v.folStiffness, z = (float)cfg::v.folDamping;
      int n = std::min(std::max((int)std::ceil(dt * 240.0f), 1), 16);
      float hh = dt / n;
      for (int s = 0; s < n; ++s) {
        in.bvx += ((tx - in.bx) * w * w - in.bvx * 2 * z * w) * hh;
        in.bvy += ((ty - in.by) * w * w - in.bvy * 2 * z * w) * hh;
        in.bx += in.bvx * hh;
        in.by += in.bvy * hh;
      }
    }
    float bx = in.bx, by = in.by;
    float bl = std::sqrt(bx * bx + by * by);
    if (bl > mb * 1.3f && bl > 0) bx *= mb * 1.3f / bl, by *= mb * 1.3f / bl;
    if (std::fabs(bx) + std::fabs(by) > 1e-5f) {
      ++sd.cFol;
      // shear: w' = w + (w.z - base.z) * (bx, by, -k) with k keeping the length roughly
      float k = 1.0f - 1.0f / std::sqrt(1.0f + bx * bx + by * by);
      M44 W = identity();
      W.m[8] = bx, W.m[9] = by, W.m[10] = 1 - k;
      W.m[12] = -base.z * bx, W.m[13] = -base.z * by, W.m[14] = base.z * k;
      M44 D = toView(W, view, invView);
      for (int i = 0; i < si.boneCount; ++i) postMul(boneMatW(model, i), D);
    }
  }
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
  if (g_shared.size() > 20000) g_shared.clear();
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
  if (filterSafe(m) && g_faults++ < 20) SB_LOG("fault while simulating model %p", self);
  prune();
  if (!g_pokes.empty()) {
    DWORD now = GetTickCount();
    g_pokes.erase(std::remove_if(g_pokes.begin(), g_pokes.end(), [now](const Poke& p) { return (int)(now - p.until) > 0; }),
                  g_pokes.end());
  }
  QueryPerformanceCounter(&b);
  s_ticks += b.QuadPart - a.QuadPart;
  LeaveCriticalSection(&g_cs);
}

}  // namespace

namespace {
// The scene with the most models last frame: the 3D world (UI model frames have their own small scenes).
const SceneData* worldScene() {
  const SceneData* best = nullptr;
  for (auto& kv : g_scenes)
    if (!best || kv.second.pModels > best->pModels) best = &kv.second;
  return best;
}
}  // namespace

void worldPushers(std::vector<Pusher>& out) {
  out.clear();
  if (const SceneData* w = worldScene()) {
    if (cfg::v.folPlayerOnly) {
      if (w->haveNearestPrev) out.push_back(Pusher{w->nearestPrev, 0.4f});
    } else {
      out = w->prev;
    }
  }
  if (!g_fakes.empty()) {
    DWORD now = GetTickCount();
    for (size_t i = 0; i < g_fakes.size();)
      if ((int)(now - g_fakes[i].until) > 0)
        g_fakes.erase(g_fakes.begin() + i);
      else
        out.push_back(g_fakes[i++].p);
  }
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

void fakePush(V3 pos, float radius, float seconds) {
  lock();
  g_fakes.push_back(Fake{Pusher{pos, radius}, GetTickCount() + (DWORD)(seconds * 1000)});
  unlock();
}

void lock() { EnterCriticalSection(&g_cs); }
void unlock() { LeaveCriticalSection(&g_cs); }

bool installHooks() {
  if (!g_csInit) InitializeCriticalSectionAndSpinCount(&g_cs, 4000), g_csInit = true;
  bool ok = MH_CreateHook(reinterpret_cast<void*>(addr::M2ModelAnimate), reinterpret_cast<void*>(&hkAnimate),
                          reinterpret_cast<void**>(&oAnimate)) == MH_OK;
  SB_LOG("physics: CM2Model::Animate hook %s", ok ? "created" : "FAILED");
  return ok;
}

void shutdown() {}

Stats stats() {
  Stats s{};
  lock();
  s.sharedTypes = (int)g_shared.size();
  s.instances = (int)g_inst.size();
  if (const SceneData* w = worldScene()) {
    s.jiggleModels = w->pJig;
    s.jiggleBones = w->pJigB;
    s.foliageModels = w->pFol;
    s.pushers = (int)w->prev.size();
  }
  s.pathOffset = g_pathOff;
  static LONGLONG lastTicks = 0;
  static DWORD lastTime = 0;
  static double lastUs = 0;
  DWORD now = GetTickCount();
  LARGE_INTEGER f;
  QueryPerformanceFrequency(&f);
  if (lastTime && now - lastTime > 0) {
    // average microseconds per millisecond of wall time -> scaled to a 60 fps frame is not known here,
    // so report us of simulation per second / 1000 (= us per ms); the Lua side shows it per second.
    lastUs = (double)(s_ticks - lastTicks) * 1e6 / f.QuadPart / ((now - lastTime) / 1000.0);
  }
  lastTicks = s_ticks;
  lastTime = now;
  s.usPerFrame = lastUs;  // microseconds of simulation per second of wall time
  unlock();
  return s;
}

void dumpHeader(uintptr_t hdr) {
  __try {
    SB_LOG("  header %p:", (void*)hdr);
    for (int o = 0; o < 0x60; o += 16)
      SB_LOG("  +%02X: %08X %08X %08X %08X", o, rd<uint32_t>(hdr + o), rd<uint32_t>(hdr + o + 4), rd<uint32_t>(hdr + o + 8),
             rd<uint32_t>(hdr + o + 12));
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    SB_LOG("  (fault reading header %p)", (void*)hdr);
  }
}

int dumpBonesInner(SharedInfo& si);
int dumpBones(SharedInfo& si) {
  __try {
    return dumpBonesInner(si);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 1;
  }
}

int dump(const std::string& filter) {
  std::string f = cfg::normPath(filter);
  int n = 0;
  lock();
  for (auto& kv : g_shared) {
    SharedInfo& si = kv.second;
    if (!f.empty() && si.path.find(f) == std::string::npos) continue;
    ++n;
    SB_LOG("dump %s (CM2Shared %p): %d bones, bbox height %.3f, half width %.3f", si.path.c_str(), (void*)kv.first,
           si.boneCount, si.height, si.halfWidth);
    dumpHeader(rd<uintptr_t>(kv.first + m2::SharedHeader));
    if (dumpBones(si)) SB_LOG("  (fault reading bones)");
  }
  unlock();
  return n;
}

int dumpBonesInner(SharedInfo& si) {
  {
    {
      uintptr_t hdr = si.hdr;
      uintptr_t bones = rd<uintptr_t>(hdr + m2::HdrBones);
      uint32_t nKey = rd<uint32_t>(hdr + m2::HdrKeyBoneCount);
      uintptr_t keys = rd<uintptr_t>(hdr + m2::HdrKeyBones);
      for (int i = 0; i < si.boneCount; ++i) {
        uintptr_t b = bones + (uintptr_t)i * m2::BoneSize;
        int keyAt = -1;
        for (uint32_t k = 0; k < nKey && k < 256; ++k)
          if (rd<int16_t>(keys + k * 2) == i) keyAt = (int)k;
        V3 pv = rd<V3>(b + m2::BonePivot);
        SB_LOG("  bone %3d parent %3d keyId %3d key %3d flags %08X pivot %7.3f %7.3f %7.3f", i, rd<int16_t>(b + m2::BoneParent),
               rd<int32_t>(b + m2::BoneKeyId), keyAt, rd<uint32_t>(b + m2::BoneFlags), pv.x, pv.y, pv.z);
      }
      // Skin weights: which bones actually move vertices, how many and where (all geosets, i.e. every hairstyle).
      uint32_t nv = rd<uint32_t>(hdr + m2::HdrVertexCount);
      uintptr_t verts = rd<uintptr_t>(hdr + m2::HdrVertices);
      if (nv && nv < 200000 && validPtr(verts)) {
        struct Acc { int n = 0; V3 sum{0, 0, 0}, lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f}; };
        std::vector<Acc> acc(si.boneCount);
        for (uint32_t v = 0; v < nv; ++v) {
          uintptr_t vp = verts + (uintptr_t)v * m2::VertexSize;
          V3 pos = rd<V3>(vp);
          for (int k = 0; k < 4; ++k) {
            uint8_t w = rd<uint8_t>(vp + m2::VertexWeights + k), bi = rd<uint8_t>(vp + m2::VertexBones + k);
            if (!w || bi >= si.boneCount) continue;
            Acc& A = acc[bi];
            ++A.n; A.sum.x += pos.x; A.sum.y += pos.y; A.sum.z += pos.z;
            A.lo.x = std::min(A.lo.x, pos.x); A.lo.y = std::min(A.lo.y, pos.y); A.lo.z = std::min(A.lo.z, pos.z);
            A.hi.x = std::max(A.hi.x, pos.x); A.hi.y = std::max(A.hi.y, pos.y); A.hi.z = std::max(A.hi.z, pos.z);
          }
        }
        SB_LOG("  %u vertices; weighted bones:", nv);
        for (int i = 0; i < si.boneCount; ++i) {
          const Acc& A = acc[i];
          if (!A.n) continue;
          SB_LOG("  skin %3d verts %5d center %7.3f %7.3f %7.3f  x %6.3f..%6.3f y %6.3f..%6.3f z %6.3f..%6.3f", i, A.n,
                 A.sum.x / A.n, A.sum.y / A.n, A.sum.z / A.n, A.lo.x, A.hi.x, A.lo.y, A.hi.y, A.lo.z, A.hi.z);
        }
      }
    }
  }
  return 0;
}

int listModels(const std::string& filter, std::string* firstOut) {
  std::string f = cfg::normPath(filter);
  int n = 0;
  lock();
  for (auto& kv : g_shared) {
    if (!f.empty() && kv.second.path.find(f) == std::string::npos) continue;
    if (n == 0 && firstOut) *firstOut = kv.second.path;
    ++n;
    SB_LOG("model %s: %d bones%s%s, %d jiggle bones", kv.second.path.c_str(), kv.second.boneCount,
           kv.second.foliage ? ", foliage" : "", kv.second.character ? ", character" : "", (int)kv.second.entries.size());
  }
  unlock();
  return n;
}

int poke(const std::string& filter, int bone, float x, float y, float z) {
  lock();
  g_pokes.push_back(Poke{cfg::normPath(filter), bone, V3{x, y, z}, GetTickCount() + 500, {}});
  int n = 0;
  for (auto& kv : g_shared)
    if (contains(kv.second.path, cfg::normPath(filter))) ++n;
  unlock();
  return n;
}

}  // namespace sb::phys
