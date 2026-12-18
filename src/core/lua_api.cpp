// Lua API, registered as the global table `Physics` (and `SoftBody`, the name SoftBody.dll used) in the
// interface's Lua state:
//   Physics.Get("foliage.push") / Physics.Set("foliage.push", 1.2) / Save() / Reload() / Defaults() / Keys()
//   Physics.Status() -> enabled, modelTypes, instances, jiggleModels, jiggleBones, plantsBent, pushers,
//                       simMicrosecondsPerSecond, pathOffset, grassRefillsPerSec, grassTuftUpdatesPerSec,
//                       grassChunks, grassTuftsMoving
//   Physics.Dump("humanfemale")   -> number of model types whose bones were written to Physics.log
//   Physics.Models("bush")        -> count, first path (all listed in Physics.log)
//   Physics.Poke("humanfemale", bone, x, y, z) -> kicks a bone (world yards/s; x north, y west, z up)
//   Physics.Version
// Like UnitXP_SP3, SuperWoW and SeasonFX, this turns off the client's "Lua C functions must be inside WoW.exe"
// check (0x42A320); the hooks of the DLLs that do the same chain.

#include <cstring>

#include "MinHook.h"
#include "common.h"
#include "config.h"
#include "grass.h"
#include "models.h"
#include "softbody.h"

