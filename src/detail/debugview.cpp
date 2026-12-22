// Mesh debug view: one unit's model (default "target"; "viewer" = the model in a UI model frame, /physics view), skinned on the CPU from the skin profile in use, drawn as
// screen-space lines right after the world's opaque models (CM2Scene::Draw pass 0 on the world scene).
//
// Views (bit mask, Physics.DebugView(mask, unit)):
//   1 Wire           edges: facing faces bright, back faces dim; faces with subdivision vertices yellow
//   2 FaceNormals    face normal from the winding, at each facing face's centre (blue)
//   4 VertexNormals  the vertex normals the shader lights with (magenta)
//   8 Flipped        faces whose winding disagrees with their vertex normals (red)
//  16 Borders        open edges, one face only (orange): where geosets meet or holes are
//  32 Weights        vertices with more bone weights than their submesh's influence count (red dots)
//  64 Hidden         also draw hidden geosets (other hair styles, gear pieces not worn); off = only what is drawn.
//                    Visibility: model+0x98 -> u32 per submesh, 0 = hidden (as the client's CPU skinning reads it)
// Lines have no depth test: the far side shows too, dimmed when Wire is on.

#include <d3d9.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "MinHook.h"
#include "common.h"
#include "detail.h"
#include "mathx.h"
#include "models.h"
#include "units.h"

