// Sizes module (see sizes.h).
//
// The bone matrices map model-space points to view space (row vectors). M2 bones have no rest rotation, so a
// bone's own axes are the model's forward / side / up axes as that bone has them now: the rows of its matrix.
// Scaling by S along them about the pivot P (view space) is  M' = M * T(-P) * (R^T S R) * T(P),  R = the
// normalised rows. Bones are handled parents first, so a scaled child inside a scaled parent compounds.

#include "sizes.h"

#include <algorithm>
#include <unordered_map>
#include <vector>

#include "common.h"
#include "config.h"
#include "mathx.h"
#include "models.h"

namespace px::sizes {

namespace {

using models::Ctx;
using models::TypeInfo;

struct Entry {
  int bone;
  int rule;
  cfg::Scale3 f;
  std::vector<int> affected;  // the bone, and its descendants with children=1
};

struct Type {
  uintptr_t hdr = 0;
  long gen = 0;
  std::vector<Entry> entries;
  std::unordered_map<int, float> size;  // bone -> average factor, for the soft body module
};

std::unordered_map<uintptr_t, Type> g_types;

void build(Type& st, const TypeInfo& t) {
  st.entries.clear();
  st.size.clear();
  for (int r = 0; r < (int)cfg::v.scales.size(); ++r) {
    const cfg::ScaleRule& rule = cfg::v.scales[r];
    bool match = false;
    for (const auto& m : rule.models) match |= models::contains(t.path, m);
    // size rules have their own switch; the category only lends its whose-models mask (run())
    if (!rule.enabled || !match) continue;
    for (size_t i = 0; i < rule.bones.size(); ++i) {
      int b = rule.bones[i];
      if (b < 0 || b >= t.boneCount) continue;
      bool dup = false;
      for (const Entry& e : st.entries) dup |= e.bone == b;  // first rule wins
      if (dup) continue;
      Entry e{b, r, rule.factors[i], {b}};
      if (rule.children)
        for (int j = 0; j < t.boneCount; ++j) {
          int p = t.parent[j], guard = 0;
          while (p >= 0 && p < t.boneCount && p != b && guard++ < 256) p = t.parent[p];
          if (p == b && j != b) e.affected.push_back(j);
        }
      st.entries.push_back(e);
    }
  }
  std::sort(st.entries.begin(), st.entries.end(), [](const Entry& a, const Entry& b) { return a.bone < b.bone; });
  // sizes as the soft body module sees them: a bone takes its own factor and its scaled ancestors'
  for (const Entry& e : st.entries) {
    float avg = (e.f.x + e.f.y + e.f.z) / 3.0f;
    for (int b : e.affected) {
      auto it = st.size.find(b);
      st.size[b] = it == st.size.end() ? avg : it->second * avg;
    }
  }
  st.hdr = t.hdr;
  st.gen = t.gen;
  if (!st.entries.empty() || cfg::v.debugLog)
    PX_LOG("sizes: %s: %d sized bones (%d size rules)", t.path.c_str(), (int)st.entries.size(), (int)cfg::v.scales.size());
}

bool wants(uintptr_t shared, TypeInfo& t) {
  if (!cfg::v.sizes || cfg::v.scales.empty()) return false;
  if (g_types.size() > 20000) g_types.clear();
  Type& st = g_types[shared];
  if (st.hdr != t.hdr || st.gen != t.gen) build(st, t);
  return !st.entries.empty();
}

void run(Ctx& c) {
  const TypeInfo& t = *c.type;
  Type& st = g_types[c.shared];
  for (const Entry& e : st.entries) {
    const cfg::ScaleRule& r = cfg::v.scales[e.rule];
    if (c.who && !(cfg::v.whoMask[r.category] & c.who)) continue;
    const float* M = models::boneMat(c.model, e.bone);
    V3 P = xformP(t.pivot[e.bone], M);  // pivot, view space
    V3 R[3] = {norm(V3{M[0], M[1], M[2]}), norm(V3{M[4], M[5], M[6]}), norm(V3{M[8], M[9], M[10]})};
    float s[3] = {e.f.x, e.f.y, e.f.z};
    M44 W = identity();  // R^T S R
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) {
        float sum = 0;
        for (int k = 0; k < 3; ++k) sum += (&R[k].x)[i] * s[k] * (&R[k].x)[j];
        W.m[i * 4 + j] = sum;
      }
    M44 D = mul(mul(translation(P * -1.0f), W), translation(P));
    for (int b : e.affected) postMul(models::boneMat(c.model, b), D);
  }
}

std::string describe(uintptr_t shared) {
  auto it = g_types.find(shared);
  if (it == g_types.end() || it->second.entries.empty()) return std::string();
  return std::to_string(it->second.entries.size()) + " sized bones";
}

}  // namespace

void registerModule() { models::addHandler(models::Handler{"sizes", &wants, &run, &describe}); }

float sizeOf(uintptr_t shared, int bone) {
  auto it = g_types.find(shared);
  if (it == g_types.end() || !cfg::v.sizes) return 1.0f;
  auto s = it->second.size.find(bone);
  return s == it->second.size.end() ? 1.0f : s->second;
}

}  // namespace px::sizes