namespace px::lua {

namespace {

typedef int(__fastcall* LuaCFunction)(void* L);
struct LuaReg {
  const char* name;
  LuaCFunction func;
};

typedef void*(__cdecl* GetContextFn)();
const auto pGetContext = reinterpret_cast<GetContextFn>(addr::FrameScriptGetContext);
const auto pGetTop = reinterpret_cast<int(__fastcall*)(void*)>(addr::lua_gettop);
const auto pSetTop = reinterpret_cast<void(__fastcall*)(void*, int)>(addr::lua_settop);
const auto pType = reinterpret_cast<int(__fastcall*)(void*, int)>(addr::lua_type);
const auto pToNumber = reinterpret_cast<double(__fastcall*)(void*, int)>(addr::lua_tonumber);
const auto pToString = reinterpret_cast<const char*(__fastcall*)(void*, int)>(addr::lua_tostring);
const auto pPushNil = reinterpret_cast<void(__fastcall*)(void*)>(addr::lua_pushnil);
const auto pPushNumber = reinterpret_cast<void(__fastcall*)(void*, double)>(addr::lua_pushnumber);
const auto pPushString = reinterpret_cast<void(__fastcall*)(void*, const char*)>(addr::lua_pushstring);
const auto pPushBoolean = reinterpret_cast<void(__fastcall*)(void*, int)>(addr::lua_pushboolean);
const auto pGetTable = reinterpret_cast<void(__fastcall*)(void*, int)>(addr::lua_gettable);
const auto pSetTable = reinterpret_cast<void(__fastcall*)(void*, int)>(addr::lua_settable);
const auto pOpenLib = reinterpret_cast<void(__fastcall*)(void*, const char*, const LuaReg*, int)>(addr::luaL_openlib);

typedef void(__fastcall* CheckFn)(uint32_t);
CheckFn oCheck = nullptr;
void __fastcall hkCheck(uint32_t) {}

typedef void(__fastcall* TickFn)(void* self, void* edx);
TickFn oTick = nullptr;

constexpr int kGlobals = -10001;
constexpr int kTNil = 0, kTNumber = 3, kTString = 4;

void* g_registeredIn = nullptr;

std::string argStr(void* L, int i) {
  return pGetTop(L) >= i && (pType(L, i) == kTString || pType(L, i) == kTNumber) ? std::string(pToString(L, i)) : std::string();
}
double argNum(void* L, int i, double def) { return pGetTop(L) >= i && pType(L, i) == kTNumber ? pToNumber(L, i) : def; }

int __fastcall lGet(void* L) {
  double v;
  if (pGetTop(L) >= 1 && pType(L, 1) == kTString && cfg::get(pToString(L, 1), v))
    pPushNumber(L, v);
  else
    pPushNil(L);
  return 1;
}

int __fastcall lSet(void* L) {
  bool ok = false;
  if (pGetTop(L) >= 2 && pType(L, 1) == kTString && (pType(L, 2) == kTNumber || pType(L, 2) == kTString)) {
    std::string k = pToString(L, 1);
    double v = pToNumber(L, 2);
    models::lock();
    ok = cfg::set(k.c_str(), v);
    models::unlock();
  }
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

int __fastcall lSave(void* L) {
  models::lock();
  bool ok = cfg::save();
  models::unlock();
  pPushBoolean(L, ok ? 1 : 0);
  return 1;
}

int __fastcall lReload(void* L) {
  models::lock();
  bool ok = cfg::load();
  models::unlock();
  pPushBoolean(L, ok ? 1 : 0);
  return 1;
}

int __fastcall lDefaults(void* L) {
  models::lock();
  cfg::resetDefaults();
  models::unlock();
  pPushBoolean(L, 1);
  return 1;
}

int __fastcall lKeys(void* L) {
  int n = cfg::count();
  for (int i = 0; i < n; ++i) pPushString(L, cfg::at(i).name);
  return n;
}

int __fastcall lStatus(void* L) {
  models::Stats s = models::stats();
  pPushBoolean(L, cfg::v.enabled ? 1 : 0);
  pPushNumber(L, s.sharedTypes);
  pPushNumber(L, s.instances);
  pPushNumber(L, s.counters[models::JiggleModels]);
  pPushNumber(L, s.counters[models::JiggleBones]);
  pPushNumber(L, s.counters[models::PlantsBent]);
  pPushNumber(L, s.pushers);
  pPushNumber(L, s.usPerSec);
  pPushNumber(L, s.pathOffset);
  int refills, bent, chunks, tufts;
  grass::stats(refills, bent, chunks, tufts);
  pPushNumber(L, refills);
  pPushNumber(L, bent);
  pPushNumber(L, chunks);
  pPushNumber(L, tufts);
  return 13;
}

int __fastcall lDump(void* L) {
  pPushNumber(L, models::dump(argStr(L, 1)));
  return 1;
}

int __fastcall lModels(void* L) {
  std::string first;
  pPushNumber(L, models::listModels(argStr(L, 1), &first));
  pPushString(L, first.c_str());
  return 2;
}

int __fastcall lPoke(void* L) {
  int n = softbody::poke(argStr(L, 1), (int)argNum(L, 2, 0), (float)argNum(L, 3, 0), (float)argNum(L, 4, 0),
                     (float)argNum(L, 5, 3));
  pPushNumber(L, n);
  return 1;
}

// Physics.FakePush(x, y, z [, seconds [, radius]]): a virtual character there (world coords as UnitPosition)
int __fastcall lFakePush(void* L) {
  models::fakePush(V3{(float)argNum(L, 1, 0), (float)argNum(L, 2, 0), (float)argNum(L, 3, 0)}, (float)argNum(L, 5, 0.4),
                 (float)argNum(L, 4, 2));
  return 0;
}

// Physics.GrassChunks([x, y, z]) -> chunks, nearestX, nearestY, nearestZ, distance (default: around the player)
int __fastcall lGrassChunks(void* L) {
  float cx = 0, cy = 0, cz = 0, d = 0;
  int n = 0;
  bool ok = grass::nearestChunk((float)argNum(L, 1, 0), (float)argNum(L, 2, 0), (float)argNum(L, 3, 0), cx, cy, cz, d, n);
  pPushNumber(L, n);
  if (!ok) return 1;
  pPushNumber(L, cx);
  pPushNumber(L, cy);
  pPushNumber(L, cz);
  pPushNumber(L, d);
  return 5;
}

const LuaReg kFunctions[] = {
    {"FakePush", &lFakePush}, {"GrassChunks", &lGrassChunks},
    {"Get", &lGet},       {"Set", &lSet},       {"Save", &lSave},     {"Reload", &lReload}, {"Defaults", &lDefaults},
    {"Keys", &lKeys},     {"Status", &lStatus}, {"Dump", &lDump},     {"Models", &lModels}, {"Poke", &lPoke},
    {nullptr, nullptr},
};

// Registers the API table under `name`; returns the Lua state's stack to where it was.
void openLib(void* L, const char* name) {
  int top = pGetTop(L);
  pOpenLib(L, name, kFunctions, 0);  // leaves the table on the stack
  pPushString(L, "Version");
  pPushString(L, PHYSICS_VERSION);
  pSetTable(L, -3);
  pSetTop(L, top);
}

void ensureRegistered() {
  if (!oCheck) return;
  void* L = pGetContext();
  if (!validPtr(reinterpret_cast<uintptr_t>(L))) return;
  if (L == g_registeredIn) {
    pPushString(L, "Physics");
    pGetTable(L, kGlobals);
    bool present = pType(L, -1) != kTNil;
    pSetTop(L, -2);
    if (present) return;
  }
  openLib(L, "Physics");
  openLib(L, "SoftBody");  // the SoftBody.dll name, so old macros keep working
  g_registeredIn = L;
  PX_LOG("lua: Physics API registered in Lua state %p", L);
}

void __fastcall hkTick(void* self, void* edx) {
  oTick(self, edx);
  ensureRegistered();
}

}  // namespace

bool installHooks() {
  bool ok = MH_CreateHook(reinterpret_cast<void*>(addr::CheckFunctionPointer), reinterpret_cast<void*>(&hkCheck),
                          reinterpret_cast<void**>(&oCheck)) == MH_OK;
  ok = ok && MH_CreateHook(reinterpret_cast<void*>(addr::WeatherUpdate), reinterpret_cast<void*>(&hkTick),
                           reinterpret_cast<void**>(&oTick)) == MH_OK;
  PX_LOG("lua: hooks %s", ok ? "created" : "FAILED (the Lua API stays off)");
  return ok;
}

}  // namespace px::lua
