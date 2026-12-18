// Ground clutter (detail doodads: grass, small flowers). The client builds their vertices on the CPU in world
// space: CDetailDoodadGeom::Fill (0x6B2600) writes every instance (position, rotation, scale) of every grass
// model of a terrain chunk into a vertex buffer, and CDetailDoodadGeom::Render (0x6B2D60) calls it only when
// the buffer's contents are invalid (CGxBuf+0x1C == 0). SoftBody replaces Fill with the same code plus a bend
// per tuft (a shear growing with height), and marks the buffer invalid for chunks near characters, so those
// are refilled every frame while something is pushing them or they are still springing back.

#include "grass.h"

#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "MinHook.h"
#include "common.h"
#include "config.h"
#include "mathx.h"
#include "models.h"

namespace px::grass {

namespace {

constexpr uintptr_t kFill = 0x6B2600;        // void __thiscall CDetailDoodadGeom::Fill()
constexpr uintptr_t kRender = 0x6B2D60;      // void __thiscall CDetailDoodadGeom::Render()
constexpr uintptr_t kBufLock = 0x58A080;     // void* __thiscall CGxBuf lock (via the device)
constexpr uintptr_t kBufUnlock = 0x58A0A0;   // void __fastcall(CGxBuf*, int 0): unlock, marks valid
constexpr uintptr_t kModelData = 0x710E20;   // __thiscall(obj) -> data; data+0x48 verts (0x30), data+0x50 -> {count, u16* idx}
constexpr uintptr_t kModelTable = 0xCAFFFC;  // detail doodad model table
constexpr uintptr_t kChunkRender = 0x6C02D0; // void __thiscall CMapChunk::RenderDetailDoodads(int) - ret 4; data at chunk+0xC0

typedef void(__fastcall* GeomFn)(void* self, void* edx);
GeomFn oFill = nullptr, oRender = nullptr;
typedef void(__fastcall* ChunkFn)(void* self, void* edx, int a);
ChunkFn oChunk = nullptr;
uintptr_t g_chunk = 0;  // the chunk whose grass is being drawn (main thread)
bool g_dumped = false;
int g_logged = 0;

struct Tuft {
  float bx = 0, by = 0, vx = 0, vy = 0;
  DWORD seen = 0;
};

struct GeomInfo {
  float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f, minZ = 1e9f, maxZ = -1e9f;
  bool active = false;   // some tuft still moving: refill next frame
  V3 origin{};           // chunk world position: local + origin = world
  DWORD lastMs = 0;
  DWORD seen = 0;
};

std::unordered_map<uint64_t, Tuft> g_tufts;
std::unordered_map<uintptr_t, GeomInfo> g_geoms;
std::vector<models::Pusher> g_push;  // copied once per Render call
int s_refills = 0, c_refills = 0, s_bent = 0, c_bent = 0;
DWORD s_statTick = 0;

uint64_t tuftKey(float x, float y, float z) {
  int32_t ix = (int32_t)std::floor(x * 16), iy = (int32_t)std::floor(y * 16), iz = (int32_t)std::floor(z * 4);
  return ((uint64_t)(uint32_t)ix * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)(uint32_t)iy << 21) ^ (uint64_t)(uint32_t)iz;
}

bool nearAny(const GeomInfo& g, float r) {
  for (const auto& q : g_push) {
    V3 p = q.pos - g.origin;
    if (p.x > g.minX - r && p.x < g.maxX + r && p.y > g.minY - r && p.y < g.maxY + r && p.z > g.minZ - 3 &&
        p.z < g.maxZ + 3)
      return true;
  }
  return false;
}

void dumpChunk(uintptr_t c) {
  __try {
    for (int o = 0; o < 0x140; o += 16) {
      const float* f = reinterpret_cast<const float*>(c + o);
      PX_LOG("chunk %p +%03X: %12.3f %12.3f %12.3f %12.3f", (void*)c, o, f[0], f[1], f[2], f[3]);
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

void __fastcall hkChunk(void* self, void* edx, int a) {
  g_chunk = reinterpret_cast<uintptr_t>(self);
  oChunk(self, edx, a);
  g_chunk = 0;
}

// The replacement Fill. Same output as 0x6B2600, plus the bend.
void fillInner(uintptr_t geom) {
  uintptr_t vb = rd<uintptr_t>(geom + 0xC);
  auto lock = reinterpret_cast<void*(__fastcall*)(uintptr_t, int)>(kBufLock);
  auto unlock = reinterpret_cast<void(__fastcall*)(uintptr_t, int)>(kBufUnlock);
  auto modelData = reinterpret_cast<uintptr_t(__fastcall*)(uintptr_t, int)>(kModelData);
  uint8_t* out = reinterpret_cast<uint8_t*>(lock(vb, 0));
  if (!out) return;
  const uint32_t colors[2] = {0xFFFFFFFFu, 0xFFC0C0C0u};
  int n = rd<int>(geom + 0x18);
  uintptr_t inst = rd<uintptr_t>(geom + 0x1C);
  GeomInfo& gi = g_geoms[geom];
  GeomInfo fresh;
  fresh.origin = gi.origin;
  fresh.seen = GetTickCount();
  DWORD now = fresh.seen;
  float dt = gi.lastMs ? (now - gi.lastMs) * 0.001f * (float)cfg::v.timeScale : 0;
  if (dt > 0.25f) dt = 0;
  fresh.lastMs = now;
  bool on = cfg::v.enabled && cfg::v.grass;
  float R = (float)cfg::v.grassRadius;
  float w = 6.2831853f * (float)cfg::v.grassStiffness, zeta = (float)cfg::v.grassDamping;
  float mb = (float)cfg::v.grassMaxBend;
  for (int i = 0; i < n; ++i, inst += 0x2C) {
    uint8_t flags = rd<uint8_t>(inst);
    uintptr_t model = rd<uintptr_t>(rd<uintptr_t>(kModelTable) + rd<uint32_t>(inst + 4) * 4);
    uintptr_t data = modelData(rd<uintptr_t>(model + 4), 0);
    uintptr_t skin = rd<uintptr_t>(data + 0x50);
    uint32_t cnt = rd<uint32_t>(skin);
    const uint16_t* idx = rd<const uint16_t*>(skin + 4);
    uintptr_t verts = rd<uintptr_t>(data + 0x48);
    float c = rd<float>(inst + 0x14), s = rd<float>(inst + 0x18), sc = rd<float>(inst + 0x1C);
    float px = rd<float>(inst + 8), py = rd<float>(inst + 0xC), pz = rd<float>(inst + 0x10);
    const float* nrm = reinterpret_cast<const float*>(inst + 0x20);
    uint32_t col = colors[flags & 1];
    fresh.minX = std::fmin(fresh.minX, px), fresh.maxX = std::fmax(fresh.maxX, px);
    fresh.minY = std::fmin(fresh.minY, py), fresh.maxY = std::fmax(fresh.maxY, py);
    fresh.minZ = std::fmin(fresh.minZ, pz), fresh.maxZ = std::fmax(fresh.maxZ, pz);

    // bend of this tuft
    float bx = 0, by = 0;
    if (on) {
      float tx = 0, ty = 0;
      for (const auto& p : g_push) {
        float dx = px - (p.pos.x - gi.origin.x), dy = py - (p.pos.y - gi.origin.y);
        float rr = R + p.radius;
        if (std::fabs(dx) >= rr || std::fabs(dy) >= rr || std::fabs(pz - (p.pos.z - gi.origin.z)) > 3) continue;
        float d = std::sqrt(dx * dx + dy * dy);
        if (d >= rr) continue;
        float f = 1 - d / rr;
        f = f * f * (3 - 2 * f);
        if (d < 1e-3f) dx = 1, dy = 0, d = 1;
        tx += dx / d * f * (float)cfg::v.grassPush;
        ty += dy / d * f * (float)cfg::v.grassPush;
      }
      float tl = std::sqrt(tx * tx + ty * ty);
      if (tl > mb) tx *= mb / tl, ty *= mb / tl;
      bool pushed = tl > 1e-4f;
      uint64_t key = tuftKey(px, py, pz);
      auto it = g_tufts.find(key);
      if (pushed || it != g_tufts.end()) {
        Tuft& t = it != g_tufts.end() ? it->second : g_tufts[key];
        if (dt > 0) {
          int steps = (int)std::ceil(dt * 240);
          steps = steps < 1 ? 1 : (steps > 16 ? 16 : steps);
          float h = dt / steps;
          for (int k = 0; k < steps; ++k) {
            t.vx += ((tx - t.bx) * w * w - t.vx * 2 * zeta * w) * h;
            t.vy += ((ty - t.by) * w * w - t.vy * 2 * zeta * w) * h;
            t.bx += t.vx * h;
            t.by += t.vy * h;
          }
        }
        t.seen = now;
        bx = t.bx, by = t.by;
        bool moving = pushed || std::fabs(t.bx) + std::fabs(t.by) > 2e-3f || std::fabs(t.vx) + std::fabs(t.vy) > 2e-2f;
        if (moving)
          fresh.active = true, ++c_bent;
        else
          g_tufts.erase(key), bx = by = 0;
      }
    }
    float k = 0;
    bool bend = std::fabs(bx) + std::fabs(by) > 1e-5f;
    if (bend) k = 1.0f - 1.0f / std::sqrt(1.0f + bx * bx + by * by);

    for (uint32_t j = 0; j < cnt; ++j) {
      const float* v = reinterpret_cast<const float*>(verts + (uintptr_t)idx[j] * 0x30);
      float* o = reinterpret_cast<float*>(out);
      float h = v[2] * sc;
      o[0] = (v[0] * s - c * v[1]) * sc + px;
      o[1] = (v[0] * c + s * v[1]) * sc + py;
      o[2] = h + pz;
      if (bend && h > 0) {
        o[0] += bx * h;
        o[1] += by * h;
        o[2] -= k * h;
      }
      o[3] = nrm[0], o[4] = nrm[1], o[5] = nrm[2];
      reinterpret_cast<uint32_t*>(out)[6] = col;
      o[7] = v[8], o[8] = v[9];
      out += 0x24;
    }
  }
  unlock(vb, 0);
  gi = fresh;
}

int fillSafe(uintptr_t geom) {
  __try {
    fillInner(geom);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 1;
  }
}

int g_faults = 0;
bool g_disabled = false;

void __fastcall hkFill(void* self, void* edx) {
  if (g_disabled) {
    oFill(self, edx);
    return;
  }
  models::lock();
  int bad = fillSafe(reinterpret_cast<uintptr_t>(self));
  models::unlock();
  if (bad) {
    if (g_faults++ < 5) PX_LOG("grass: fault in Fill for %p - using the game's own Fill from now on", self);
    g_disabled = true;
    oFill(self, edx);  // the buffer may still be locked; the game's fill locks again (same as a lost device)
  }
}

void __fastcall hkRender(void* self, void* edx) {
  uintptr_t geom = reinterpret_cast<uintptr_t>(self);
  if (!g_disabled && cfg::v.enabled && cfg::v.grass) {
    models::lock();
    models::worldPushers(g_push);
    auto it = g_geoms.find(geom);
    bool refill = false;
    {
      uintptr_t dev = rd<uintptr_t>(0xC0ED38);
      V3 cam{};
      models::worldCamera(cam);
      if (validPtr(dev)) {
        auto top = [dev](int t) {
          uintptr_t st = dev + 0xFD0 + (uintptr_t)t * 0x118;
          uint32_t d = rd<uint32_t>(st);
          return reinterpret_cast<const float*>(st + 8 + (d > 3 ? 3 : d) * 64);
        };
        if (!g_dumped) {
          g_dumped = true;
          PX_LOG("grass: camera %.2f %.2f %.2f", cam.x, cam.y, cam.z);
          for (int t = 0; t < 12; ++t) {
            const float* m = top(t);
            PX_LOG("grass: xform %d depth %u  row0 %.3f %.3f %.3f  t %.3f %.3f %.3f", t, rd<uint32_t>(dev + 0xFD0 + t * 0x118),
                   m[0], m[1], m[2], m[12], m[13], m[14]);
          }
        }
        // CWorld's chunk loop (0x68151B) sets Gx transform 8 to translation(chunk+0x6C - camera at 0xC7CF20)
        const float* m = top(cfg::v.grassXform & 15);
        V3 o{m[12], m[13], m[14]};
        if (g_logged < 2) {
          ++g_logged;
          PX_LOG("grass: xform %d t %.2f %.2f %.2f, camera global %.2f %.2f %.2f", cfg::v.grassXform & 15, m[12], m[13], m[14],
                 rd<float>(0xC7CF20), rd<float>(0xC7CF24), rd<float>(0xC7CF28));
        }
        if (cfg::v.grassCamRel) o = o + rd<V3>(0xC7CF20);
        if (it == g_geoms.end()) it = g_geoms.emplace(geom, GeomInfo()).first, it->second.active = true;
        it->second.origin = o;
      }
    }
    if (it != g_geoms.end()) {
      it->second.seen = GetTickCount();
      refill = it->second.active || nearAny(it->second, (float)cfg::v.grassRadius + 1.5f);
    }
    DWORD now = GetTickCount();
    if (now - s_statTick > 1000) {
      s_statTick = now;
      s_refills = c_refills, s_bent = c_bent;
      c_refills = c_bent = 0;
      for (auto g = g_geoms.begin(); g != g_geoms.end();)
        g = now - g->second.seen > 10000 ? g_geoms.erase(g) : std::next(g);
      for (auto t = g_tufts.begin(); t != g_tufts.end();)
        t = now - t->second.seen > 3000 ? g_tufts.erase(t) : std::next(t);
    }
    models::unlock();
    uintptr_t vb = rd<uintptr_t>(geom + 0xC);
    if (refill && validPtr(vb)) {
      *reinterpret_cast<uint8_t*>(vb + 0x1C) = 0;  // contents invalid: Render calls Fill
      ++c_refills;
    }
  }
  oRender(self, edx);
}

}  // namespace

bool installHooks() {
  bool ok = MH_CreateHook(reinterpret_cast<void*>(kFill), reinterpret_cast<void*>(&hkFill),
                          reinterpret_cast<void**>(&oFill)) == MH_OK &&
            MH_CreateHook(reinterpret_cast<void*>(kRender), reinterpret_cast<void*>(&hkRender),
                          reinterpret_cast<void**>(&oRender)) == MH_OK &&
            MH_CreateHook(reinterpret_cast<void*>(kChunkRender), reinterpret_cast<void*>(&hkChunk),
                          reinterpret_cast<void**>(&oChunk)) == MH_OK;
  PX_LOG("grass: detail doodad hooks %s", ok ? "created" : "FAILED");
  return ok;
}

bool nearestChunk(float x, float y, float z, float& cx, float& cy, float& cz, float& dist, int& count) {
  models::lock();
  bool found = false;
  dist = 1e9f;
  count = (int)g_geoms.size();
  for (auto& kv : g_geoms) {
    const GeomInfo& g = kv.second;
    if (g.minX > g.maxX) continue;
    float mx = (g.minX + g.maxX) * 0.5f + g.origin.x, my = (g.minY + g.maxY) * 0.5f + g.origin.y,
          mz = (g.minZ + g.maxZ) * 0.5f + g.origin.z;
    float d = std::sqrt((mx - x) * (mx - x) + (my - y) * (my - y) + (mz - z) * (mz - z));
    if (d < dist) dist = d, cx = mx, cy = my, cz = mz, found = true;
  }
  models::unlock();
  return found;
}

void stats(int& refillsPerSec, int& bentPerSec, int& chunks, int& tufts) {
  models::lock();
  refillsPerSec = s_refills;
  bentPerSec = s_bent;
  chunks = (int)g_geoms.size();
  tufts = (int)g_tufts.size();
  models::unlock();
}

}  // namespace px::grass