namespace px::detail {

namespace {

constexpr uintptr_t GxDevicePtr = 0xC0ED38, GxD3dDeviceOff = 0x38A8;
constexpr uintptr_t SceneDrawAddr = 0x708900;   // void __thiscall CM2Scene::Draw(int pass), ret 4
constexpr uintptr_t WorldScenePtr = 0xC7B298;   // the world's CM2Scene*
constexpr uintptr_t GetActiveCameraAddr = 0x4818F0;

typedef void(__fastcall* SceneDrawFn)(void* self, void* edx, int pass);
typedef uintptr_t(__fastcall* GetCameraFn)();
SceneDrawFn oSceneDraw = nullptr;

int g_mask = 0;
std::string g_unit = "target";
std::string g_report = "off";

struct LV {
  float x, y, z, rhw;
  DWORD c;
};
std::vector<LV> g_lines;

struct Cam {
  V3 pos, fwd, right, up;
  float tanH, tanV, w, h, near_;
};

bool readCam(Cam& c, float w, float h) {
  uintptr_t cam = reinterpret_cast<GetCameraFn>(GetActiveCameraAddr)();
  if (!validPtr(cam)) return false;
  const float* p = reinterpret_cast<const float*>(cam + 0x08);
  const float* m = reinterpret_cast<const float*>(cam + 0x14);
  c.pos = V3{p[0], p[1], p[2]};
  c.fwd = V3{m[0], m[1], m[2]};
  c.right = V3{m[3], m[4], m[5]};  // points to screen left
  c.up = V3{m[6], m[7], m[8]};
  float fov = rd<float>(cam + 0x40), aspect = rd<float>(cam + 0x44);
  c.near_ = std::max(0.05f, rd<float>(cam + 0x38));
  float vfov = fov / std::sqrt(1.0f + aspect * aspect);
  c.tanV = std::tan(vfov * 0.5f);
  c.tanH = c.tanV * aspect;
  c.w = w, c.h = h;
  return c.tanV > 0 && c.tanH > 0;
}

bool project(const Cam& c, V3 p, float& sx, float& sy) {
  V3 d = p - c.pos;
  float z = dot(d, c.fwd);
  if (z < c.near_) return false;
  sx = c.w * 0.5f * (1.0f - dot(d, c.right) / z / c.tanH);
  sy = c.h * 0.5f * (1.0f - dot(d, c.up) / z / c.tanV);
  return true;
}

void addLine(float x0, float y0, float x1, float y1, DWORD col) {
  g_lines.push_back(LV{x0, y0, 0.0f, 1.0f, col});
  g_lines.push_back(LV{x1, y1, 0.0f, 1.0f, col});
}

DWORD dim(DWORD c) { return (c & 0x00FFFFFF) | 0x50000000; }

std::string g_visIds;
struct Stats {
  int verts = 0, faces = 0, facing = 0, flipped = 0, border = 0, overInf = 0, newVerts = 0;
};

// Projection: world mode uses the game camera (positions in world space); viewer mode (a UI model frame) uses the
// device's projection on view-space positions (the camera at the origin).
struct Proj {
  bool ui = false;
  Cam cam;
  D3DMATRIX P;
  float w = 0, h = 0;
  V3 eye() const { return ui ? V3{0, 0, 0} : cam.pos; }
  bool operator()(V3 p, float& sx, float& sy) const {
    if (!ui) return project(cam, p, sx, sy);
    float x = p.x * P._11 + p.y * P._21 + p.z * P._31 + P._41;
    float y = p.x * P._12 + p.y * P._22 + p.z * P._32 + P._42;
    float ww = p.x * P._14 + p.y * P._24 + p.z * P._34 + P._44;
    if (ww < 0.01f) return false;
    sx = (x / ww * 0.5f + 0.5f) * w;
    sy = (0.5f - y / ww * 0.5f) * h;
    return true;
  }
};

bool buildInner(uintptr_t model, const Proj& proj, Stats& st) {
  uintptr_t shared = rd<uintptr_t>(model + m2::ModelShared);
  uintptr_t scene = rd<uintptr_t>(model + m2::ModelScene);
  uintptr_t bones = rd<uintptr_t>(model + m2::ModelBones);
  if (!validPtr(shared) || !validPtr(scene) || !validPtr(bones)) return false;
  uintptr_t hdr = rd<uintptr_t>(shared + m2::SharedHeader);
  uintptr_t skin = rd<uintptr_t>(shared + 0x138);
  if (!validPtr(hdr) || !validPtr(skin)) return false;
  uint32_t nBones = rd<uint32_t>(hdr + m2::HdrBoneCount), nHdr = rd<uint32_t>(hdr + m2::HdrVertexCount);
  uintptr_t hv = rd<uintptr_t>(hdr + m2::HdrVertices);
  uint32_t nV = rd<uint32_t>(skin + 0), nT = rd<uint32_t>(skin + 8), nS = rd<uint32_t>(skin + 0x18);
  uintptr_t vl = rd<uintptr_t>(skin + 4), tr = rd<uintptr_t>(skin + 0xC), sb = rd<uintptr_t>(skin + 0x1C);
  if (nV == 0 || nV > 65535 || nT > 400000 || !validPtr(vl) || !validPtr(tr) || !validPtr(hv) || nBones == 0) return false;
  const float* invView = reinterpret_cast<const float*>(scene + m2::SceneInvView);
  const std::vector<char>* made = newFlags(shared);
  if (made && made->size() != nV) made = nullptr;

  // per skin vertex: world position, world normal, screen position
  std::vector<V3> wp(nV), wn(nV);
  std::vector<float> sx(nV), sy(nV);
  std::vector<char> on(nV);
  std::vector<uint8_t> nInf(nV);
  for (uint32_t i = 0; i < nV; ++i) {
    uint16_t hi = rd<uint16_t>(vl + i * 2);
    if (hi >= nHdr) return false;
    const uint8_t* s = reinterpret_cast<const uint8_t*>(hv + (uintptr_t)hi * m2::VertexSize);
    float pf[3], nf[3];
    memcpy(pf, s, 12);
    memcpy(nf, s + 20, 12);
    V3 P{pf[0], pf[1], pf[2]}, N{nf[0], nf[1], nf[2]};
    V3 vp{0, 0, 0}, vn{0, 0, 0};
    int k = 0;
    for (int j = 0; j < 4; ++j) {
      uint8_t w = s[12 + j], b = s[16 + j];
      if (!w) continue;
      ++k;
      if (b >= nBones) continue;
      const float* M = reinterpret_cast<const float*>(bones + (uintptr_t)b * 64);
      vp = vp + xformP(P, M) * (w / 255.0f);
      vn = vn + xformD(N, M) * (w / 255.0f);
    }
    nInf[i] = (uint8_t)k;
    wp[i] = proj.ui ? vp : xformP(vp, invView);
    wn[i] = norm(proj.ui ? vn : xformD(vn, invView));
    on[i] = proj(wp[i], sx[i], sy[i]);
  }
  st.verts = nV;
  V3 lo = wp[0], hi2 = wp[0];
  for (uint32_t i = 1; i < nV; ++i) {
    lo = V3{std::min(lo.x, wp[i].x), std::min(lo.y, wp[i].y), std::min(lo.z, wp[i].z)};
    hi2 = V3{std::max(hi2.x, wp[i].x), std::max(hi2.y, wp[i].y), std::max(hi2.z, wp[i].z)};
  }
  V3 ext = hi2 - lo;
  const float normLen = std::max(0.005f, std::sqrt(dot(ext, ext)) * 0.015f);
  if (made)
    for (char c : *made) st.newVerts += c;

  // welded edges, for borders
  std::unordered_map<uint64_t, int> edgeCount;
  auto key = [&](int a, int b) {
    // weld by world position (a seam's two sides share it)
    auto q = [&](int v) {
      return ((uint64_t)(uint32_t)std::lround(wp[v].x * 500) * 73856093ull) ^ ((uint64_t)(uint32_t)std::lround(wp[v].y * 500) * 19349663ull) ^
             ((uint64_t)(uint32_t)std::lround(wp[v].z * 500) * 83492791ull);
    };
    uint64_t x = q(a), y = q(b);
    return x < y ? x * 1000003ull + y : y * 1000003ull + x;
  };
  const uint16_t* T = reinterpret_cast<const uint16_t*>(tr);
  uint32_t nF = nT / 3;
  // faces of hidden submeshes are skipped (unless the Hidden view is on)
  std::vector<char> faceShown(nF, 1);
  g_visIds = "all (hidden ones too)";
  uintptr_t vis = rd<uintptr_t>(model + 0x98);
  if (!(g_mask & Hidden) && validPtr(vis) && validPtr(sb) && nS < 1024) {
    std::fill(faceShown.begin(), faceShown.end(), 0);
    g_visIds.clear();
    for (uint32_t si = 0; si < nS; ++si) {
      if (rd<uint32_t>(vis + si * 4) == 0) continue;
      g_visIds += (g_visIds.empty() ? "" : " ") + std::to_string(rd<uint16_t>(sb + si * 0x20));
      uint32_t ts = rd<uint16_t>(sb + si * 0x20 + 8), tc = rd<uint16_t>(sb + si * 0x20 + 0xA);
      for (uint32_t f = ts / 3; f < (ts + tc) / 3 && f < nF; ++f) faceShown[f] = 1;
    }
  }
  std::vector<char> vertShown(nV, 0);
  for (uint32_t f = 0; f < nF; ++f)
    if (faceShown[f])
      for (int c = 0; c < 3; ++c)
        if (T[f * 3 + c] < nV) vertShown[T[f * 3 + c]] = 1;
  if (g_mask & Borders)
    for (uint32_t f = 0; f < nF; ++f)
      if (faceShown[f])
        for (int c = 0; c < 3; ++c) ++edgeCount[key(T[f * 3 + c], T[f * 3 + (c + 1) % 3])];

  const V3 eye = proj.eye();
  // which screen winding faces the camera: decided by the faces whose normals face it
  std::vector<float> area(nF);
  std::vector<char> normFacing(nF);
  int agree = 0, disagree = 0;
  for (uint32_t f = 0; f < nF; ++f) {
    int a = T[f * 3], b = T[f * 3 + 1], c = T[f * 3 + 2];
    if (a >= (int)nV || b >= (int)nV || c >= (int)nV) return false;
    V3 n = wn[a] + wn[b] + wn[c];
    V3 ctr = (wp[a] + wp[b] + wp[c]) * (1.0f / 3.0f);
    normFacing[f] = dot(n, eye - ctr) > 0;
    area[f] = (on[a] && on[b] && on[c]) ? (sx[b] - sx[a]) * (sy[c] - sy[a]) - (sy[b] - sy[a]) * (sx[c] - sx[a]) : 0.0f;
    if (faceShown[f] && area[f] != 0 && normFacing[f]) (area[f] > 0 ? agree : disagree)++;
  }
  float frontSign = agree >= disagree ? 1.0f : -1.0f;

  for (uint32_t f = 0; f < nF; ++f) {
    int v[3] = {T[f * 3], T[f * 3 + 1], T[f * 3 + 2]};
    if (!faceShown[f] || !on[v[0]] || !on[v[1]] || !on[v[2]]) continue;
    ++st.faces;
    bool facing = area[f] * frontSign > 0;
    bool flipped = area[f] != 0 && (facing != (bool)normFacing[f]);
    st.facing += facing, st.flipped += flipped;
    bool isNew = made && ((*made)[v[0]] || (*made)[v[1]] || (*made)[v[2]]);
    for (int c = 0; c < 3; ++c) {
      int a = v[c], b = v[(c + 1) % 3];
      bool border = (g_mask & Borders) && edgeCount[key(a, b)] == 1;
      st.border += border;
      DWORD col = 0;
      if (border)
        col = 0xFFFF8000;
      else if ((g_mask & Flipped) && flipped)
        col = 0xFFFF2020;
      else if (g_mask & Wire)
        col = facing ? (isNew ? 0xC0FFFF40 : 0xC0E0E0E0) : dim(isNew ? 0xFFFFFF40 : 0xFFA0A0A0);
      if (!col) continue;
      if (!facing && !(g_mask & Wire) && !border && !((g_mask & Flipped) && flipped)) continue;
      addLine(sx[a], sy[a], sx[b], sy[b], col);
    }
    if ((g_mask & FaceNormals) && facing) {
      V3 e1 = wp[v[1]] - wp[v[0]], e2 = wp[v[2]] - wp[v[0]];
      V3 n = cross(e1, e2);
      float len = std::sqrt(dot(n, n));
      if (len > 1e-8f) {
        V3 ctr = (wp[v[0]] + wp[v[1]] + wp[v[2]]) * (1.0f / 3.0f);
        // the winding's normal, flipped to agree with the front side
        V3 dir = n * (1.0f / len);
        if (dot(dir, eye - ctr) * (facing ? 1.0f : -1.0f) < 0) dir = dir * -1.0f;
        float x0, y0, x1, y1;
        if (proj(ctr, x0, y0) && proj(ctr + dir * normLen, x1, y1)) addLine(x0, y0, x1, y1, 0xFF4080FF);
      }
    }
  }
  if (g_mask & (VertexNormals | Weights)) {
    // which submesh each vertex is in, for its influence count
    std::vector<uint8_t> limit(nV, 4);
    if (validPtr(sb) && nS < 1024)
      for (uint32_t si = 0; si < nS; ++si) {
        uint16_t vs = rd<uint16_t>(sb + si * 0x20 + 4), vc = rd<uint16_t>(sb + si * 0x20 + 6), mi = rd<uint16_t>(sb + si * 0x20 + 0x10);
        for (uint32_t i = vs; i < (uint32_t)vs + vc && i < nV; ++i) limit[i] = (uint8_t)std::max<uint16_t>(1, mi);
      }
    for (uint32_t i = 0; i < nV; ++i) {
      if (!on[i] || !vertShown[i]) continue;
      bool facing = dot(wn[i], eye - wp[i]) > 0;
      if ((g_mask & VertexNormals) && facing) {
        float x1, y1;
        if (proj(wp[i] + wn[i] * normLen, x1, y1)) addLine(sx[i], sy[i], x1, y1, 0xFFFF40FF);
      }
      if ((g_mask & Weights) && nInf[i] > limit[i]) {
        ++st.overInf;
        addLine(sx[i] - 3, sy[i] - 3, sx[i] + 3, sy[i] + 3, 0xFFFF0000);
        addLine(sx[i] - 3, sy[i] + 3, sx[i] + 3, sy[i] - 3, 0xFFFF0000);
      }
    }
  }
  return true;
}

bool buildSafe(uintptr_t model, const Proj& proj, Stats& st) {
  __try {
    return buildInner(model, proj, st);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void drawLines(IDirect3DDevice9* d) {
  if (g_lines.empty()) return;
  IDirect3DStateBlock9* sb = nullptr;
  if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return;
  d->SetVertexShader(nullptr);
  d->SetPixelShader(nullptr);
  d->SetTexture(0, nullptr);
  d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
  d->SetRenderState(D3DRS_ZENABLE, FALSE);
  d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
  d->SetRenderState(D3DRS_LIGHTING, FALSE);
  d->SetRenderState(D3DRS_FOGENABLE, FALSE);
  d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
  d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
  d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
  d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
  d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
  d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
  d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
  d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
  d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
  d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
  d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
  for (size_t i = 0; i < g_lines.size(); i += 60000) {
    UINT n = (UINT)std::min<size_t>(60000, g_lines.size() - i) / 2;
    d->DrawPrimitiveUP(D3DPT_LINELIST, n, &g_lines[i], sizeof(LV));
  }
  sb->Apply();
  sb->Release();
}

// The model a UI model frame shows in this scene: the live model of that scene with the most bones.
uintptr_t viewerModel(uintptr_t scene) {
  static std::unordered_set<uintptr_t> live;
  live.clear();
  models::liveModels(live);
  uintptr_t best = 0;
  uint32_t bestBones = 0;
  for (uintptr_t m : live) {
    if (rd<uintptr_t>(m + m2::ModelScene) != scene) continue;
    uintptr_t sh = rd<uintptr_t>(m + m2::ModelShared);
    uintptr_t hdr = validPtr(sh) ? rd<uintptr_t>(sh + m2::SharedHeader) : 0;
    uint32_t nb = validPtr(hdr) ? rd<uint32_t>(hdr + m2::HdrBoneCount) : 0;
    if (nb > bestBones) best = m, bestBones = nb;
  }
  return best;
}

uintptr_t viewerSafe(uintptr_t scene) {
  __try {
    return viewerModel(scene);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

void __fastcall hkSceneDraw(void* self, void* edx, int pass) {
  oSceneDraw(self, edx, pass);
  if (!g_mask || pass != 0) return;
  bool world = reinterpret_cast<uintptr_t>(self) == rd<uintptr_t>(WorldScenePtr);
  bool viewer = g_unit == "viewer";
  if (world == viewer) return;
  uintptr_t gx = rd<uintptr_t>(GxDevicePtr);
  auto* dev = validPtr(gx) ? rd<IDirect3DDevice9*>(gx + GxD3dDeviceOff) : nullptr;
  if (!validPtr(reinterpret_cast<uintptr_t>(dev))) return;
  uintptr_t model = viewer ? viewerSafe(reinterpret_cast<uintptr_t>(self)) : units::modelPtr(g_unit.c_str());
  if (!model) {
    if (!viewer) g_report = "no model for " + g_unit;
    return;
  }
  D3DVIEWPORT9 vp{};
  dev->GetViewport(&vp);
  if (viewer) {
    // several UI model frames may be up (the player portrait too): only the biggest one is the viewer
    static uintptr_t s_best = 0;
    static DWORD s_bestArea = 0, s_seen = 0;
    DWORD area = vp.Width * vp.Height, now = GetTickCount();
    if (now - s_seen > 500 || area > s_bestArea) s_best = reinterpret_cast<uintptr_t>(self), s_bestArea = area;
    if (reinterpret_cast<uintptr_t>(self) != s_best) return;
    s_seen = now;
    s_bestArea = area;
  }
  Proj proj;
  proj.ui = viewer;
  proj.w = (float)vp.Width, proj.h = (float)vp.Height;
  if (viewer) {
    if (FAILED(dev->GetTransform(D3DTS_PROJECTION, &proj.P))) return;
  } else if (!readCam(proj.cam, proj.w, proj.h)) {
    return;
  }
  g_lines.clear();
  Stats st;
  if (!buildSafe(model, proj, st)) {
    g_report = "could not read the mesh";
    return;
  }
  for (LV& l : g_lines) l.x += vp.X, l.y += vp.Y;
  char b[220];
  snprintf(b, sizeof b, "%d vertices (%d from subdivision), %d faces on screen, %d facing, %d flipped, %d border edges, %d over influences",
           st.verts, st.newVerts, st.faces, st.facing, st.flipped, st.border, st.overInf);
  g_report = std::string(b) + "\nVisible geosets: " + g_visIds;
  drawLines(dev);
}

}  // namespace

// Installed the first time a view is turned on; most sessions never need it.
namespace {
bool ensureHook() {
  static bool tried = false, ok = false;
  if (tried) return ok;
  tried = true;
  ok = MH_CreateHook(reinterpret_cast<void*>(SceneDrawAddr), reinterpret_cast<void*>(&hkSceneDraw),
                          reinterpret_cast<void**>(&oSceneDraw)) == MH_OK &&
       MH_EnableHook(reinterpret_cast<void*>(SceneDrawAddr)) == MH_OK;
  (ok ? logf : logAlways)("detail: debug view hook %s", ok ? "created" : "FAILED");
  return ok;
}
}  // namespace

void setView(int mask, const std::string& unit) {
  if (!unit.empty()) g_unit = unit;
  if (mask && !ensureHook()) {
    g_report = "the debug view could not be hooked";
    return;
  }
  g_mask = mask;
  if (!mask) g_report = "off";
}

std::string viewReport() { return g_report; }

}  // namespace px::detail
