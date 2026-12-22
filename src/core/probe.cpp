// Dev builds only (build.cmd dev).
// Research probe (T36 water): Physics.Probe(seconds) records, for that long,
// - the client call chains of draws that look like liquid surfaces (81-vertex triangle strips without depth write,
//   alpha blended: one 9x9 grid per map chunk) and of every other draw issued from the liquid code, with the vertex
//   buffer's usage (dynamic = rewritten on the CPU) and stride;
// - which client functions lock Gx buffers (0x58A080) per frame, counted by return address.
// The report goes to Physics.log. The device hook stays installed but idle after the first use.

#ifdef PX_DEV

#include <d3d9.h>

#include <intrin.h>

#include <cmath>
#include <map>
#include <vector>
#include <string>

#include "MinHook.h"
#include "common.h"
#include "mathx.h"

namespace px::probe {

namespace {

constexpr uintptr_t GxDevicePtr = 0xC0ED38, GxD3dDeviceOff = 0x38A8, GxBufLock = 0x58A080, FrameCounter = 0xC62970;
constexpr int kVtDIP = 82;

typedef HRESULT(STDMETHODCALLTYPE* DipFn)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
typedef void*(__fastcall* LockFn)(void* buf, void* edx);
DipFn oDIP = nullptr;
LockFn oLock = nullptr;
bool g_hooked = false;
volatile DWORD g_until = 0;
DWORD g_start = 0;
std::map<std::string, int> g_draws;   // chain + buffer info -> count
std::map<uintptr_t, int> g_locks;     // return address -> count
CRITICAL_SECTION g_cs;
bool g_csInit = false;

std::string chain(int skip) {
  void* frames[24];
  USHORT n = RtlCaptureStackBackTrace(skip, 24, frames, nullptr);
  std::string s;
  int kept = 0;
  for (USHORT i = 0; i < n && kept < 8; ++i) {
    uintptr_t a = reinterpret_cast<uintptr_t>(frames[i]);
    if (a < 0x401000 || a >= 0x800000) continue;
    char b[16];
    snprintf(b, sizeof b, "%s%06X", kept ? "<" : "", (unsigned)a);
    s += b;
    ++kept;
  }
  return s;
}

void report();

HRESULT STDMETHODCALLTYPE hkDIP(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT base, UINT minV, UINT nv, UINT start,
                                UINT prims) {
  DWORD now = GetTickCount();
  if (g_until) {
    if ((int)(now - g_until) > 0) {
      g_until = 0;
      report();
    } else {
      std::string c = chain(1);
      bool liquid = c.find("67") != std::string::npos || c.find("69") != std::string::npos;
      DWORD zw = 0, ab = 0;
      d->GetRenderState(D3DRS_ZWRITEENABLE, &zw);
      d->GetRenderState(D3DRS_ALPHABLENDENABLE, &ab);
      bool water = nv == 81 && t == D3DPT_TRIANGLESTRIP && !zw && ab;
      if (water || liquid) {
        IDirect3DVertexBuffer9* vb = nullptr;
        UINT off = 0, stride = 0;
        d->GetStreamSource(0, &vb, &off, &stride);
        D3DVERTEXBUFFER_DESC vd{};
        if (vb) vb->GetDesc(&vd), vb->Release();
        IDirect3DVertexShader9* vs = nullptr;
        d->GetVertexShader(&vs);
        if (vs) vs->Release();
        char b[200];
        snprintf(b, sizeof b, "%s prim=%d nv=%u prims=%u zwrite=%lu blend=%lu vb=%s stride=%u size=%u vs=%s | ",
                 water ? "WATER" : "liquid", (int)t, nv, prims, zw, ab, (vd.Usage & D3DUSAGE_DYNAMIC) ? "dynamic" : "static",
                 stride, vd.Size, vs ? "yes" : "no");
        EnterCriticalSection(&g_cs);
        ++g_draws[std::string(b) + c];
        LeaveCriticalSection(&g_cs);
      }
    }
  }
  return oDIP(d, t, base, minV, nv, start, prims);
}

void* __fastcall hkLock(void* buf, void* edx) {
  if (g_until) {
    uintptr_t ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    EnterCriticalSection(&g_cs);
    ++g_locks[ret];
    LeaveCriticalSection(&g_cs);
  }
  return oLock(buf, edx);
}

void report() {
  EnterCriticalSection(&g_cs);
  DWORD ms = GetTickCount() - g_start;
  PX_LOG_ALWAYS("probe: %u ms; draws from liquid code (count, state | client call chain):", (unsigned)ms);
  for (auto& kv : g_draws) PX_LOG_ALWAYS("probe:   %5d  %s", kv.second, kv.first.c_str());
  PX_LOG_ALWAYS("probe: Gx buffer locks by caller (count):");
  for (auto& kv : g_locks) PX_LOG_ALWAYS("probe:   %5d  %06X", kv.second, (unsigned)kv.first);
  g_draws.clear();
  g_locks.clear();
  LeaveCriticalSection(&g_cs);
}

}  // namespace

std::string start(int seconds) {
  if (!g_csInit) InitializeCriticalSection(&g_cs), g_csInit = true;
  if (!g_hooked) {
    uintptr_t gx = rd<uintptr_t>(GxDevicePtr);
    auto* dev = validPtr(gx) ? rd<IDirect3DDevice9*>(gx + GxD3dDeviceOff) : nullptr;
    if (!validPtr(reinterpret_cast<uintptr_t>(dev))) return "no device";
    void** vtbl = *reinterpret_cast<void***>(dev);
    MH_STATUS a = MH_CreateHook(vtbl[kVtDIP], reinterpret_cast<void*>(&hkDIP), reinterpret_cast<void**>(&oDIP));
    MH_STATUS b = MH_CreateHook(reinterpret_cast<void*>(GxBufLock), reinterpret_cast<void*>(&hkLock),
                                reinterpret_cast<void**>(&oLock));
    if (a == MH_OK) a = MH_EnableHook(vtbl[kVtDIP]);
    if (b == MH_OK) b = MH_EnableHook(reinterpret_cast<void*>(GxBufLock));
    g_hooked = a == MH_OK && b == MH_OK;
    if (!g_hooked) return std::string("hook failed: ") + MH_StatusToString(a) + " / " + MH_StatusToString(b);
  }
  EnterCriticalSection(&g_cs);
  g_draws.clear();
  g_locks.clear();
  LeaveCriticalSection(&g_cs);
  g_start = GetTickCount();
  g_until = g_start + (DWORD)seconds * 1000;
  return "probing for " + std::to_string(seconds) + " s (frame " + std::to_string(rd<uint32_t>(FrameCounter)) + ")";
}

// ---------------------------------------------------------------- terrain water (T36)
// The drawn liquid chunks are a list at 0xC7CB1C (next = [*(0xC7CB14) + node + 4]); each node is the liquid object:
// +0x0C per-vertex data (8 bytes x 81), +0x10 tile flags (8x8 bytes, low nibble = liquid type), +0x1C owning map
// chunk (world position at +0x6C), +0x34 81 positions (vec3, chunk-local), +0x400 vertex GxBuf (81 x 40 bytes),
// +0x404 index GxBuf, +0x408 index count. A GxBuf is filled again from +0x34 on the next draw when its +0x1C byte is 0.
namespace {
struct Saved {
  uintptr_t obj;
  float z[81];
};
std::vector<Saved> g_saved;

// liquid objects drawn recently (the chunk list at 0xC7CB1C only exists while the frame renders)
typedef void(__fastcall* LiquidDrawFn)(uintptr_t obj, void* edx, int type);
LiquidDrawFn oLiquidDraw = nullptr;
std::map<uintptr_t, DWORD> g_drawn;
std::map<uintptr_t, int> g_types;
bool g_liquidHooked = false;
void __fastcall hkLiquidDraw(uintptr_t obj, void* edx, int type) {
  g_drawn[obj] = GetTickCount();
  g_types[obj] = type;
  oLiquidDraw(obj, edx, type);
}

bool playerPos(V3& out) {
  typedef uint64_t(__fastcall* GuidFn)(const char*);
  typedef uintptr_t(__fastcall* ObjFn)(uint64_t);
  typedef V3*(__thiscall* PosFn)(uintptr_t, V3*);
  uint64_t g = reinterpret_cast<GuidFn>(0x515970)("player");
  if (!g) return false;
  uintptr_t u = reinterpret_cast<ObjFn>(0x464870)(g);
  if (!validPtr(u)) return false;
  uintptr_t fn = rd<uintptr_t>(rd<uintptr_t>(u) + 0x14);
  if (!validPtr(fn)) return false;
  reinterpret_cast<PosFn>(fn)(u, &out);
  return true;
}

std::string waterInner(float amp) {
  V3 me;
  if (!playerPos(me)) return "no player";
  // put back what an earlier test changed
  for (Saved& s : g_saved) {
    float* p = reinterpret_cast<float*>(s.obj + 0x34);
    for (int i = 0; i < 81; ++i) p[i * 3 + 2] = s.z[i];
    uintptr_t vb = rd<uintptr_t>(s.obj + 0x400);
    if (validPtr(vb)) *reinterpret_cast<uint8_t*>(vb + 0x1C) = 0;
  }
  g_saved.clear();
  if (!g_liquidHooked) {
    g_liquidHooked = MH_CreateHook(reinterpret_cast<void*>(0x68DE40), reinterpret_cast<void*>(&hkLiquidDraw),
                                   reinterpret_cast<void**>(&oLiquidDraw)) == MH_OK &&
                     MH_EnableHook(reinterpret_cast<void*>(0x68DE40)) == MH_OK;
    return g_liquidHooked ? "liquid draw hook installed: call again" : "hook failed";
  }
  int n = 0, near_ = 0;
  char b[400];
  std::string out;
  DWORD now = GetTickCount();
  std::vector<uintptr_t> objs;
  for (auto it = g_drawn.begin(); it != g_drawn.end();) {
    if (now - it->second > 1000) it = g_drawn.erase(it);
    else objs.push_back(it->first), ++it;
  }
  for (uintptr_t node : objs) {
    ++n;
    uintptr_t chunk = rd<uintptr_t>(node + 0x1C);
    if (validPtr(chunk)) {
      V3 c{rd<float>(chunk + 0x6C), rd<float>(chunk + 0x70), rd<float>(chunk + 0x74)};
      const float* p = reinterpret_cast<const float*>(node + 0x34);
      // nearest vertex to the player
      int best = -1;
      float bd = 1e9f;
      for (int i = 0; i < 81; ++i) {
        float dx = c.x + p[i * 3] - me.x, dy = c.y + p[i * 3 + 1] - me.y;
        float d = dx * dx + dy * dy;
        if (d < bd) bd = d, best = i;
      }
      if (bd < 40.0f * 40.0f) {
        ++near_;
        uintptr_t vb = rd<uintptr_t>(node + 0x400);
        if (near_ <= 3) {
          snprintf(b, sizeof b,
                   "\nchunk %p at %.1f %.1f %.1f; vertex 0 local %.2f %.2f %.2f, vertex 80 %.2f %.2f %.2f; nearest #%d "
                   "%.1f yd, water z %.2f (you %.2f); flags[0]=%02X; vb %p valid %d/%d; indices %u; type %d",
                   (void*)node, c.x, c.y, c.z, p[0], p[1], p[2], p[240], p[241], p[242], best, std::sqrt(bd),
                   c.z + p[best * 3 + 2], me.z, rd<uint8_t>(rd<uintptr_t>(node + 0x10)), (void*)vb,
                   validPtr(vb) ? rd<uint8_t>(vb + 0x1C) : 0, validPtr(vb) ? rd<uint8_t>(vb + 0x1D) : 0,
                   (unsigned)rd<uint16_t>(node + 0x408), g_types[node]);
          out += b;
        }
        if (amp != 0) {
          Saved s;
          s.obj = node;
          float* pz = reinterpret_cast<float*>(node + 0x34);
          for (int i = 0; i < 81; ++i) s.z[i] = pz[i * 3 + 2];
          g_saved.push_back(s);
          // a bump around the player: amp at the player, fading over 30 yards
          for (int i = 0; i < 81; ++i) {
            float dx = c.x + pz[i * 3] - me.x, dy = c.y + pz[i * 3 + 1] - me.y;
            float d = std::sqrt(dx * dx + dy * dy);
            if (d < 30.0f) pz[i * 3 + 2] += amp * 0.5f * (1.0f + std::cos(d / 30.0f * 3.14159f));
          }
          if (validPtr(vb)) *reinterpret_cast<uint8_t*>(vb + 0x1C) = 0;
        }
      }
    }
  }
  snprintf(b, sizeof b, "%d liquid chunks drawn, %d within 40 yd; you at %.1f %.1f %.1f", n, near_, me.x, me.y, me.z);
  return b + out;
}
}  // namespace

namespace {
void waterCall(float amp, std::string* out) { *out = waterInner(amp); }
bool waterSafe(float amp, std::string* out) {
  __try {
    waterCall(amp, out);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
}  // namespace

std::string water(float amp) {
  std::string s;
  return waterSafe(amp, &s) ? s : "fault";
}

}  // namespace px::probe

#endif  // PX_DEV
