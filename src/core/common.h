// physics.dll - soft body, foliage and grass physics (rigid bodies and water to come) for the WoW 1.12.1
// (build 5875) client.
// Shared helpers: logging, client addresses, small utilities.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

#ifndef PHYSICS_VERSION
#ifdef PX_DEV  // build.cmd dev: adds the research tools (probe.cpp and friends)
#define PHYSICS_VERSION "0.4.0-dev"
#else
#define PHYSICS_VERSION "0.4.0"
#endif
#endif

namespace px {

// ---------------------------------------------------------------- logging (log.cpp)
// Physics.log is only created when there is something to write: PX_LOG lines need debug.log=1, PX_LOG_ALWAYS is for
// failures and for reports the user asked for (Physics.Dump, Physics.Models).
void logInit(const std::string& path);
void logVerbose(bool on);
void logf(const char* fmt, ...);
void logAlways(const char* fmt, ...);
#define PX_LOG(...) ::px::logf(__VA_ARGS__)
#define PX_LOG_ALWAYS(...) ::px::logAlways(__VA_ARGS__)

// Folder of WoW.exe, with a trailing backslash.
const std::string& gameDir();

// ---------------------------------------------------------------- client addresses (1.12.1.5875)
namespace addr {
// Model2. void __thiscall CM2Model::Animate(const C44Matrix* parent, const C3Vector* scale,
// const C3Vector* pos, float uniformScale) - ret 0x10. Recomputes every bone matrix of the model
// once per scene frame (frame stamp model+0x40 vs scene+0x10). Called from CM2Scene::Animate
// 0x707680 (maybe on worker threads: M2UseThreads defaults to 1) and lazily from 0x714000.
constexpr uintptr_t M2ModelAnimate = 0x714260;

// Per-world-frame tick on the main thread (MapWeather::Update), used for Lua registration.
constexpr uintptr_t WeatherUpdate = 0x67BE40;

// Lua (the client's Lua 5.0; every C function is __fastcall with the state first).
constexpr uintptr_t FrameScriptGetContext = 0x7040D0;
constexpr uintptr_t CheckFunctionPointer = 0x42A320;  // "Lua C functions must be inside WoW.exe"
constexpr uintptr_t lua_gettop = 0x6F3070;
constexpr uintptr_t lua_settop = 0x6F3080;
constexpr uintptr_t lua_type = 0x6F3400;
constexpr uintptr_t lua_tonumber = 0x6F3620;
constexpr uintptr_t lua_tostring = 0x6F3690;
constexpr uintptr_t lua_pushnil = 0x6F37F0;
constexpr uintptr_t lua_pushnumber = 0x6F3810;
constexpr uintptr_t lua_pushstring = 0x6F3890;
constexpr uintptr_t lua_pushboolean = 0x6F39F0;
constexpr uintptr_t lua_gettable = 0x6F3A40;
constexpr uintptr_t lua_settable = 0x6F3E20;
constexpr uintptr_t luaL_openlib = 0x6F4DC0;
}  // namespace addr

// CM2Model / CM2Shared / M2 header layout (found from 0x711D70, 0x711DD0, 0x714000, 0x714260).
namespace m2 {
constexpr int ModelLoaded = 0x10;     // non-zero once the model's data is ready
constexpr int ModelScene = 0x2C;      // CM2Scene*
constexpr int ModelShared = 0x30;     // CM2Shared*
constexpr int ModelFrame = 0x40;      // frame stamp of the last Animate (= scene+0x10)
constexpr int ModelBones = 0x94;      // C44Matrix[boneCount]: bone (model-local) -> view space
constexpr int ModelViewMatrix = 0xFC; // C44Matrix: model -> view space
constexpr int ModelAttachParent = 0x1CC;
constexpr int SharedPath = 0x20;     // char[0x104] model file name
constexpr int SharedHeader = 0x130;   // the M2 file in memory, offsets already turned into pointers
constexpr int SceneFrame = 0x10;
constexpr int SceneTimeMs = 0x0C;
constexpr int SceneView = 0x9C;       // C44Matrix world -> view
constexpr int SceneInvView = 0xDC;    // C44Matrix view -> world
// M2 header (vanilla, version 256)
constexpr int HdrNameCount = 0x08, HdrName = 0x0C;
constexpr int HdrBoneCount = 0x34, HdrBones = 0x38;
constexpr int HdrKeyBoneCount = 0x3C, HdrKeyBones = 0x40;
constexpr int HdrVertexCount = 0x44, HdrVertices = 0x48;
// M2Vertex: pos, u8 weights[4], u8 bones[4], normal, uv[2]
constexpr int VertexSize = 0x30, VertexWeights = 0x0C, VertexBones = 0x10;
// M2CompBone (vanilla, 0x6C bytes)
constexpr int BoneSize = 0x6C;
constexpr int BoneKeyId = 0x00, BoneFlags = 0x04, BoneParent = 0x08, BonePivot = 0x60;
}  // namespace m2

template <typename T>
inline T rd(uintptr_t a) { return *reinterpret_cast<T*>(a); }

inline bool validPtr(uintptr_t p) { return p > 0x10000 && p < 0xFFFE0000u; }  // large-address aware; M2 data may be unaligned

}  // namespace px
