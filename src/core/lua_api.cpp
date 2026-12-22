// Lua API, registered as the global table `Physics` (and `SoftBody`, the name SoftBody.dll used) in the
// interface's Lua state:
//   Physics.Get("foliage.push") / Physics.Set("foliage.push", 1.2) / Save() / Reload() / Defaults() / Keys()
//   Physics.Status() -> enabled, modelTypes, instances, jiggleModels, jiggleBones, plantsBent, pushers,
//                       simMicrosecondsPerSecond, pathOffset, grassRefillsPerSec, grassTuftUpdatesPerSec,
//                       grassChunks, grassTuftsMoving
//   Physics.Dump("humanfemale")   -> number of model types whose bones were written to Physics.log
//   Physics.Models("bush")        -> count, first path (all listed in Physics.log)
//   Physics.Poke("humanfemale", bone, x, y, z) -> kicks a bone (world yards/s; x north, y west, z up)
//   Physics.Categories()          -> chest, hair, ears, tail, cloth, other
//   Physics.Rules()               -> number of jiggle rules
//   Physics.Rule(i)               -> name, category, mode, enabled, stiffness, damping, strength, maxOffset, gravity,
//                                    children, models, bones   (the rule's own values, before multipliers)
//   Physics.SetRule(i or name, key, value) -> true; keys as in the ini (category, model, bones, mode, ...) or name
//   Physics.Presets()             -> preset names (built-in first)
//   Physics.Preset([name])        -> applies it (true), or returns the current one ("Custom" after a change)
//   Physics.SavePreset(name) / Physics.DeletePreset(name) -> true; your presets live in Physics.ini
//   Physics.Bones("humanfemale")  -> path, boneCount, "bone:parent:vertices,..." (for the bone picker)
//   Physics.Nearest()             -> model path of the character nearest the camera (usually the player)
//   Physics.Who()                 -> units seen, models of: you, your group, other players, NPCs
//   Physics.FindModelOffset()     -> (dev builds) the unit -> model pointer offset, with a report
//   Physics.Profile([name|"Auto"]) -> sets the performance profile, or returns mode, active profile, zone report
//   Physics.Profiles()            -> Raid, Normal, City
//   Physics.KeyInfo(key)          -> value, min, max, default, description
//   Physics.Snapshot() / Physics.Restore() -> the menu's Cancel: puts every value, rule and preset back
//   Physics.UnitModel("target")   -> that unit's model file
//   Physics.Scales() / Scale(i or name) -> name, category, enabled, children, models, bones
//   Physics.SetScale(i or name, key, value) / AddScale(name, models) -> index / DeleteScale(i or name)
//   Physics.BoneSize(path, bone [, factor]) -> that bone's size (the bone picker's slider; 1 = normal)
//   Physics.Details() / Detail(i or name) -> name, enabled, level, smooth, children, models, bones, geosets
//   Physics.SetDetail(i or name, key, value) / AddDetail(name, models) -> index / DeleteDetail(i or name)
//   Physics.DetailInfo(filter)    -> the mesh detail applied to that model type, totals for all types
//   Physics.DebugView(mask, unit) -> report: mesh debug lines (1 wire, 2 face normals, 4 vertex normals, 8 flipped,
//                                 16 borders, 32 weights over influences, 64 hidden geosets too; 0 off)
//   /physics (or /softbody)       -> the config menu (src/menu/menu.lua, embedded as a resource)
//   Physics.Version
// Like UnitXP_SP3, SuperWoW and SeasonFX, this turns off the client's "Lua C functions must be inside WoW.exe"
// check (0x42A320); the hooks of the DLLs that do the same chain.

#include <cstring>
#include <vector>

#include "MinHook.h"
#include "common.h"
#include "config.h"
#include "grass.h"
#include "models.h"
#include "softbody.h"
#include "units.h"
#include "detail.h"

#ifdef PX_DEV
namespace px::probe {
std::string start(int seconds);  // probe.cpp
std::string water(float amp);
}
#endif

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
const auto pExecute = reinterpret_cast<bool(__fastcall*)(const char* script, const char* name)>(0x704CD0);  // FrameScript_Execute
const auto pOpenLib = reinterpret_cast<void(__fastcall*)(void*, const char*, const LuaReg*, int)>(addr::luaL_openlib);

typedef void(__fastcall* CheckFn)(uint32_t);
CheckFn oCheck = nullptr;
void __fastcall hkCheck(uint32_t) {}

typedef void(__fastcall* TickFn)(void* self, void* edx);
TickFn oTick = nullptr;

