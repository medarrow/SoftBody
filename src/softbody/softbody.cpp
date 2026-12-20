// Soft body module (see softbody.h). For the bones picked by jiggle rules it runs a damped spring in world space
// and adds the result to the bone matrix (and its descendants').

#include "softbody.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

#include "common.h"
#include "config.h"
#include "mathx.h"
#include "models.h"
#include "sizes.h"

namespace px::softbody {

namespace {

using models::Ctx;
using models::TypeInfo;

struct Entry {
  int bone;
  int rule;                   // index into cfg::v.rules, -1 = a poke (default spring)
  float weight;               // the rule's per-bone weight
  std::vector<int> affected;  // the bone and (if the rule says so) its descendants
};

struct Type {
  uintptr_t hdr = 0;
  long gen = 0;
  std::vector<Entry> entries;
};

struct Particle {
  V3 x{}, v{}, prevT{};
  bool init = false;
};

struct Inst {
  long gen = 0;
  DWORD lastSeen = 0;
  std::vector<Particle> p;  // one per Type::entries
};

struct Poke {
  std::string filter;
  int bone;
  V3 vel;
  DWORD until;
  std::vector<uintptr_t> done;  // models already kicked
};

std::unordered_map<uintptr_t, Type> g_types;
std::unordered_map<uintptr_t, Inst> g_inst;
std::vector<Poke> g_pokes;

// general.maxModels: per scene, the distances of last frame's jiggling models give this frame's cutoff.
struct Cap {
  uint32_t frame = 0;
  std::vector<float> cur;
  float cutoff = 1e9f;
};
std::unordered_map<uintptr_t, Cap> g_caps;

bool withinCap(const Ctx& c) {
  Cap& cap = g_caps[c.scene];
  if (cap.frame != c.frame) {
    cap.frame = c.frame;
    int n = std::max(1, cfg::v.maxModels);
    if ((int)cap.cur.size() > n) {
      std::nth_element(cap.cur.begin(), cap.cur.begin() + (n - 1), cap.cur.end());
      cap.cutoff = cap.cur[n - 1];
    } else {
      cap.cutoff = 1e9f;
    }
    cap.cur.clear();
  }
  float d = len(c.base - c.cam);
  cap.cur.push_back(d);
  return d <= cap.cutoff;
}
DWORD g_lastPrune = 0;

const float kPokeHz = 3.0f, kPokeZeta = 0.12f, kPokeMax = 0.35f;

void addEntry(Type& st, const TypeInfo& t, int bone, int rule, bool children, float weight = 1.0f) {
  if (bone < 0 || bone >= t.boneCount || weight <= 0) return;
  for (const Entry& e : st.entries)
    if (e.bone == bone) return;  // first rule wins
  Entry e;
  e.bone = bone;
  e.rule = rule;
  e.weight = weight;
  e.affected.push_back(bone);
  if (children)
    for (int i = 0; i < t.boneCount; ++i) {
      int p = t.parent[i], guard = 0;
      while (p >= 0 && p < t.boneCount && p != bone && guard++ < 256) p = t.parent[p];
      if (p == bone && i != bone) e.affected.push_back(i);
    }
  st.entries.push_back(e);
}

void buildType(Type& st, const TypeInfo& t) {
  st.entries.clear();
  uint32_t nKey = rd<uint32_t>(t.hdr + m2::HdrKeyBoneCount);
  uintptr_t keys = rd<uintptr_t>(t.hdr + m2::HdrKeyBones);
  for (int r = 0; r < (int)cfg::v.rules.size(); ++r) {
    const cfg::Rule& rule = cfg::v.rules[r];
    if (!rule.effOn) continue;
    bool match = false;
    for (const auto& m : rule.models)
      if (models::contains(t.path, m)) match = true;
    if (!match) continue;
    for (size_t i = 0; i < rule.bones.size(); ++i)
      addEntry(st, t, rule.bones[i], r, rule.children, i < rule.boneWeights.size() ? rule.boneWeights[i] : 1.0f);
    for (size_t i = 0; i < rule.keyBones.size(); ++i) {
      int k = rule.keyBones[i];
      if (k >= 0 && (uint32_t)k < nKey && nKey < 256 && validPtr(keys))
        addEntry(st, t, rd<int16_t>(keys + k * 2), r, rule.children, i < rule.keyWeights.size() ? rule.keyWeights[i] : 1.0f);
    }
  }
  // parents before children, so chains see their parents' swing
  std::sort(st.entries.begin(), st.entries.end(), [](const Entry& a, const Entry& b) { return a.bone < b.bone; });
  st.hdr = t.hdr;
  st.gen = t.gen;
}

void prune() {
  DWORD now = GetTickCount();
  if (!g_pokes.empty())
    g_pokes.erase(std::remove_if(g_pokes.begin(), g_pokes.end(), [now](const Poke& p) { return (int)(now - p.until) > 0; }),
                  g_pokes.end());
  if (now - g_lastPrune < 2000) return;
  g_lastPrune = now;
  for (auto it = g_inst.begin(); it != g_inst.end();)
    if (now - it->second.lastSeen > 5000)
      it = g_inst.erase(it);
    else
      ++it;
  if (g_types.size() > 20000) g_types.clear();
  if (g_caps.size() > 64) g_caps.clear();
}

bool wants(uintptr_t shared, TypeInfo& t) {
  prune();
  if (!cfg::v.characters) return false;
  Type& st = g_types[shared];
  if (st.hdr != t.hdr || st.gen != t.gen) buildType(st, t);
  // pending pokes add temporary entries (until the next settings change)
  for (const Poke& pk : g_pokes)
    if (models::contains(t.path, pk.filter)) addEntry(st, t, pk.bone, -1, true);
  return !st.entries.empty();
}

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

void applyToBones(uintptr_t model, const std::vector<int>& bones, const M44& D) {
  for (int b : bones) postMul(models::boneMat(model, b), D);
}

void kick(Particle& p, uintptr_t model, int bone, const std::string& path) {
  for (Poke& pk : g_pokes)
    if (pk.bone == bone && models::contains(path, pk.filter) &&
        std::find(pk.done.begin(), pk.done.end(), model) == pk.done.end()) {
      p.v = p.v + pk.vel;
      pk.done.push_back(model);
    }
}

void run(Ctx& c) {
  const TypeInfo& t = *c.type;
  Type& st = g_types[c.shared];
  Inst& in = g_inst[c.model];
  if (!withinCap(c)) {
    in.p.clear();  // starts over when it is among the nearest again
    in.lastSeen = GetTickCount();
    return;
  }
  if (c.restart || in.gen != st.gen || in.p.size() != st.entries.size()) {
    in.p.assign(st.entries.size(), Particle());
    in.gen = st.gen;
  }
  in.lastSeen = GetTickCount();
  float dt = c.dt;
  ++c.counters[models::JiggleModels];

  for (size_t e = 0; e < st.entries.size(); ++e) {
    const Entry& en = st.entries[e];
    Particle& p = in.p[e];
    const cfg::Rule* r = en.rule >= 0 && en.rule < (int)cfg::v.rules.size() ? &cfg::v.rules[en.rule] : nullptr;
    float hz = r ? r->effStiffness : kPokeHz, zeta = r ? r->effDamping : kPokeZeta;
    float maxOff = (r ? r->effMaxOffset : kPokeMax), strength = (r ? r->effStrength : 1.0f) * en.weight;
    bool chain = r && r->mode == cfg::Mode::Chain;
    if (r && c.who && !(cfg::v.whoMask[r->category] & c.who)) {  // not for this unit (who.* / cat.<name>.who)
      p.init = false;
      continue;
    }
    V3 grav{0, 0, r ? -r->gravity : 0.0f};
    ++c.counters[models::JiggleBones];

    const float* M = models::boneMat(c.model, en.bone);
    V3 P = xformP(xformP(t.pivot[en.bone], M), c.invView);  // bone pivot, world

    if (!chain) {
      if (!p.init) p.x = P, p.v = {0, 0, 0}, p.prevT = P, p.init = true;
      if (dt > 0) springStep(p, P, dt, hz, zeta, grav);
      kick(p, c.model, en.bone, t.path);
      V3 off = p.x - P;
      float size = sizes::sizeOf(c.shared, en.bone);  // a bigger part swings proportionally further
      float lim = maxOff * c.scale * size, l = len(off);
      if (l > lim && l > 0) {
        off = off * (lim / l);
        p.x = P + off;
      }
      off = off * (strength * size);
      applyToBones(c.model, en.affected, translation(xformD(off, c.view)));
    } else {
      // tip: the first child's pivot, else extend from the parent
      V3 tipLocal{};
      bool haveTip = false;
      for (int i = en.bone + 1; i < t.boneCount; ++i)
        if (t.parent[i] == en.bone) {
          tipLocal = t.pivot[i];
          haveTip = true;
          break;
        }
      if (!haveTip) {
        int pa = t.parent[en.bone];
        V3 dir = pa >= 0 ? t.pivot[en.bone] - t.pivot[pa] : V3{0, 0, -0.3f};
        if (len(dir) < 1e-4f) dir = {0, 0, -0.3f};
        tipLocal = t.pivot[en.bone] + dir;
      }
      V3 T = xformP(xformP(tipLocal, M), c.invView);
      // root=<bone>: swing about that bone's pivot instead (tails whose segments are siblings, e.g. the wolf's)
      if (r && r->root >= 0 && r->root < t.boneCount && r->root != en.bone) {
        P = xformP(xformP(t.pivot[r->root], models::boneMat(c.model, r->root)), c.invView);
        T = xformP(xformP(t.pivot[en.bone], M), c.invView);
      }
      float L = len(T - P);
      if (L < 1e-4f) continue;
      if (!p.init) p.x = T, p.v = {0, 0, 0}, p.prevT = T, p.init = true;
      if (dt > 0) springStep(p, T, dt, hz, zeta, grav);
      kick(p, c.model, en.bone, t.path);
      // keep the length
      V3 d = norm(p.x - P);
      if (len(d) < 0.5f) d = norm(T - P);
      p.x = P + d * L;
      V3 u = norm(T - P);
      V3 axis = cross(u, d);
      float s = len(axis), co = dot(u, d);
      float ang = std::atan2(s, co);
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
      applyToBones(c.model, en.affected, models::toView(W, c.view, c.invView));
    }
  }
}

std::string describe(uintptr_t shared) {
  auto it = g_types.find(shared);
  if (it == g_types.end() || it->second.entries.empty()) return std::string();
  return std::to_string(it->second.entries.size()) + " jiggle bones";
}

}  // namespace

void registerModule() { models::addHandler(models::Handler{"softbody", &wants, &run, &describe}); }

int poke(const std::string& filter, int bone, float x, float y, float z) {
  std::string f = cfg::normPath(filter);
  models::lock();
  g_pokes.push_back(Poke{f, bone, V3{x, y, z}, GetTickCount() + 500, {}});
  int n = models::countTypes(f);
  models::unlock();
  return n;
}

}  // namespace px::softbody
