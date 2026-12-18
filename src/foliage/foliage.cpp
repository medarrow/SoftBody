// Foliage module (see foliage.h). A plant gets a world-space shear on all its bones: the lean grows with height
// above the model's base, follows a damped spring toward the push from nearby characters plus wind.

#include "foliage.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "common.h"
#include "config.h"
#include "mathx.h"
#include "models.h"

namespace px::foliage {

namespace {

using models::Ctx;
using models::Pusher;
using models::TypeInfo;

struct Inst {
  float bx = 0, by = 0, bvx = 0, bvy = 0;  // lean (slope) and its speed
  bool init = false;
  DWORD lastSeen = 0;
};

std::unordered_map<uintptr_t, Inst> g_inst;
DWORD g_lastPrune = 0;

void prune() {
  DWORD now = GetTickCount();
  if (now - g_lastPrune < 2000) return;
  g_lastPrune = now;
  for (auto it = g_inst.begin(); it != g_inst.end();)
    if (now - it->second.lastSeen > 5000)
      it = g_inst.erase(it);
    else
      ++it;
}

bool wants(uintptr_t, TypeInfo& t) {
  prune();
  return cfg::v.foliage && t.foliage;
}

void run(Ctx& c) {
  const TypeInfo& t = *c.type;
  Inst& in = g_inst[c.model];
  if (c.fresh) in.init = false;
  in.lastSeen = GetTickCount();
  V3 base = c.base;
  float h = t.height * c.scale;
  float tx = 0, ty = 0;
  // wind
  if (cfg::v.folWind > 0) {
    float tm = c.nowMs * 0.001f * (float)cfg::v.folWindSpeed;
    float ph = base.x * 0.21f + base.y * 0.17f;
    float g = std::sin(tm + ph) * 0.6f + std::sin(tm * 2.3f + ph * 1.7f) * 0.4f;
    float wd = (float)(cfg::v.folWindDir * 3.14159265 / 180.0);
    // x = north, y = west; 0 deg = north, counter-clockwise like GetPlayerFacing
    tx += std::cos(wd) * g * (float)cfg::v.folWind;
    ty += std::sin(wd) * g * (float)cfg::v.folWind;
  }
  // pushes
  if (h > 0.05f && h < (float)cfg::v.folMaxHeight) {
    float R = (float)cfg::v.folRadius + t.halfWidth * c.scale * 0.6f;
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
      if (c.haveNearest) pushFrom(c.nearest, 0.4f);
    } else {
      for (const Pusher& u : *c.pushers) pushFrom(u.pos, u.radius);
      for (const Pusher& u : models::fakes()) pushFrom(u.pos, u.radius);
    }
  }
  float mb = (float)cfg::v.folMaxBend;
  float tl = std::sqrt(tx * tx + ty * ty);
  if (tl > mb && tl > 0) tx *= mb / tl, ty *= mb / tl;
  if (!in.init) in.bx = tx, in.by = ty, in.bvx = in.bvy = 0, in.init = true;
  if (c.dt > 0) {
    float w = 6.2831853f * (float)cfg::v.folStiffness, z = (float)cfg::v.folDamping;
    int n = std::min(std::max((int)std::ceil(c.dt * 240.0f), 1), 16);
    float hh = c.dt / n;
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
  if (std::fabs(bx) + std::fabs(by) <= 1e-5f) return;
  ++c.counters[models::PlantsBent];
  // shear: w' = w + (w.z - base.z) * (bx, by, -k) with k keeping the length roughly
  float k = 1.0f - 1.0f / std::sqrt(1.0f + bx * bx + by * by);
  M44 W = identity();
  W.m[8] = bx, W.m[9] = by, W.m[10] = 1 - k;
  W.m[12] = -base.z * bx, W.m[13] = -base.z * by, W.m[14] = base.z * k;
  M44 D = models::toView(W, c.view, c.invView);
  for (int i = 0; i < t.boneCount; ++i) postMul(models::boneMat(c.model, i), D);
}

}  // namespace

void registerModule() { models::addHandler(models::Handler{"foliage", &wants, &run, nullptr}); }

}  // namespace px::foliage