constexpr int kGlobals = -10001;
constexpr int kTNil = 0, kTNumber = 3, kTString = 4;

void* g_registeredIn = nullptr;
void* g_menuIn = nullptr;

// An embedded Lua script (RCDATA resource): MENU_LUA (src/menu/menu.lua) or VIEWER_LUA (src/menu/viewer.lua).
std::string script(const char* name) {
  HMODULE self = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCSTR>(&script), &self);
  HRSRC r = FindResourceA(self, name, MAKEINTRESOURCEA(10));  // RT_RCDATA
  HGLOBAL g = r ? LoadResource(self, r) : nullptr;
  const char* p = g ? static_cast<const char*>(LockResource(g)) : nullptr;
  std::string s = p ? std::string(p, SizeofResource(self, r)) : std::string();
  (p ? logf : logAlways)("lua: script %s, %u bytes", name, (unsigned)s.size());
  return s;
}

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
    models::lock();
    if (pType(L, 2) == kTString && cfg::setString(k.c_str(), pToString(L, 2)))
      ok = true;
    else
      ok = cfg::set(k.c_str(), pToNumber(L, 2));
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

int __fastcall lCategories(void* L) {
  for (int c = 0; c < cfg::kCategories; ++c) pPushString(L, cfg::categoryName(c));
  return cfg::kCategories;
}

int __fastcall lRules(void* L) {
  pPushNumber(L, (double)cfg::v.rules.size());
  return 1;
}

// A rule by 1-based index or by name (case ignored); -1 if none.
int ruleArg(void* L, int i) {
  if (pGetTop(L) >= i && pType(L, i) == kTNumber) {
    int n = (int)pToNumber(L, i) - 1;
    return n >= 0 && n < (int)cfg::v.rules.size() ? n : -1;
  }
  std::string name = argStr(L, i);
  for (size_t r = 0; r < cfg::v.rules.size(); ++r)
    if (_stricmp(cfg::v.rules[r].name.c_str(), name.c_str()) == 0) return (int)r;
  return -1;
}

int __fastcall lRule(void* L) {
  models::lock();
  int i = ruleArg(L, 1);
  if (i < 0) {
    models::unlock();
    pPushNil(L);
    return 1;
  }
  cfg::Rule r = cfg::v.rules[i];
  models::unlock();
  pPushString(L, r.name.c_str());
  pPushString(L, cfg::categoryName(r.category));
  pPushString(L, r.mode == cfg::Mode::Chain ? "chain" : "spring");
  pPushBoolean(L, r.enabled ? 1 : 0);
  pPushNumber(L, r.stiffness);
  pPushNumber(L, r.damping);
  pPushNumber(L, r.strength);
  pPushNumber(L, r.maxOffset);
  pPushNumber(L, r.gravity);
  pPushBoolean(L, r.children ? 1 : 0);
  pPushString(L, cfg::joinList(r.models).c_str());
  pPushString(L, cfg::ruleBones(r).c_str());
  return 12;
}

