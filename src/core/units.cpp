// See units.h. Object manager functions (1.12.1, the same as VanillaHelpers uses):
//   ClntObjMgrEnumVisibleObjects 0x468380, ClntObjMgrObjectPtr 0x468460, ClntObjMgrGetActivePlayer 0x468550,
//   GetGUIDFromName 0x515970 (unit token -> GUID).

#include "units.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common.h"
#include "config.h"
#include "models.h"

namespace px::units {

namespace {

typedef bool(__fastcall* EnumCb)(void* ctx, void* edx, uint64_t guid);
const auto pEnumVisible = reinterpret_cast<bool(__fastcall*)(EnumCb, void*)>(0x468380);
const auto pObjectPtr = reinterpret_cast<uintptr_t(__fastcall*)(uint32_t mask, const char* dbg, uint64_t guid, int code)>(0x468460);
const auto pActivePlayer = reinterpret_cast<uint64_t(__fastcall*)()>(0x468550);
const auto pGuidFromName = reinterpret_cast<uint64_t(__fastcall*)(const char*)>(0x515970);

constexpr uint32_t kMaskUnit = 0x8, kMaskPlayer = 0x10;
constexpr int kObjType = 0x14;  // 3 = unit, 4 = player

std::unordered_map<uintptr_t, uint8_t> g_who;  // model -> Who (read under models::lock)
DWORD g_last = 0;
int g_units = 0;

bool __fastcall collect(void* ctx, void*, uint64_t guid) {
  static_cast<std::vector<uint64_t>*>(ctx)->push_back(guid);
  return true;
}

std::vector<uint64_t> visibleGuids() {
  std::vector<uint64_t> g;
  pEnumVisible(&collect, &g);
  return g;
}

uintptr_t unitPtr(uint64_t guid) { return guid ? pObjectPtr(kMaskUnit | kMaskPlayer, nullptr, guid, 0) : 0; }

uintptr_t readModel(uintptr_t obj) {
  int off = (int)cfg::v.unitModelOffset;
  if (off <= 0) return 0;
  uintptr_t m = rd<uintptr_t>(obj + off);
  return validPtr(m) ? m : 0;
}

void refreshInner() {
  std::unordered_set<uint64_t> group;
  char tok[16];
  for (int i = 1; i <= 4; ++i) {
    snprintf(tok, sizeof tok, "party%d", i);
    if (uint64_t g = pGuidFromName(tok)) group.insert(g);
    snprintf(tok, sizeof tok, "partypet%d", i);
    if (uint64_t g = pGuidFromName(tok)) group.insert(g);
  }
  for (int i = 1; i <= 40; ++i) {
    snprintf(tok, sizeof tok, "raid%d", i);
    if (uint64_t g = pGuidFromName(tok)) group.insert(g);
  }
  uint64_t me = pActivePlayer();
  uint64_t pet = pGuidFromName("pet");
  std::unordered_map<uintptr_t, uint8_t> who;
  int n = 0;
  for (uint64_t g : visibleGuids()) {
    uintptr_t o = unitPtr(g);
    if (!validPtr(o)) continue;
    uint32_t type = rd<uint32_t>(o + kObjType);
    if (type != 3 && type != 4) continue;
    ++n;
    uintptr_t m = readModel(o);
    if (!m) continue;
    uint8_t w = (g == me || g == pet) ? Self : group.count(g) ? Group : type == 4 ? Player : Npc;
    who[m] = w;
  }
  models::lock();
  g_who.swap(who);
  g_units = n;
  models::unlock();
}

int refreshSafe() {
  __try {
    refreshInner();
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 1;
  }
}

}  // namespace

void tick() {
  DWORD now = GetTickCount();
  if (now - g_last < 250) return;
  g_last = now;
  static int faults = 0;
  if (refreshSafe() && faults++ < 5) PX_LOG_ALWAYS("units: fault while reading the object manager");
}

uint8_t whoOf(uintptr_t model) {
  auto it = g_who.find(model);
  return it == g_who.end() ? Unknown : it->second;
}

int counts(int out[4]) {
  models::lock();
  out[0] = out[1] = out[2] = out[3] = 0;
  for (auto& kv : g_who)
    for (int b = 0; b < 4; ++b)
      if (kv.second == (1 << b)) ++out[b];
  int n = g_units;
  models::unlock();
  return n;
}

namespace {
// A pointer that looks like a CM2Model: its CM2Shared's path is a creature or character model.
bool looksLikeModel(uintptr_t m) {
  if (!validPtr(m)) return false;
  uintptr_t sh = rd<uintptr_t>(m + m2::ModelShared);
  if (!validPtr(sh)) return false;
  const char* p = reinterpret_cast<const char*>(sh + m2::SharedPath);
  return _strnicmp(p, "creature\\", 9) == 0 || _strnicmp(p, "character\\", 10) == 0;
}

const char* pathInner(const char* token) {
  int off = (int)cfg::v.unitModelOffset;
  if (off <= 0) return nullptr;
  uintptr_t o = unitPtr(pGuidFromName(token));
  if (!validPtr(o)) return nullptr;
  uintptr_t m = rd<uintptr_t>(o + off);
  if (!looksLikeModel(m)) return nullptr;
  return reinterpret_cast<const char*>(rd<uintptr_t>(m + m2::ModelShared) + m2::SharedPath);
}

bool pathSafe(const char* token, char* out, size_t n) {
  __try {
    const char* p = pathInner(token);
    if (!p) return false;
    strncpy(out, p, n - 1);
    out[n - 1] = 0;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool modelAt(uintptr_t addr) {
  __try {
    return looksLikeModel(rd<uintptr_t>(addr));
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

}  // namespace

uintptr_t modelPtr(const char* unitToken) {
  int off = (int)cfg::v.unitModelOffset;
  if (off <= 0) return 0;
  uintptr_t o = unitPtr(pGuidFromName(unitToken));
  if (!validPtr(o)) return 0;
  uintptr_t m = rd<uintptr_t>(o + off);
  return modelAt(o + off) ? m : 0;
}

std::string modelPath(const char* unitToken) {
  char b[260] = {0};
  return pathSafe(unitToken, b, sizeof b) ? std::string(b) : std::string();
}

namespace {

void structInner(std::map<int, int>& hits, int& units) {
  for (uint64_t g : visibleGuids()) {
    uintptr_t o = unitPtr(g);
    if (!validPtr(o) || (rd<uint32_t>(o + kObjType) != 3 && rd<uint32_t>(o + kObjType) != 4)) continue;
    ++units;
    for (int off = 0; off < 0x1800; off += 4)
      if (modelAt(o + off)) ++hits[off];
  }
}

void scanInner(const std::unordered_set<uintptr_t>& live, std::map<int, int>& hits, int& units) {
  for (uint64_t g : visibleGuids()) {
    uintptr_t o = unitPtr(g);
    if (!validPtr(o)) continue;
    uint32_t type = rd<uint32_t>(o + kObjType);
    if (type != 3 && type != 4) continue;
    ++units;
    for (int off = 0; off < 0x1800; off += 4)
      if (live.count(rd<uintptr_t>(o + off))) ++hits[off];
  }
}
int scanSafe(const std::unordered_set<uintptr_t>& live, std::map<int, int>& hits, int& units) {
  __try {
    scanInner(live, hits, units);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 1;
  }
}
}  // namespace

std::string findModelOffset(int& bestOffset) {
  std::unordered_set<uintptr_t> live;
  models::liveModels(live);
  std::map<int, int> hits;
  int units = 0;
  bool fault = scanSafe(live, hits, units) != 0;
  bestOffset = -1;
  int best = 0;
  std::string rep;
  char b[64];
  for (auto& kv : hits) {
    snprintf(b, sizeof b, "%s0x%X:%d", rep.empty() ? "" : " ", kv.first, kv.second);
    rep += b;
    if (kv.second > best) best = kv.second, bestOffset = kv.first;
  }
  snprintf(b, sizeof b, " (units %d, live models %d%s)", units, (int)live.size(), fault ? ", fault" : "");
  rep += b;
  // structural pass: offsets whose pointer leads to a creature/character model, for every unit in view or not
  std::map<int, int> sh;
  int su = 0;
  structInner(sh, su);
  rep += " | model-shaped:";
  for (auto& kv : sh)
    if (kv.second * 2 >= su) {
      snprintf(b, sizeof b, " 0x%X:%d", kv.first, kv.second);
      rep += b;
    }
  snprintf(b, sizeof b, " of %d units", su);
  rep += b;
  PX_LOG_ALWAYS("units: model pointer offsets %s", rep.c_str());
  return rep;
}

}  // namespace px::units