int __fastcall lSetRule(void* L) {
  models::lock();
  int i = ruleArg(L, 1);
  bool ok = i >= 0 && cfg::setRule(i, argStr(L, 2), argStr(L, 3));
  models::unlock();
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

int __fastcall lPresets(void* L) {
  models::lock();
  std::vector<std::string> n = cfg::presetNames();
  models::unlock();
  for (const std::string& s : n) pPushString(L, s.c_str());
  return (int)n.size();
}

int __fastcall lPreset(void* L) {
  if (pGetTop(L) < 1 || pType(L, 1) != kTString) {
    pPushString(L, cfg::v.preset.c_str());
    return 1;
  }
  models::lock();
  bool ok = cfg::applyPreset(argStr(L, 1));
  models::unlock();
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

int __fastcall lSavePreset(void* L) {
  models::lock();
  bool ok = cfg::savePreset(argStr(L, 1));
  models::unlock();
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

int __fastcall lDeletePreset(void* L) {
  models::lock();
  bool ok = cfg::deletePreset(argStr(L, 1));
  models::unlock();
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

// Physics.Nearest() -> model path of the character nearest the camera (in third person: the player)
int __fastcall lNearest(void* L) {
  pPushString(L, models::nearestPath().c_str());
  return 1;
}

// Physics.FindModelOffset() -> best offset, "offset:hits ..." report (debug: finds debug.unitModelOffset)
int __fastcall lFindModelOffset(void* L) {
  int best = -1;
  std::string rep = units::findModelOffset(best);
  pPushNumber(L, best);
  pPushString(L, rep.c_str());
  return 2;
}

// Physics.Who() -> units seen, models of: you, your group, other players, NPCs
int __fastcall lWho(void* L) {
  int c[4];
  int n = units::counts(c);
  pPushNumber(L, n);
  for (int i = 0; i < 4; ++i) pPushNumber(L, c[i]);
  return 5;
}

// Physics.Context(zone, instanceType, raidMembers): the zone report (sent by the DLL's own chunk every 2 s)
int __fastcall lContext(void* L) {
  models::lock();
  cfg::zoneReport(argStr(L, 1), argStr(L, 2), (int)argNum(L, 3, 0));
  models::unlock();
  return 0;
}

// Physics.Profile([name or "Auto"]) -> sets it (true); without an argument: mode, active profile, zone report
int __fastcall lProfile(void* L) {
  if (pGetTop(L) >= 1 && pType(L, 1) == kTString) {
    models::lock();
    bool ok = cfg::setProfileMode(argStr(L, 1));
    models::unlock();
    if (ok)
      pPushBoolean(L, 1);
    else
      pPushNil(L);
    return 1;
  }
  pPushString(L, cfg::v.profileMode.c_str());
  pPushString(L, cfg::v.activeProfile.c_str());
  pPushString(L, cfg::v.context.c_str());
  return 3;
}

int __fastcall lProfiles(void* L) {
  std::vector<std::string> n = cfg::profileNames();
  for (const std::string& s : n) pPushString(L, s.c_str());
  return (int)n.size();
}

// Physics.KeyInfo(name) -> value, min, max, default, description (for the menu's sliders and tooltips)
int __fastcall lKeyInfo(void* L) {
  std::string name = argStr(L, 1);
  for (int i = 0; i < cfg::count(); ++i) {
    const cfg::Key& k = cfg::at(i);
    if (_stricmp(k.name, name.c_str()) != 0) continue;
    pPushNumber(L, k.value);
    pPushNumber(L, k.min);
    pPushNumber(L, k.max);
    pPushNumber(L, k.def);
    pPushString(L, k.comment ? k.comment : "");
    return 5;
  }
  pPushNil(L);
  return 1;
}

int __fastcall lSnapshot(void* L) {
  models::lock();
  cfg::snapshot();
  models::unlock();
  pPushBoolean(L, 1);
  return 1;
}

int __fastcall lRestore(void* L) {
  models::lock();
  bool ok = cfg::restore();
  models::unlock();
  pPushBoolean(L, ok ? 1 : 0);
  return 1;
}

// Physics.UnitModel("target") -> that unit's model file, or nil
int __fastcall lUnitModel(void* L) {
  std::string p = units::modelPath(argStr(L, 1).c_str());
  if (p.empty())
    pPushNil(L);
  else
    pPushString(L, p.c_str());
  return 1;
}

// Size rules ([scale:*]): by 1-based index or name
int scaleArg(void* L, int i) {
  if (pGetTop(L) >= i && pType(L, i) == kTNumber) {
    int n = (int)pToNumber(L, i) - 1;
    return n >= 0 && n < (int)cfg::v.scales.size() ? n : -1;
  }
  std::string name = argStr(L, i);
  for (size_t r = 0; r < cfg::v.scales.size(); ++r)
    if (_stricmp(cfg::v.scales[r].name.c_str(), name.c_str()) == 0) return (int)r;
  return -1;
}

int __fastcall lScales(void* L) {
  pPushNumber(L, (double)cfg::v.scales.size());
  return 1;
}

// Physics.Scale(i or name) -> name, category, enabled, children, models, bones
int __fastcall lScale(void* L) {
  models::lock();
  int i = scaleArg(L, 1);
  if (i < 0) {
    models::unlock();
    pPushNil(L);
    return 1;
  }
  cfg::ScaleRule r = cfg::v.scales[i];
  models::unlock();
  pPushString(L, r.name.c_str());
  pPushString(L, cfg::categoryName(r.category));
  pPushBoolean(L, r.enabled ? 1 : 0);
  pPushBoolean(L, r.children ? 1 : 0);
  pPushString(L, cfg::joinList(r.models).c_str());
  pPushString(L, cfg::scaleBones(r).c_str());
  return 6;
}

int __fastcall lSetScale(void* L) {
  models::lock();
  int i = scaleArg(L, 1);
  bool ok = i >= 0 && cfg::setScale(i, argStr(L, 2), argStr(L, 3));
  models::unlock();
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

int __fastcall lAddScale(void* L) {
  models::lock();
  int i = cfg::addScale(argStr(L, 1), argStr(L, 2));
  models::unlock();
  pPushNumber(L, i + 1);
  return 1;
}

int __fastcall lDeleteScale(void* L) {
  models::lock();
  int i = scaleArg(L, 1);
  bool ok = cfg::deleteScale(i);
  models::unlock();
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

// Physics.BoneSize(modelPath, bone [, factor]) -> the bone's size (sets it first when factor is given)
int __fastcall lBoneSize(void* L) {
  models::lock();
  float f = cfg::boneSize(argStr(L, 1), (int)argNum(L, 2, -1), (float)argNum(L, 3, -1));
  models::unlock();
  pPushNumber(L, f);
  return 1;
}

// Physics.MeshInfo(filter) -> (debug) skin profile, buffers and render path of a model type
int __fastcall lMeshInfo(void* L) {
  pPushString(L, models::meshInfo(argStr(L, 1)).c_str());
  return 1;
}

int __fastcall lMeshRebuild(void* L) {
  pPushBoolean(L, models::meshRebuild(argStr(L, 1)) ? 1 : 0);
  return 1;
}

// Mesh detail rules ([detail:*]): by 1-based index or name
int detailArg(void* L, int i) {
  if (pGetTop(L) >= i && pType(L, i) == kTNumber) {
    int n = (int)pToNumber(L, i) - 1;
    return n >= 0 && n < (int)cfg::v.details.size() ? n : -1;
  }
  std::string name = argStr(L, i);
  for (size_t r = 0; r < cfg::v.details.size(); ++r)
    if (_stricmp(cfg::v.details[r].name.c_str(), name.c_str()) == 0) return (int)r;
  return -1;
}

int __fastcall lDetails(void* L) {
  pPushNumber(L, (double)cfg::v.details.size());
  return 1;
}

// Physics.Detail(i or name) -> name, enabled, level, smooth, children, models, bones, geosets
int __fastcall lDetail(void* L) {
  models::lock();
  int i = detailArg(L, 1);
  if (i < 0) {
    models::unlock();
    pPushNil(L);
    return 1;
  }
  cfg::DetailRule r = cfg::v.details[i];
  models::unlock();
  pPushString(L, r.name.c_str());
  pPushBoolean(L, r.enabled ? 1 : 0);
  pPushNumber(L, r.level);
  pPushBoolean(L, r.smooth ? 1 : 0);
  pPushBoolean(L, r.children ? 1 : 0);
  pPushString(L, cfg::joinList(r.models).c_str());
  pPushString(L, cfg::joinInts(r.bones).c_str());
  pPushString(L, cfg::joinInts(r.geosets).c_str());
  return 8;
}

int __fastcall lSetDetail(void* L) {
  models::lock();
  int i = detailArg(L, 1);
  bool ok = i >= 0 && cfg::setDetail(i, argStr(L, 2), argStr(L, 3));
  models::unlock();
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

int __fastcall lAddDetail(void* L) {
  models::lock();
  int i = cfg::addDetail(argStr(L, 1), argStr(L, 2));
  models::unlock();
  pPushNumber(L, i + 1);
  return 1;
}

int __fastcall lDeleteDetail(void* L) {
  models::lock();
  int i = detailArg(L, 1);
  bool ok = cfg::deleteDetail(i);
  models::unlock();
  if (ok)
    pPushBoolean(L, 1);
  else
    pPushNil(L);
  return 1;
}

// Physics.DetailInfo(filter) -> what mesh detail is applied to the first matching model type
int __fastcall lDetailInfo(void* L) {
  pPushString(L, detail::report(argStr(L, 1)).c_str());
  pPushString(L, detail::totals().c_str());
  return 2;
}

// Physics.DebugView(mask, unit) -> report. mask: 1 wire, 2 face normals, 4 vertex normals, 8 flipped, 16 borders,
// 32 weights over the submesh influence count, 64 hidden geosets too; 0 = off. unit defaults to the last one (first: "target").
int __fastcall lDebugView(void* L) {
  if (pGetTop(L) >= 1) detail::setView((int)pToNumber(L, 1), pGetTop(L) >= 2 ? argStr(L, 2) : std::string());
  pPushString(L, detail::viewReport().c_str());
  return 1;
}

// Physics.LoadViewer(): runs the model viewer's Lua (the menu calls it the first time the viewer opens)
int __fastcall lLoadViewer(void* L) {
  const std::string m = script("VIEWER_LUA");
  if (!m.empty()) pExecute(m.c_str(), "physics.dll viewer");
  return 0;
}

#ifdef PX_DEV
// Physics.Probe(seconds): research probe for liquid rendering (probe.cpp); report in Physics.log
int __fastcall lProbe(void* L) {
  pPushString(L, probe::start(pGetTop(L) >= 1 ? (int)pToNumber(L, 1) : 3).c_str());
  return 1;
}

// Physics.WaterTest(amp): T36 research: list the liquid chunks near you; amp != 0 raises the water around you by amp
// yards (0 puts it back)
int __fastcall lWaterTest(void* L) {
  pPushString(L, probe::water(pGetTop(L) >= 1 ? (float)pToNumber(L, 1) : 0.0f).c_str());
  return 1;
}

#endif  // PX_DEV

int __fastcall lBones(void* L) {
  std::string path, list;
  int n = 0;
  if (!models::boneList(argStr(L, 1), path, n, list)) {
    pPushNil(L);
    return 1;
  }
  pPushString(L, path.c_str());
  pPushNumber(L, n);
  pPushString(L, list.c_str());
  return 3;
}

const LuaReg kFunctions[] = {
    {"Categories", &lCategories}, {"Rules", &lRules}, {"Rule", &lRule}, {"SetRule", &lSetRule},
    {"Presets", &lPresets}, {"Preset", &lPreset}, {"SavePreset", &lSavePreset}, {"DeletePreset", &lDeletePreset},
    {"Bones", &lBones}, {"Nearest", &lNearest}, {"Who", &lWho}, {"Context", &lContext}, {"Profile", &lProfile}, {"Profiles", &lProfiles},
    {"KeyInfo", &lKeyInfo}, {"Snapshot", &lSnapshot}, {"Restore", &lRestore}, {"UnitModel", &lUnitModel},
    {"Scales", &lScales}, {"Scale", &lScale}, {"SetScale", &lSetScale}, {"AddScale", &lAddScale},
    {"DeleteScale", &lDeleteScale}, {"BoneSize", &lBoneSize},
    {"Details", &lDetails}, {"Detail", &lDetail}, {"SetDetail", &lSetDetail}, {"AddDetail", &lAddDetail},
    {"DeleteDetail", &lDeleteDetail}, {"DetailInfo", &lDetailInfo}, {"DebugView", &lDebugView}, {"LoadViewer", &lLoadViewer},
#ifdef PX_DEV
    {"Probe", &lProbe}, {"WaterTest", &lWaterTest}, {"FakePush", &lFakePush}, {"GrassChunks", &lGrassChunks},
    {"FindModelOffset", &lFindModelOffset}, {"MeshInfo", &lMeshInfo}, {"MeshRebuild", &lMeshRebuild},
#endif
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
  g_menuIn = nullptr;  // a /reload can reuse the same state address: run the menu again
  PX_LOG("lua: Physics API registered in Lua state %p", L);
}

void __fastcall hkTick(void* self, void* edx) {
  oTick(self, edx);
  ensureRegistered();
  units::tick();
  detail::tick();
  if (g_registeredIn && g_menuIn != g_registeredIn) {  // once per Lua state (a /reload makes a new one)
    g_menuIn = g_registeredIn;
    const std::string m = script("MENU_LUA");
    if (!m.empty()) pExecute(m.c_str(), "physics.dll menu");
  }
  // every 2 s: report the zone so Auto can pick a performance profile
  static DWORD last = 0;
  DWORD now = GetTickCount();
  if (g_registeredIn && now - last > 2000) {
    last = now;
    pExecute("if Physics and Physics.Context then local k if IsInInstance then local _, t = IsInInstance() k = t end "
             "Physics.Context(GetRealZoneText() or '', k or '', GetNumRaidMembers and GetNumRaidMembers() or 0) end",
             "physics.dll");
  }
}

}  // namespace

bool installHooks() {
  bool ok = MH_CreateHook(reinterpret_cast<void*>(addr::CheckFunctionPointer), reinterpret_cast<void*>(&hkCheck),
                          reinterpret_cast<void**>(&oCheck)) == MH_OK;
  ok = ok && MH_CreateHook(reinterpret_cast<void*>(addr::WeatherUpdate), reinterpret_cast<void*>(&hkTick),
                           reinterpret_cast<void**>(&oTick)) == MH_OK;
  (ok ? logf : logAlways)("lua: hooks %s", ok ? "created" : "FAILED (the Lua API stays off)");
  return ok;
}

}  // namespace px::lua
